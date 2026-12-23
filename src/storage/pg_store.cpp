
#include <ctime>
#include <iomanip>
#include <sstream>

#include "storage/pg_store.hpp"
#include <spdlog/spdlog.h>

#include <cstring>
#include <stdexcept>
#include <vector>

namespace dts {

// ═══════════════════════════════════════════════════════════════════════════
// PgConnection
// ═══════════════════════════════════════════════════════════════════════════

PgConnection::PgConnection(const PostgresConfig& cfg) {
    std::string conninfo =
        "host=" + cfg.host +
        " port=" + std::to_string(cfg.port) +
        " dbname=" + cfg.dbname +
        " user=" + cfg.user +
        " password=" + cfg.password +
        " connect_timeout=5";

    conn_ = PQconnectdb(conninfo.c_str());

    if (PQstatus(conn_) != CONNECTION_OK) {
        std::string err = PQerrorMessage(conn_);
        PQfinish(conn_);
        conn_ = nullptr;
        throw std::runtime_error("PG connect failed: " + err);
    }
}

PgConnection::~PgConnection() {
    if (conn_) {
        PQfinish(conn_);
    }
}

bool PgConnection::ok() const {
    std::lock_guard<std::mutex> lock(mu_);
    return conn_ && PQstatus(conn_) == CONNECTION_OK;
}

PGresult* PgConnection::exec(
    const std::string& sql,
    const std::vector<std::string>& params) {

    std::lock_guard<std::mutex> lock(mu_);

    if (!conn_) {
        return nullptr;
    }

    if (params.empty()) {
        return PQexec(conn_, sql.c_str());
    }

    std::vector<const char*> vals;
    vals.reserve(params.size());

    for (const auto& p : params) {
        vals.push_back(p.c_str());
    }

    return PQexecParams(
        conn_,
        sql.c_str(),
        static_cast<int>(params.size()),
        nullptr,
        vals.data(),
        nullptr,
        nullptr,
        0
    );
}

// ═══════════════════════════════════════════════════════════════════════════
// Helpers
// ═══════════════════════════════════════════════════════════════════════════

namespace {

/// Safe field read — returns empty string for NULL.
std::string field(PGresult* res, int row, int col) {
    if (PQgetisnull(res, row, col)) {
        return {};
    }

    return PQgetvalue(res, row, col);
}

int field_int(PGresult* res, int row, int col) {
    auto v = field(res, row, col);
    return v.empty() ? 0 : std::stoi(v);
}

int64_t field_i64(PGresult* res, int row, int col) {
    auto v = field(res, row, col);
    return v.empty() ? 0 : std::stoll(v);
}

bool affected(PGresult* res) {
    if (!res) {
        return false;
    }

    if (PQresultStatus(res) != PGRES_COMMAND_OK &&
        PQresultStatus(res) != PGRES_TUPLES_OK) {
        return false;
    }

    char* n = PQcmdTuples(res);
    return n && n[0] != '0' && n[0] != '\0';
}

/// RAII guard for PGresult.
struct PGResultGuard {
    PGresult* r;

    explicit PGResultGuard(PGresult* p) : r(p) {}

    ~PGResultGuard() {
        if (r) {
            PQclear(r);
        }
    }

    PGresult* get() {
        return r;
    }

    int rows() {
        return r ? PQntuples(r) : 0;
    }

