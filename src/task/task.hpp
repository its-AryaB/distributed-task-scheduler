#pragma once

#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <string>
#include <optional>

namespace dts {

// ── Task Status ─────────────────────────────────────────────────────────────

enum class TaskStatus {
    PENDING,
    QUEUED,
    RUNNING,
    COMPLETED,
    FAILED,
    DEAD_LETTER,
    CANCELLED
};

inline const char* to_string(TaskStatus s) {
    switch (s) {
        case TaskStatus::PENDING:     return "PENDING";
        case TaskStatus::QUEUED:      return "QUEUED";
        case TaskStatus::RUNNING:     return "RUNNING";
        case TaskStatus::COMPLETED:   return "COMPLETED";
        case TaskStatus::FAILED:      return "FAILED";
        case TaskStatus::DEAD_LETTER: return "DEAD_LETTER";
        case TaskStatus::CANCELLED:   return "CANCELLED";
    }
    return "UNKNOWN";
}

inline std::optional<TaskStatus> status_from_string(const std::string& s) {
    if (s == "PENDING")     return TaskStatus::PENDING;
    if (s == "QUEUED")      return TaskStatus::QUEUED;
    if (s == "RUNNING")     return TaskStatus::RUNNING;
    if (s == "COMPLETED")   return TaskStatus::COMPLETED;
    if (s == "FAILED")      return TaskStatus::FAILED;
    if (s == "DEAD_LETTER") return TaskStatus::DEAD_LETTER;
    if (s == "CANCELLED")   return TaskStatus::CANCELLED;
    return std::nullopt;
}

/// Returns true if transitioning from `from` to `to` is a legal move.
inline bool is_valid_transition(TaskStatus from, TaskStatus to) {
    switch (from) {
        case TaskStatus::PENDING:
            return to == TaskStatus::QUEUED || to == TaskStatus::CANCELLED;
        case TaskStatus::QUEUED:
            return to == TaskStatus::RUNNING || to == TaskStatus::CANCELLED;
        case TaskStatus::RUNNING:
            return to == TaskStatus::COMPLETED ||
                   to == TaskStatus::FAILED    ||
                   to == TaskStatus::QUEUED;      // lease-expired re-queue
        case TaskStatus::FAILED:
            return to == TaskStatus::QUEUED      ||  // retry
                   to == TaskStatus::DEAD_LETTER;    // retries exhausted
        // Terminal states.
        case TaskStatus::COMPLETED:
        case TaskStatus::DEAD_LETTER:
        case TaskStatus::CANCELLED:
            return false;
    }
    return false;
}

// ── Task ────────────────────────────────────────────────────────────────────

using Clock     = std::chrono::system_clock;
using TimePoint = Clock::time_point;

struct Task {
    std::string         id;
    TaskStatus          status          = TaskStatus::PENDING;
    int                 priority        = 5;      // 1 = highest, 10 = lowest
    nlohmann::json      payload         = nlohmann::json::object();
    nlohmann::json      result          = nullptr;
    std::string         worker_id;
    int64_t             fence_token     = 0;
    int                 retry_count     = 0;
    int                 max_retries     = 3;
    std::string         idempotency_key;

    TimePoint           created_at      = Clock::now();
    TimePoint           updated_at      = Clock::now();
    std::optional<TimePoint> started_at;
    std::optional<TimePoint> completed_at;
};

/// Serialise a Task to JSON (for API responses).
inline nlohmann::json task_to_json(const Task& t) {
    auto iso = [](TimePoint tp) -> std::string {
        auto tt = Clock::to_time_t(tp);
        std::array<char, 32> buf{};
        std::strftime(buf.data(), buf.size(), "%FT%TZ", std::gmtime(&tt));
        return buf.data();
    };
    nlohmann::json j;
    j["id"]              = t.id;
    j["status"]          = to_string(t.status);
    j["priority"]        = t.priority;
    j["payload"]         = t.payload;
    j["result"]          = t.result;
    j["worker_id"]       = t.worker_id;
    j["fence_token"]     = t.fence_token;
    j["retry_count"]     = t.retry_count;
    j["max_retries"]     = t.max_retries;
    j["idempotency_key"] = t.idempotency_key;
    j["created_at"]      = iso(t.created_at);
    j["updated_at"]      = iso(t.updated_at);
    j["started_at"]      = t.started_at  ? nlohmann::json(iso(*t.started_at))  : nlohmann::json();
    j["completed_at"]    = t.completed_at ? nlohmann::json(iso(*t.completed_at)) : nlohmann::json();
    return j;
}

// ── Execution Log Entry ─────────────────────────────────────────────────────

struct ExecutionLogEntry {
    std::string         id;
    std::string         task_id;
    std::string         idempotency_key;
    std::string         worker_id;
    int64_t             fence_token     = 0;
    int                 attempt_number  = 1;
    TimePoint           started_at      = Clock::now();
    std::optional<TimePoint> completed_at;
    TaskStatus          status          = TaskStatus::RUNNING;
    nlohmann::json      result          = nullptr;
    std::string         error_message;
};

}  // namespace dts
