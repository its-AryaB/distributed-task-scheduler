
#include "storage/redis_queue.hpp"

#include <spdlog/spdlog.h>

#include <cstdarg>
#include <stdexcept>
#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/time.h>
#endif

namespace dts {

// ===========================================================================
// RedisConnection
// ===========================================================================

RedisConnection::RedisConnection(const RedisConfig& cfg) {
    struct timeval tv = {2, 0};

    ctx_ = redisConnectWithTimeout(
        cfg.host.c_str(),
        cfg.port,
        tv
    );

    if (!ctx_) {
        throw std::runtime_error(
            "Redis: failed to allocate context"
        );
    }

    if (ctx_->err) {
        std::string msg =
            "Redis connect failed: " + std::string(ctx_->errstr);

        redisFree(ctx_);
        ctx_ = nullptr;

        throw std::runtime_error(msg);
    }
}

RedisConnection::~RedisConnection() {
    std::lock_guard<std::mutex> lock(mu_);

    if (ctx_) {
        redisFree(ctx_);
        ctx_ = nullptr;
    }
}

redisReply* RedisConnection::cmd(const char* fmt, ...) {
    std::lock_guard<std::mutex> lock(mu_);

    if (!ctx_) {
        return nullptr;
    }

    va_list ap;
    va_start(ap, fmt);

    auto* reply = static_cast<redisReply*>(
        redisvCommand(ctx_, fmt, ap)
    );

    va_end(ap);

    return reply;
}

bool RedisConnection::ok() const {
    std::lock_guard<std::mutex> lock(mu_);

    return ctx_ != nullptr && ctx_->err == 0;
}

// ===========================================================================
// Lua Scripts
// ===========================================================================

// Atomic enqueue:
// INCR sequence, check overflow, ZADD sorted set, SADD tracking set.
//
// KEYS[1] = scheduler:task_queue
// KEYS[2] = scheduler:task_seq
// KEYS[3] = scheduler:queued_tasks
//
// ARGV[1] = task_id
// ARGV[2] = priority
// ARGV[3] = seq_limit

const char* RedisTaskQueue::LUA_ENQUEUE = R"LUA(
if redis.call('SISMEMBER', KEYS[3], ARGV[1]) == 1 then
    return redis.error_reply('ALREADY_QUEUED')
end

local seq = redis.call('INCR', KEYS[2])

if seq > tonumber(ARGV[3]) then
    redis.call('DECR', KEYS[2])
    return redis.error_reply('SEQUENCE_OVERFLOW')
end

local score = tonumber(ARGV[2]) * 1e14 + seq

redis.call('ZADD', KEYS[1], score, ARGV[1])
redis.call('SADD', KEYS[3], ARGV[1])

return seq
)LUA";

// Atomic dequeue + lease:
// ZPOPMIN, SREM tracking, INCR fence, SET lease with TTL.
//
// KEYS[1] = scheduler:task_queue
// KEYS[2] = scheduler:queued_tasks
//
// ARGV[1] = worker_id
// ARGV[2] = lease_ttl

const char* RedisTaskQueue::LUA_DEQUEUE = R"LUA(
local result = redis.call('ZPOPMIN', KEYS[1])

if #result == 0 then
    return nil
end

local task_id = result[1]

redis.call('SREM', KEYS[2], task_id)

local fence_key = 'scheduler:fence:' .. task_id
local ft = redis.call('INCR', fence_key)

local lease_key = 'scheduler:lease:' .. task_id
local lease_val = ARGV[1] .. ':' .. tostring(ft)

redis.call('SET', lease_key, lease_val, 'EX', tonumber(ARGV[2]))

return {task_id, tostring(ft)}
)LUA";

// Lease renewal with ownership check.
//
// KEYS[1] = scheduler:lease:{task_id}
// ARGV[1] = expected_lease_value
// ARGV[2] = ttl

const char* RedisTaskQueue::LUA_RENEW = R"LUA(
local current = redis.call('GET', KEYS[1])

if current == ARGV[1] then
    redis.call('EXPIRE', KEYS[1], tonumber(ARGV[2]))
    return 1
end

return 0
)LUA";

// Lease release with ownership check.
//
// KEYS[1] = scheduler:lease:{task_id}
// ARGV[1] = expected_lease_value

const char* RedisTaskQueue::LUA_RELEASE = R"LUA(
local current = redis.call('GET', KEYS[1])

if current == ARGV[1] then
    redis.call('DEL', KEYS[1])
    return 1
end

return 0
)LUA";

// ===========================================================================
// RedisTaskQueue
// ===========================================================================

RedisTaskQueue::RedisTaskQueue(
    const RedisConfig& cfg,
    int64_t sequence_limit
)
    : conn_(cfg),
      seq_limit_(sequence_limit) {

    load_scripts();
}

void RedisTaskQueue::load_scripts() {
    auto load = [this](const char* script) -> std::string {
        auto* reply = conn_.cmd("SCRIPT LOAD %s", script);

        if (!reply || reply->type == REDIS_REPLY_ERROR) {
            std::string err =
                reply ? reply->str : "null reply";

            if (reply) {
                freeReplyObject(reply);
            }

            throw std::runtime_error(
                "SCRIPT LOAD failed: " + err
            );
        }

        std::string sha(reply->str, reply->len);

        freeReplyObject(reply);

        return sha;
    };

    sha_enqueue_ = load(LUA_ENQUEUE);
    sha_dequeue_ = load(LUA_DEQUEUE);
    sha_renew_   = load(LUA_RENEW);
    sha_release_ = load(LUA_RELEASE);

    spdlog::info("RedisTaskQueue: Lua scripts loaded");
}

