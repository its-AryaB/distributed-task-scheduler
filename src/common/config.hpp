#pragma once

#include <cstdint>
#include <string>

namespace dts {

/// Server (REST API) configuration.
struct ServerConfig {
    std::string host = "0.0.0.0";
    uint16_t    port = 8080;
};

/// Redis connection configuration.
struct RedisConfig {
    std::string host = "localhost";
    uint16_t    port = 6379;
};

/// PostgreSQL connection configuration.
struct PostgresConfig {
    std::string host     = "localhost";
    uint16_t    port     = 5432;
    std::string dbname   = "scheduler";
    std::string user     = "scheduler";
    std::string password = "scheduler_pass";
};

/// Core scheduler behaviour.
struct SchedulerConfig {
    uint32_t poll_interval_ms          = 100;
    uint32_t recovery_sweep_interval_s = 30;
    uint32_t recovery_grace_period_s   = 10;
    int64_t  sequence_overflow_limit   = 90'000'000'000'000;  // 9 * 10^13
};

/// Worker pool behaviour.
struct WorkerConfig {
    uint32_t pool_size              = 4;
    uint32_t lease_ttl_s            = 60;
    uint32_t lease_renew_interval_s = 15;
    uint32_t heartbeat_interval_s   = 5;
    uint32_t heartbeat_ttl_s        = 15;
};

/// Default task settings.
struct TaskConfig {
    int      default_priority = 5;
    int      max_retries      = 3;
};

/// Logging settings.
struct LoggingConfig {
    std::string level       = "info";
    std::string file        = "logs/scheduler.log";
    uint32_t    max_size_mb = 50;
    uint32_t    max_files   = 5;
};

/// Top-level application configuration, mirrors scheduler.yaml.
struct AppConfig {
    ServerConfig    server;
    RedisConfig     redis;
    PostgresConfig  postgres;
    SchedulerConfig scheduler;
    WorkerConfig    worker;
    TaskConfig      task;
    LoggingConfig   logging;
};

/// Load configuration from a YAML file.  Falls back to defaults for any
/// missing key so the application can always start.
AppConfig load_config(const std::string& path);

}  // namespace dts