    bool ok() {
        return r && (
            PQresultStatus(r) == PGRES_TUPLES_OK ||
            PQresultStatus(r) == PGRES_COMMAND_OK
        );
    }
};

}  // namespace

// ═══════════════════════════════════════════════════════════════════════════
// PgTaskStore
// ═══════════════════════════════════════════════════════════════════════════

PgTaskStore::PgTaskStore(const PostgresConfig& cfg)
    : conn_(cfg) {

    spdlog::info(
        "PgTaskStore: connected to {}:{}/{}",
        cfg.host,
        cfg.port,
        cfg.dbname
    );
}

Task PgTaskStore::row_to_task(PGresult* res, int row) {
    Task t;

    t.id = field(res, row, PQfnumber(res, "id"));

    auto status_str = field(res, row, PQfnumber(res, "status"));
    t.status = status_from_string(status_str).value_or(TaskStatus::PENDING);

    t.priority = field_int(res, row, PQfnumber(res, "priority"));

    auto payload_str = field(res, row, PQfnumber(res, "payload"));
    t.payload = payload_str.empty()
        ? nlohmann::json::object()
        : nlohmann::json::parse(payload_str);

    auto result_str = field(res, row, PQfnumber(res, "result"));
    t.result = result_str.empty()
        ? nlohmann::json(nullptr)
        : nlohmann::json::parse(result_str);

    t.worker_id = field(res, row, PQfnumber(res, "worker_id"));
    t.fence_token = field_i64(res, row, PQfnumber(res, "fence_token"));
    t.retry_count = field_int(res, row, PQfnumber(res, "retry_count"));
    t.max_retries = field_int(res, row, PQfnumber(res, "max_retries"));
    t.idempotency_key = field(res, row, PQfnumber(res, "idempotency_key"));

    // Parse PostgreSQL timestamps into system_clock time_points.
    auto parse_timestamp = [&](const char* column)
        -> std::optional<TimePoint> {

        int col = PQfnumber(res, column);

        if (col < 0 || PQgetisnull(res, row, col)) {
            return std::nullopt;
        }

        std::tm tm{};
        std::istringstream ss(field(res, row, col));
        ss >> std::get_time(&tm, "%Y-%m-%d %H:%M:%S");

        if (ss.fail()) {
            return std::nullopt;
        }

        // PostgreSQL timestamps are interpreted as UTC.
#ifdef _WIN32
        auto time = _mkgmtime(&tm);
#else
        auto time = timegm(&tm);
#endif

        if (time == static_cast<std::time_t>(-1)) {
            return std::nullopt;
        }

        return Clock::from_time_t(time);
    };

    if (auto value = parse_timestamp("created_at")) {
        t.created_at = *value;
    }

    if (auto value = parse_timestamp("updated_at")) {
        t.updated_at = *value;
    }

    t.started_at = parse_timestamp("started_at");
    t.completed_at = parse_timestamp("completed_at");

    return t;
}

bool PgTaskStore::create_task(const Task& task) {
    PGResultGuard g(conn_.exec(
        "INSERT INTO tasks (id, status, priority, payload, max_retries, "
        "idempotency_key) VALUES ($1, $2, $3, $4, $5, $6) "
        "ON CONFLICT (id) DO NOTHING",
        {
            task.id,
            to_string(task.status),
            std::to_string(task.priority),
            task.payload.dump(),
            std::to_string(task.max_retries),
            task.idempotency_key
        }
    ));

    return affected(g.get());
}

std::optional<Task> PgTaskStore::get_task(const std::string& id) {
    PGResultGuard g(conn_.exec(
        "SELECT * FROM tasks WHERE id = $1",
        {id}
    ));

    if (!g.ok() || g.rows() == 0) {
        return std::nullopt;
    }

    return row_to_task(g.get(), 0);
}

std::vector<Task> PgTaskStore::list_tasks(const TaskFilter& filter) {
    std::string sql = "SELECT * FROM tasks WHERE 1=1";
    std::vector<std::string> params;
    int idx = 1;

    if (filter.status) {
        sql += " AND status = $" + std::to_string(idx++);
        params.push_back(to_string(*filter.status));
    }

    if (filter.priority) {
        sql += " AND priority = $" + std::to_string(idx++);
        params.push_back(std::to_string(*filter.priority));
    }

    sql += " ORDER BY priority ASC, created_at ASC";
    sql += " LIMIT $" + std::to_string(idx++);
    params.push_back(std::to_string(filter.limit));

    sql += " OFFSET $" + std::to_string(idx++);
    params.push_back(std::to_string(filter.offset));

    PGResultGuard g(conn_.exec(sql, params));

    std::vector<Task> out;

    if (g.ok()) {
        for (int i = 0; i < g.rows(); ++i) {
            out.push_back(row_to_task(g.get(), i));
        }
    }

    return out;
}

bool PgTaskStore::update_status(
    const std::string& id,
    TaskStatus expected,
    TaskStatus to) {

    if (!is_valid_transition(expected, to)) {
        return false;
    }

    PGResultGuard g(conn_.exec(
        "UPDATE tasks SET status = $1, updated_at = NOW() "
        "WHERE id = $2 AND status = $3",
        {
            to_string(to),
            id,
            to_string(expected)
        }
    ));

    return affected(g.get());
}

bool PgTaskStore::assign_to_worker(
    const std::string& task_id,
    const std::string& worker_id,
    int64_t fence_token) {

    PGResultGuard g(conn_.exec(
        "UPDATE tasks SET status = 'RUNNING', worker_id = $1, "
        "fence_token = $2, started_at = NOW(), updated_at = NOW() "
        "WHERE id = $3 AND status = 'QUEUED'",
        {
            worker_id,
            std::to_string(fence_token),
            task_id
        }
    ));

    return affected(g.get());
}

bool PgTaskStore::complete_task(
    const std::string& task_id,
    const std::string& worker_id,
    int64_t fence_token,
    TaskStatus terminal,
    const nlohmann::json& result) {

    PGResultGuard g(conn_.exec(
        "UPDATE tasks SET status = $1, result = $2, "
        "completed_at = NOW(), updated_at = NOW() "
        "WHERE id = $3 AND status = 'RUNNING' "
        "AND worker_id = $4 AND fence_token = $5",
        {
            to_string(terminal),
            result.dump(),
            task_id,
            worker_id,
            std::to_string(fence_token)
        }
    ));

    return affected(g.get());
}

bool PgTaskStore::requeue_for_retry(
    const std::string& task_id,
    int64_t expected_fence_token) {

    PGResultGuard g(conn_.exec(
        "UPDATE tasks SET status = 'QUEUED', worker_id = NULL, "
        "retry_count = retry_count + 1, started_at = NULL, "
        "updated_at = NOW() "
        "WHERE id = $1 AND status IN ('FAILED','RUNNING') "
        "AND fence_token = $2",
        {
            task_id,
            std::to_string(expected_fence_token)
        }
    ));

    return affected(g.get());
}

bool PgTaskStore::move_to_dead_letter(const std::string& task_id) {
    PGResultGuard g(conn_.exec(
        "UPDATE tasks SET status = 'DEAD_LETTER', updated_at = NOW() "
        "WHERE id = $1 AND status = 'FAILED'",
        {task_id}
    ));

    return affected(g.get());
}

bool PgTaskStore::cancel_task(const std::string& task_id) {
    PGResultGuard g(conn_.exec(
        "UPDATE tasks SET status = 'CANCELLED', updated_at = NOW() "
        "WHERE id = $1 AND status IN ('PENDING','QUEUED')",
        {task_id}
    ));

    return affected(g.get());
}

std::vector<Task> PgTaskStore::find_stuck_pending(int grace_s, int limit) {
    PGResultGuard g(conn_.exec(
        "SELECT * FROM tasks WHERE status = 'PENDING' "
        "AND created_at < NOW() - ($1 || ' seconds')::interval "
        "ORDER BY priority ASC, created_at ASC "
        "LIMIT $2 FOR UPDATE SKIP LOCKED",
        {
            std::to_string(grace_s),
            std::to_string(limit)
        }
    ));

    std::vector<Task> out;

    if (g.ok()) {
        for (int i = 0; i < g.rows(); ++i) {
            out.push_back(row_to_task(g.get(), i));
        }
    }

    return out;
}

std::vector<Task> PgTaskStore::find_orphaned_running(int stale_s, int limit) {
    PGResultGuard g(conn_.exec(
        "SELECT * FROM tasks WHERE status = 'RUNNING' "
        "AND updated_at < NOW() - ($1 || ' seconds')::interval "
        "ORDER BY updated_at ASC "
        "LIMIT $2 FOR UPDATE SKIP LOCKED",
        {
            std::to_string(stale_s),
            std::to_string(limit)
        }
    ));

    std::vector<Task> out;

    if (g.ok()) {
        for (int i = 0; i < g.rows(); ++i) {
            out.push_back(row_to_task(g.get(), i));
        }
    }

    return out;
}

// ── Execution log ───────────────────────────────────────────────────────────

bool PgTaskStore::create_execution_log(const ExecutionLogEntry& entry) {
    PGResultGuard g(conn_.exec(
        "INSERT INTO execution_log "
        "(id, task_id, idempotency_key, worker_id, fence_token, "
        " attempt_number, started_at, status) "
        "VALUES ($1, $2, $3, $4, $5, $6, NOW(), $7)",
        {
            entry.id,
            entry.task_id,
            entry.idempotency_key.empty()
                ? std::string()
                : entry.idempotency_key,
            entry.worker_id,
            std::to_string(entry.fence_token),
            std::to_string(entry.attempt_number),
            to_string(entry.status)
        }
    ));

    return g.ok();
}

bool PgTaskStore::complete_execution_log(
    const std::string& entry_id,
    TaskStatus status,
    const nlohmann::json& result,
    const std::string& error_msg) {

    PGResultGuard g(conn_.exec(
        "UPDATE execution_log SET status = $1, result = $2, "
        "error_message = $3, completed_at = NOW() WHERE id = $4",
        {
            to_string(status),
            result.dump(),
            error_msg,
            entry_id
        }
    ));

    return affected(g.get());
}

bool PgTaskStore::has_completed_idempotency_key(const std::string& key) {
    PGResultGuard g(conn_.exec(
        "SELECT 1 FROM execution_log "
        "WHERE idempotency_key = $1 AND status = 'COMPLETED' LIMIT 1",
        {key}
    ));

    return g.ok() && g.rows() > 0;
}

}  // namespace dts
