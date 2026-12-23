#include "common/config.hpp"

#include <gtest/gtest.h>
#include <fstream>
#include <filesystem>

namespace fs = std::filesystem;

// ── Helpers ─────────────────────────────────────────────────────────────────

class ConfigTest : public ::testing::Test {
protected:
    fs::path tmp_dir;

    void SetUp() override {
        tmp_dir = fs::temp_directory_path() / "dts_config_test";
        fs::create_directories(tmp_dir);
    }

    void TearDown() override {
        fs::remove_all(tmp_dir);
    }

    /// Write a string to a temp YAML file and return its path.
    std::string write_yaml(const std::string& content,
                           const std::string& name = "test.yaml") {
        auto path = tmp_dir / name;
        std::ofstream out(path);
        out << content;
        return path.string();
    }
};

// ── Happy-path tests ────────────────────────────────────────────────────────

TEST_F(ConfigTest, LoadsFullConfigFromFixture) {
    auto cfg = dts::load_config("fixtures/scheduler.yaml");

    EXPECT_EQ(cfg.server.host, "0.0.0.0");
    EXPECT_EQ(cfg.server.port, 8080);

    EXPECT_EQ(cfg.redis.host, "localhost");
    EXPECT_EQ(cfg.redis.port, 6379);

    EXPECT_EQ(cfg.postgres.host, "localhost");
    EXPECT_EQ(cfg.postgres.port, 5432);
    EXPECT_EQ(cfg.postgres.dbname, "scheduler");
    EXPECT_EQ(cfg.postgres.user, "scheduler");

    EXPECT_EQ(cfg.scheduler.poll_interval_ms, 100u);
    EXPECT_EQ(cfg.scheduler.recovery_sweep_interval_s, 30u);
    EXPECT_EQ(cfg.scheduler.recovery_grace_period_s, 10u);
    EXPECT_EQ(cfg.scheduler.sequence_overflow_limit, 90'000'000'000'000);

    EXPECT_EQ(cfg.worker.pool_size, 4u);
    EXPECT_EQ(cfg.worker.lease_ttl_s, 60u);
    EXPECT_EQ(cfg.worker.lease_renew_interval_s, 15u);
    EXPECT_EQ(cfg.worker.heartbeat_interval_s, 5u);
    EXPECT_EQ(cfg.worker.heartbeat_ttl_s, 15u);

    EXPECT_EQ(cfg.task.default_priority, 5);
    EXPECT_EQ(cfg.task.max_retries, 3);

    EXPECT_EQ(cfg.logging.level, "info");
    EXPECT_EQ(cfg.logging.max_size_mb, 50u);
    EXPECT_EQ(cfg.logging.max_files, 5u);
}

TEST_F(ConfigTest, ReturnsDefaultsWhenFileIsMissing) {
    auto cfg = dts::load_config("/nonexistent/path/config.yaml");

    EXPECT_EQ(cfg.server.host, "0.0.0.0");
    EXPECT_EQ(cfg.server.port, 8080);
    EXPECT_EQ(cfg.redis.port, 6379);
    EXPECT_EQ(cfg.postgres.dbname, "scheduler");
    EXPECT_EQ(cfg.worker.pool_size, 4u);
    EXPECT_EQ(cfg.task.default_priority, 5);
}

TEST_F(ConfigTest, ReturnsDefaultsWhenFileIsEmpty) {
    auto path = write_yaml("");
    auto cfg  = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 8080);
    EXPECT_EQ(cfg.redis.port, 6379);
}

TEST_F(ConfigTest, PartialConfigMergesWithDefaults) {
    auto path = write_yaml(R"(
server:
  port: 9090
worker:
  pool_size: 16
)");
    auto cfg = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 9090);
    EXPECT_EQ(cfg.worker.pool_size, 16u);

    // Everything else keeps defaults.
    EXPECT_EQ(cfg.server.host, "0.0.0.0");
    EXPECT_EQ(cfg.redis.port, 6379);
    EXPECT_EQ(cfg.postgres.dbname, "scheduler");
    EXPECT_EQ(cfg.task.default_priority, 5);
}

TEST_F(ConfigTest, HandlesInvalidYamlGracefully) {
    auto path = write_yaml("{{{{not valid yaml at all!!");
    auto cfg  = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 8080);
}

// ── Range validation tests ──────────────────────────────────────────────────

TEST_F(ConfigTest, NegativePortClampedToDefault) {
    auto path = write_yaml(R"(
server:
  port: -1
redis:
  port: -100
postgres:
  port: -5432
)");
    auto cfg = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 8080)   << "Negative server port should clamp to default";
    EXPECT_EQ(cfg.redis.port, 6379)    << "Negative redis port should clamp to default";
    EXPECT_EQ(cfg.postgres.port, 5432) << "Negative postgres port should clamp to default";
}

TEST_F(ConfigTest, OversizedPortClampedToDefault) {
    auto path = write_yaml(R"(
server:
  port: 70000
redis:
  port: 99999
postgres:
  port: 65536
)");
    auto cfg = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 8080)   << "server port > 65535 should clamp";
    EXPECT_EQ(cfg.redis.port, 6379)    << "redis port > 65535 should clamp";
    EXPECT_EQ(cfg.postgres.port, 5432) << "postgres port > 65535 should clamp";
}

