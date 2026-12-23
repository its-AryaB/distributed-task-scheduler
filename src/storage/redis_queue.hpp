
#pragma once

#include "storage/storage.hpp"
#include "common/config.hpp"

#include <hiredis/hiredis.h>
#include <memory>
#include <string>
#include <mutex>

namespace dts {

/// RAII wrapper around a hiredis connection.
class RedisConnection {
public:
    explicit RedisConnection(const RedisConfig& cfg);
    ~RedisConnection();

    RedisConnection(const RedisConnection&) = delete;
    RedisConnection& operator=(const RedisConnection&) = delete;

    /// Run a command and return the reply. Caller must freeReplyObject().
    redisReply* cmd(const char* fmt, ...);

    /// Run a command with the connection mutex held.
    redisReply* command(const char* fmt, ...);

    /// True if the connection is healthy.
    bool ok() const;

private:
    redisContext* ctx_ = nullptr;
    mutable std::mutex mu_;
};

/// Redis-backed TaskQueue using sorted sets and Lua scripts.
class RedisTaskQueue : public TaskQueue {
public:
    explicit RedisTaskQueue(
        const RedisConfig& cfg,
        int64_t sequence_limit = 90'000'000'000'000
    );

    int64_t push(const std::string& task_id, int priority) override;

    std::optional<PopResult> pop_and_lease(
        const std::string& worker_id,
        int lease_ttl_s
    ) override;

    bool renew_lease(
        const std::string& task_id,
        const std::string& worker_id,
        int64_t fence_token,
        int lease_ttl_s
    ) override;

    bool release_lease(
        const std::string& task_id,
        const std::string& worker_id,
        int64_t fence_token
    ) override;

    bool has_lease(const std::string& task_id) override;
    int64_t size() override;

    /// Flush all scheduler keys (for testing).
    void flush_all();

private:
    void load_scripts();

    RedisConnection conn_;
    int64_t seq_limit_;

    // SHA1 hashes of loaded Lua scripts.
    std::string sha_enqueue_;
    std::string sha_dequeue_;
    std::string sha_renew_;
    std::string sha_release_;

    static const char* LUA_ENQUEUE;
    static const char* LUA_DEQUEUE;
    static const char* LUA_RENEW;
    static const char* LUA_RELEASE;
};

}  // namespace dts
