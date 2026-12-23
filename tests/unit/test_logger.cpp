#include "common/logger.hpp"

#include <gtest/gtest.h>
#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

class LoggerTest : public ::testing::Test {
protected:
    fs::path tmp_dir;

    void SetUp() override {
        tmp_dir = fs::temp_directory_path() / "dts_logger_test";
        fs::create_directories(tmp_dir);
    }

    void TearDown() override {
        // reset_logger closes file handles and allows re-initialisation.
        // Must come before remove_all so file handles are released first.
        dts::reset_logger();
        // Restore a usable default so later test suites (which may use
        // spdlog from multiple threads) don't hit a lazy-init race.
        auto fallback = spdlog::stdout_color_mt("dts_fallback");
        spdlog::set_default_logger(fallback);
        fs::remove_all(tmp_dir);
    }
};

TEST_F(LoggerTest, InitCreatesLogFile) {
    dts::LoggingConfig cfg;
    cfg.level       = "debug";
    cfg.file        = (tmp_dir / "app.log").string();
    cfg.max_size_mb = 1;
    cfg.max_files   = 2;

    dts::init_logger(cfg);
    spdlog::info("hello from test");
    spdlog::default_logger()->flush();

    EXPECT_TRUE(fs::exists(cfg.file)) << "Log file was not created";
    EXPECT_GT(fs::file_size(cfg.file), 0u) << "Log file is empty";
}

TEST_F(LoggerTest, LogDirectoryCreatedAutomatically) {
    auto nested = tmp_dir / "a" / "b" / "c";
    dts::LoggingConfig cfg;
    cfg.file = (nested / "deep.log").string();

    dts::init_logger(cfg);
    spdlog::info("nested directory test");
    spdlog::default_logger()->flush();

    EXPECT_TRUE(fs::exists(cfg.file));
}

TEST_F(LoggerTest, ReinitializesAfterReset) {
    // First initialisation.
    dts::LoggingConfig cfg1;
    cfg1.file = (tmp_dir / "first.log").string();
    dts::init_logger(cfg1);
    spdlog::info("first logger message");
    spdlog::default_logger()->flush();
    ASSERT_TRUE(fs::exists(cfg1.file));

    // Reset and re-initialise with a different file.
    dts::reset_logger();

    dts::LoggingConfig cfg2;
    cfg2.file = (tmp_dir / "second.log").string();
    dts::init_logger(cfg2);
    spdlog::info("second logger message");
    spdlog::default_logger()->flush();

    EXPECT_TRUE(fs::exists(cfg2.file))
        << "Second log file was not created after reset + re-init";
    EXPECT_GT(fs::file_size(cfg2.file), 0u);
}

TEST_F(LoggerTest, EmptyFilePathRunsConsoleOnly) {
    dts::LoggingConfig cfg;
    cfg.file = "";

    // Should not throw — console-only logger is valid.
    EXPECT_NO_THROW(dts::init_logger(cfg));
    EXPECT_NO_THROW(spdlog::info("console-only message"));
}

TEST_F(LoggerTest, SecondInitCallIsIgnored) {
    dts::LoggingConfig cfg1;
    cfg1.file = (tmp_dir / "first.log").string();
    dts::init_logger(cfg1);

    // Second call with a different path — should be a no-op.
    dts::LoggingConfig cfg2;
    cfg2.file = (tmp_dir / "should_not_exist.log").string();
    dts::init_logger(cfg2);

    spdlog::info("only first logger");
    spdlog::default_logger()->flush();

    EXPECT_TRUE(fs::exists(cfg1.file));
    EXPECT_FALSE(fs::exists(cfg2.file))
        << "Second init_logger call should have been ignored";
}
