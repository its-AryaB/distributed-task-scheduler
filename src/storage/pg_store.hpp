#pragma once

#include "storage/storage.hpp"
#include "common/config.hpp"

#include <libpq-fe.h>
#include <memory>
#include <string>
#include <mutex>

namespace dts {

/// RAII wrapper around a libpq connection.
class PgConnection {
public:
    explicit PgConnection(const PostgresConfig& cfg);
    ~PgConnection();

    PgConnection(const PgConnection&) = delete;
    PgConnection& operator=(const PgConnection&) = delete;

    /// Execute a parameterised query. Caller must PQclear() the result.
    PGresult* exec(const std::string& sql,
                   const std::vector<std::string>& params = {});

    bool ok() const;

private:
    PGconn* conn_ = nullptr;
    mutable std::mutex mu_;
};

/// PostgreSQL-backed TaskStore using libpq.
class PgTaskStore : public TaskStore {
public:
    explicit PgTaskStore(const PostgresConfig& cfg);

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

private:
    Task row_to_task(PGresult* res, int row);
    PgConnection conn_;
};

}  // namespace dts