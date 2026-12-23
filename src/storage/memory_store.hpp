#pragma once

#include "storage/storage.hpp"
#include <map>
#include <mutex>
#include <set>

namespace dts {

/// In-memory TaskStore for unit tests.  Thread-safe via a single mutex.
class MemoryTaskStore : public TaskStore {
public:
    bool create_task(const Task& task) override;
    std::optional<Task> get_task(const std::string& id) override;
    std::vector<Task> list_tasks(const TaskFilter& filter) override;
    bool update_status(const std::string& id,
                       TaskStatus expected, TaskStatus to) override;
    bool assign_to_worker(const std::string& task_id,
                          const std::string& worker_id,
                          int64_t fence_token) override;
    bool complete_task(const std::string& task_id,
                       const std::string& worker_id,
                       int64_t fence_token,
                       TaskStatus terminal,
                       const nlohmann::json& result) override;
    bool requeue_for_retry(const std::string& task_id,
                           int64_t expected_fence_token) override;
    bool move_to_dead_letter(const std::string& task_id) override;
    bool cancel_task(const std::string& task_id) override;
    std::vector<Task> find_stuck_pending(int grace_s, int limit) override;
    std::vector<Task> find_orphaned_running(int stale_s, int limit) override;

    bool create_execution_log(const ExecutionLogEntry& entry) override;
    bool complete_execution_log(const std::string& entry_id,
                                TaskStatus status,
                                const nlohmann::json& result,
                                const std::string& error_msg) override;
    bool has_completed_idempotency_key(const std::string& key) override;

    // Test helpers.
    size_t task_count() const;
    void   clear();

private:
    mutable std::mutex mu_;
    std::map<std::string, Task> tasks_;
    std::map<std::string, ExecutionLogEntry> exec_log_;
};

/// In-memory TaskQueue for unit tests.  Mimics Redis sorted-set + lease
/// semantics without network.
class MemoryTaskQueue : public TaskQueue {
public:
    int64_t push(const std::string& task_id, int priority) override;
    std::optional<PopResult> pop_and_lease(
        const std::string& worker_id, int lease_ttl_s) override;
    bool renew_lease(const std::string& task_id,
                     const std::string& worker_id,
                     int64_t fence_token, int lease_ttl_s) override;
    bool release_lease(const std::string& task_id,
                       const std::string& worker_id,
                       int64_t fence_token) override;
    bool has_lease(const std::string& task_id) override;
    int64_t size() override;

    // Test helper: expire all leases (simulates time passing).
    void expire_all_leases();

private:
    mutable std::mutex mu_;
    int64_t seq_ = 0;

    struct QueueEntry {
        std::string task_id;
        double      score;
        bool operator<(const QueueEntry& o) const { return score < o.score; }
    };
    std::set<QueueEntry> queue_;
    std::set<std::string> queued_ids_;

    struct Lease {
        std::string worker_id;
        int64_t     fence_token;
    };
    std::map<std::string, Lease> leases_;
    std::map<std::string, int64_t> fence_counters_;
};

}  // namespace dts