int64_t RedisTaskQueue::push(
    const std::string& task_id,
    int priority
) {
    std::string limit_str = std::to_string(seq_limit_);
    std::string prio_str  = std::to_string(priority);

    auto* reply = conn_.cmd(
        "EVALSHA %s 3 scheduler:task_queue scheduler:task_seq scheduler:queued_tasks %s %s %s",
        sha_enqueue_.c_str(),
        task_id.c_str(),
        prio_str.c_str(),
        limit_str.c_str()
    );

    if (!reply) {
        return -1;
    }

    if (reply->type == REDIS_REPLY_ERROR) {
        std::string err(reply->str);

        freeReplyObject(reply);

        if (err.find("ALREADY_QUEUED") != std::string::npos) {
            return -1;
        }

        spdlog::warn(
            "RedisTaskQueue::push error: {}",
            err
        );

        return -1;
    }

    int64_t seq = reply->integer;

    freeReplyObject(reply);

    return seq;
}

std::optional<TaskQueue::PopResult>
RedisTaskQueue::pop_and_lease(
    const std::string& worker_id,
    int lease_ttl_s
) {
    std::string ttl_str = std::to_string(lease_ttl_s);

    auto* reply = conn_.cmd(
        "EVALSHA %s 2 scheduler:task_queue scheduler:queued_tasks %s %s",
        sha_dequeue_.c_str(),
        worker_id.c_str(),
        ttl_str.c_str()
    );

    if (!reply || reply->type == REDIS_REPLY_NIL) {
        if (reply) {
            freeReplyObject(reply);
        }

        return std::nullopt;
    }

    if (reply->type != REDIS_REPLY_ARRAY ||
        reply->elements < 2) {

        freeReplyObject(reply);

        return std::nullopt;
    }

    std::string tid(
        reply->element[0]->str,
        reply->element[0]->len
    );

    int64_t ft = std::stoll(
        std::string(
            reply->element[1]->str,
            reply->element[1]->len
        )
    );

    freeReplyObject(reply);

    return PopResult{tid, ft};
}

bool RedisTaskQueue::renew_lease(
    const std::string& task_id,
    const std::string& worker_id,
    int64_t fence_token,
    int lease_ttl_s
) {
    std::string lease_key =
        "scheduler:lease:" + task_id;

    std::string expected =
        worker_id + ":" + std::to_string(fence_token);

    std::string ttl_str =
        std::to_string(lease_ttl_s);

    auto* reply = conn_.cmd(
        "EVALSHA %s 1 %s %s %s",
        sha_renew_.c_str(),
        lease_key.c_str(),
        expected.c_str(),
        ttl_str.c_str()
    );

    if (!reply) {
        return false;
    }

    bool ok =
        reply->type == REDIS_REPLY_INTEGER &&
        reply->integer == 1;

    freeReplyObject(reply);

    return ok;
}

bool RedisTaskQueue::release_lease(
    const std::string& task_id,
    const std::string& worker_id,
    int64_t fence_token
) {
    std::string lease_key =
        "scheduler:lease:" + task_id;

    std::string expected =
        worker_id + ":" + std::to_string(fence_token);

    auto* reply = conn_.cmd(
        "EVALSHA %s 1 %s %s",
        sha_release_.c_str(),
        lease_key.c_str(),
        expected.c_str()
    );

    if (!reply) {
        return false;
    }

    bool ok =
        reply->type == REDIS_REPLY_INTEGER &&
        reply->integer == 1;

    freeReplyObject(reply);

    return ok;
}

bool RedisTaskQueue::has_lease(
    const std::string& task_id
) {
    std::string key =
        "scheduler:lease:" + task_id;

    auto* reply = conn_.cmd(
        "EXISTS %s",
        key.c_str()
    );

    if (!reply) {
        return false;
    }

    bool exists =
        reply->type == REDIS_REPLY_INTEGER &&
        reply->integer == 1;

    freeReplyObject(reply);

    return exists;
}

int64_t RedisTaskQueue::size() {
    auto* reply = conn_.cmd(
        "ZCARD scheduler:task_queue"
    );

    if (!reply) {
        return 0;
    }

    int64_t n = reply->integer;

    freeReplyObject(reply);

    return n;
}

void RedisTaskQueue::flush_all() {
    auto* reply = conn_.cmd(
        "DEL scheduler:task_queue scheduler:task_seq scheduler:queued_tasks"
    );

    if (reply) {
        freeReplyObject(reply);
    }

    // Clear all lease keys.
    reply = conn_.cmd(
        "KEYS scheduler:lease:*"
    );

    if (reply && reply->type == REDIS_REPLY_ARRAY) {
        for (size_t i = 0; i < reply->elements; ++i) {
            auto* del_reply = conn_.cmd(
                "DEL %s",
                reply->element[i]->str
            );

            if (del_reply) {
                freeReplyObject(del_reply);
            }
        }
    }

    if (reply) {
        freeReplyObject(reply);
    }

    // Clear all fencing-token keys.
    reply = conn_.cmd(
        "KEYS scheduler:fence:*"
    );

    if (reply && reply->type == REDIS_REPLY_ARRAY) {
        for (size_t i = 0; i < reply->elements; ++i) {
            auto* del_reply = conn_.cmd(
                "DEL %s",
                reply->element[i]->str
            );

            if (del_reply) {
                freeReplyObject(del_reply);
            }
        }
    }

    if (reply) {
        freeReplyObject(reply);
    }
}

}  // namespace dts
