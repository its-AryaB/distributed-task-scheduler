#include "common/config.hpp"

#include <yaml-cpp/yaml.h>
#include <spdlog/spdlog.h>
#include <fstream>
#include <limits>
#include <stdexcept>

namespace dts {

namespace {

/// Read a string scalar, returning `fallback` when absent or wrong type.
std::string get_str(const YAML::Node& node, const std::string& key,
                    const std::string& fallback) {
    if (node[key]) {
        try {
            return node[key].as<std::string>();
        } catch (const YAML::Exception&) {}
    }
    return fallback;
}

/// Read a numeric scalar as int64_t, validate it lies in [min_val, max_val],
/// and narrow-cast to T.  Out-of-range or unparseable values fall back to
/// `fallback` with a warning.
template <typename T>
T get_ranged(const YAML::Node& node, const std::string& key, T fallback,
             int64_t min_val, int64_t max_val, const char* field_name) {
    if (!node[key]) {
        return fallback;
    }
    int64_t raw;
    try {
        raw = node[key].as<int64_t>();
    } catch (const YAML::Exception&) {
        return fallback;
    }
    if (raw < min_val || raw > max_val) {
        spdlog::warn("Config: {} = {} out of range [{}, {}], using default {}",
                      field_name, raw, min_val, max_val,
                      static_cast<int64_t>(fallback));
        return fallback;
    }
    return static_cast<T>(raw);
}

}  // namespace

AppConfig load_config(const std::string& path) {
    AppConfig cfg;

    YAML::Node root;
    try {
        std::ifstream fin(path);
        if (!fin.is_open()) {
            spdlog::warn("Config file not found: {}. Using defaults.", path);
            return cfg;
        }
        root = YAML::Load(fin);
    } catch (const YAML::Exception& e) {
        spdlog::warn("Failed to parse config file: {}. Using defaults.", e.what());
        return cfg;
    }

    // ── server ──────────────────────────────────────────────────────────
    if (auto s = root["server"]) {
        cfg.server.host = get_str(s, "host", cfg.server.host);
        cfg.server.port = get_ranged<uint16_t>(
            s, "port", cfg.server.port, 1, 65535, "server.port");
    }

    // ── redis ───────────────────────────────────────────────────────────
    if (auto r = root["redis"]) {
        cfg.redis.host = get_str(r, "host", cfg.redis.host);
        cfg.redis.port = get_ranged<uint16_t>(
            r, "port", cfg.redis.port, 1, 65535, "redis.port");
    }

    // ── postgres ────────────────────────────────────────────────────────
    if (auto p = root["postgres"]) {
        cfg.postgres.host     = get_str(p, "host",     cfg.postgres.host);
        cfg.postgres.port     = get_ranged<uint16_t>(
            p, "port", cfg.postgres.port, 1, 65535, "postgres.port");
        cfg.postgres.dbname   = get_str(p, "dbname",   cfg.postgres.dbname);
        cfg.postgres.user     = get_str(p, "user",     cfg.postgres.user);
        cfg.postgres.password = get_str(p, "password", cfg.postgres.password);
    }

    // ── scheduler ───────────────────────────────────────────────────────
    if (auto sc = root["scheduler"]) {
        constexpr int64_t U32MAX = std::numeric_limits<uint32_t>::max();

        cfg.scheduler.poll_interval_ms = get_ranged<uint32_t>(
            sc, "poll_interval_ms", cfg.scheduler.poll_interval_ms,
            1, U32MAX, "scheduler.poll_interval_ms");

        cfg.scheduler.recovery_sweep_interval_s = get_ranged<uint32_t>(
            sc, "recovery_sweep_interval_s", cfg.scheduler.recovery_sweep_interval_s,
            1, U32MAX, "scheduler.recovery_sweep_interval_s");

        cfg.scheduler.recovery_grace_period_s = get_ranged<uint32_t>(
            sc, "recovery_grace_period_s", cfg.scheduler.recovery_grace_period_s,
            1, U32MAX, "scheduler.recovery_grace_period_s");

        cfg.scheduler.sequence_overflow_limit = get_ranged<int64_t>(
            sc, "sequence_overflow_limit", cfg.scheduler.sequence_overflow_limit,
            1, std::numeric_limits<int64_t>::max(),
            "scheduler.sequence_overflow_limit");
    }

    // ── worker ──────────────────────────────────────────────────────────
    if (auto w = root["worker"]) {
        constexpr int64_t U32MAX = std::numeric_limits<uint32_t>::max();

        cfg.worker.pool_size = get_ranged<uint32_t>(
            w, "pool_size", cfg.worker.pool_size,
            1, U32MAX, "worker.pool_size");

        cfg.worker.lease_ttl_s = get_ranged<uint32_t>(
            w, "lease_ttl_s", cfg.worker.lease_ttl_s,
            1, U32MAX, "worker.lease_ttl_s");

        cfg.worker.lease_renew_interval_s = get_ranged<uint32_t>(
            w, "lease_renew_interval_s", cfg.worker.lease_renew_interval_s,
            1, U32MAX, "worker.lease_renew_interval_s");

        cfg.worker.heartbeat_interval_s = get_ranged<uint32_t>(
            w, "heartbeat_interval_s", cfg.worker.heartbeat_interval_s,
            1, U32MAX, "worker.heartbeat_interval_s");

        cfg.worker.heartbeat_ttl_s = get_ranged<uint32_t>(
            w, "heartbeat_ttl_s", cfg.worker.heartbeat_ttl_s,
            1, U32MAX, "worker.heartbeat_ttl_s");
    }

    // ── task ────────────────────────────────────────────────────────────
    if (auto t = root["task"]) {
        cfg.task.default_priority = get_ranged<int>(
            t, "default_priority", cfg.task.default_priority,
            1, 10, "task.default_priority");

        cfg.task.max_retries = get_ranged<int>(
            t, "max_retries", cfg.task.max_retries,
            0, 1000, "task.max_retries");
    }

    // ── logging ─────────────────────────────────────────────────────────
    if (auto l = root["logging"]) {
        constexpr int64_t U32MAX = std::numeric_limits<uint32_t>::max();

        cfg.logging.level   = get_str(l, "level", cfg.logging.level);
        cfg.logging.file    = get_str(l, "file",  cfg.logging.file);

        cfg.logging.max_size_mb = get_ranged<uint32_t>(
            l, "max_size_mb", cfg.logging.max_size_mb,
            1, U32MAX, "logging.max_size_mb");

        cfg.logging.max_files = get_ranged<uint32_t>(
            l, "max_files", cfg.logging.max_files,
            1, U32MAX, "logging.max_files");
    }

    return cfg;
}

}  // namespace dts