TEST_F(ConfigTest, ZeroPortClampedToDefault) {
    auto path = write_yaml(R"(
server:
  port: 0
redis:
  port: 0
postgres:
  port: 0
)");
    auto cfg = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 8080)   << "server port 0 should clamp";
    EXPECT_EQ(cfg.redis.port, 6379)    << "redis port 0 should clamp";
    EXPECT_EQ(cfg.postgres.port, 5432) << "postgres port 0 should clamp";
}

TEST_F(ConfigTest, BoundaryPortsAccepted) {
    // Min boundary — all three services.
    auto path_min = write_yaml(R"(
server:
  port: 1
redis:
  port: 1
postgres:
  port: 1
)", "min.yaml");
    auto cfg_min = dts::load_config(path_min);
    EXPECT_EQ(cfg_min.server.port, 1);
    EXPECT_EQ(cfg_min.redis.port, 1);
    EXPECT_EQ(cfg_min.postgres.port, 1);

    // Max boundary — all three services.
    auto path_max = write_yaml(R"(
server:
  port: 65535
redis:
  port: 65535
postgres:
  port: 65535
)", "max.yaml");
    auto cfg_max = dts::load_config(path_max);
    EXPECT_EQ(cfg_max.server.port, 65535);
    EXPECT_EQ(cfg_max.redis.port, 65535);
    EXPECT_EQ(cfg_max.postgres.port, 65535);
}

TEST_F(ConfigTest, ZeroPoolSizeClampedToDefault) {
    auto path = write_yaml("worker:\n  pool_size: 0\n");
    auto cfg  = dts::load_config(path);

    EXPECT_EQ(cfg.worker.pool_size, 4u) << "pool_size 0 should clamp to default";
}

TEST_F(ConfigTest, NegativePoolSizeClampedToDefault) {
    auto path = write_yaml("worker:\n  pool_size: -8\n");
    auto cfg  = dts::load_config(path);

    EXPECT_EQ(cfg.worker.pool_size, 4u) << "Negative pool_size should clamp to default";
}

TEST_F(ConfigTest, PriorityOutOfRangeClampedToDefault) {
    auto path_low  = write_yaml("task:\n  default_priority: 0\n", "low.yaml");
    auto path_high = write_yaml("task:\n  default_priority: 11\n", "high.yaml");
    auto path_neg  = write_yaml("task:\n  default_priority: -3\n", "neg.yaml");

    auto cfg_low  = dts::load_config(path_low);
    auto cfg_high = dts::load_config(path_high);
    auto cfg_neg  = dts::load_config(path_neg);

    EXPECT_EQ(cfg_low.task.default_priority, 5)  << "Priority 0 should clamp to default";
    EXPECT_EQ(cfg_high.task.default_priority, 5)  << "Priority 11 should clamp to default";
    EXPECT_EQ(cfg_neg.task.default_priority, 5)   << "Priority -3 should clamp to default";
}

TEST_F(ConfigTest, PriorityBoundariesAccepted) {
    auto path = write_yaml("task:\n  default_priority: 1\n", "p1.yaml");
    auto cfg  = dts::load_config(path);
    EXPECT_EQ(cfg.task.default_priority, 1);

    auto path10 = write_yaml("task:\n  default_priority: 10\n", "p10.yaml");
    auto cfg10  = dts::load_config(path10);
    EXPECT_EQ(cfg10.task.default_priority, 10);
}

TEST_F(ConfigTest, NegativeMaxRetriesClampedToDefault) {
    auto path = write_yaml("task:\n  max_retries: -1\n");
    auto cfg  = dts::load_config(path);

    EXPECT_EQ(cfg.task.max_retries, 3) << "Negative max_retries should clamp to default";
}

TEST_F(ConfigTest, ZeroMaxRetriesAccepted) {
    // Zero retries = task runs once and goes to DEAD_LETTER on failure.
    auto path = write_yaml("task:\n  max_retries: 0\n");
    auto cfg  = dts::load_config(path);

    EXPECT_EQ(cfg.task.max_retries, 0);
}

TEST_F(ConfigTest, ZeroIntervalsClampedToDefault) {
    auto path = write_yaml(R"(
scheduler:
  poll_interval_ms: 0
  recovery_sweep_interval_s: 0
worker:
  lease_ttl_s: 0
  heartbeat_interval_s: 0
)");
    auto cfg = dts::load_config(path);

    EXPECT_EQ(cfg.scheduler.poll_interval_ms, 100u);
    EXPECT_EQ(cfg.scheduler.recovery_sweep_interval_s, 30u);
    EXPECT_EQ(cfg.worker.lease_ttl_s, 60u);
    EXPECT_EQ(cfg.worker.heartbeat_interval_s, 5u);
}

TEST_F(ConfigTest, TypeMismatchFallsBackToDefault) {
    // String where a number is expected.
    auto path = write_yaml(R"(
server:
  port: "not_a_number"
worker:
  pool_size: "big"
)");
    auto cfg = dts::load_config(path);

    EXPECT_EQ(cfg.server.port, 8080);
    EXPECT_EQ(cfg.worker.pool_size, 4u);
}
