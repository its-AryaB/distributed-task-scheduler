#pragma once

#include "task/task.hpp"

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dts {

/// Filter criteria for listing tasks.
struct TaskFilter {
    std::optional<TaskStatus> status;
    std::optional<int>        priority;
    int                       limit  = 50;
    int                       offset = 0;
};

// ── Abstract task store ─────────────────────────────────────────────────────

/// Interface for persistent task storage.  Implementations include the
/// PostgreSQL backend and an in-memory backend used in tests.
class TaskStore {
public:
    virtual ~TaskStore() = default;

    /// Insert a new task.  Returns false if the id already exists.
    virtual bool create_task(const Task& task) = 0;

    /// Fetch a task by id.
    virtual std::optional<Task> get_task(const std::string& id) = 0;

    /// List tasks matching the filter.
    virtual std::vector<Task> list_tasks(const TaskFilter& filter) = 0;

    /// Conditional update: set status to `to` only if current status equals
    /// `expected_status`.  Returns true if the row was updated.
    virtual bool update_status(const std::string& id,
                               TaskStatus expected_status,
                               TaskStatus to) = 0;

    /// Assign a task to a worker: set status=RUNNING, worker_id, fence_token,
    /// started_at.  Succeeds only if current status == QUEUED.
    virtual bool assign_to_worker(const std::string& task_id,
                                  const std::string& worker_id,
                                  int64_t fence_token) = 0;

    /// Complete a task: set status, result, completed_at.
    /// Succeeds only if current status == RUNNING AND worker_id AND fence_token
    /// all match (stale-write guard).
    virtual bool complete_task(const std::string& task_id,
                               const std::string& worker_id,
                               int64_t fence_token,
                               TaskStatus terminal_status,
                               const nlohmann::json& result) = 0;

    /// Re-queue a task for retry: increment retry_count, set status=QUEUED,
    /// clear worker_id.  Succeeds only if status == FAILED or RUNNING
    /// and fence_token matches.
    virtual bool requeue_for_retry(const std::string& task_id,
                                   int64_t expected_fence_token) = 0;

    /// Move to DEAD_LETTER.  Succeeds only if status == FAILED.
    virtual bool move_to_dead_letter(const std::string& task_id) = 0;

    /// Cancel a task.  Succeeds only if status is PENDING or QUEUED.
    virtual bool cancel_task(const std::string& task_id) = 0;

    /// Find PENDING tasks older than `grace_seconds` for recovery sweep.
    virtual std::vector<Task> find_stuck_pending(int grace_seconds,
                                                 int limit) = 0;

    /// Find RUNNING tasks with no lease renewal for `stale_seconds`.
    virtual std::vector<Task> find_orphaned_running(int stale_seconds,
                                                    int limit) = 0;

    // ── Execution log ───────────────────────────────────────────────────

    virtual bool create_execution_log(const ExecutionLogEntry& entry) = 0;

    virtual bool complete_execution_log(const std::string& entry_id,
                                        TaskStatus status,
                                        const nlohmann::json& result,
                                        const std::string& error_msg) = 0;

    /// Check if a completed execution log entry exists for this key.
    virtual bool has_completed_idempotency_key(const std::string& key) = 0;
};

// ── Abstract queue ──────────────────────────────────────────────────────────

class TaskQueue {
public:
    virtual ~TaskQueue() = default;

    /// Push a task id with the given priority.  Returns the sequence number
    /// or -1 on failure.
    virtual int64_t push(const std::string& task_id, int priority) = 0;

    /// Pop the highest-priority task and atomically acquire a lease.
    /// Returns {task_id, fence_token} or nullopt if the queue is empty.
    struct PopResult { std::string task_id; int64_t fence_token; };
    virtual std::optional<PopResult> pop_and_lease(
        const std::string& worker_id, int lease_ttl_s) = 0;

    /// Renew a lease.  Returns true if still the owner.
    virtual bool renew_lease(const std::string& task_id,
                             const std::string& worker_id,
                             int64_t fence_token,
                             int lease_ttl_s) = 0;

    /// Release a lease.  Returns true if still the owner.
    virtual bool release_lease(const std::string& task_id,
                               const std::string& worker_id,
                               int64_t fence_token) = 0;

    /// Check if a lease exists for the given task.
    virtual bool has_lease(const std::string& task_id) = 0;

    /// Current queue depth.
    virtual int64_t size() = 0;
};

}  // namespace dts
