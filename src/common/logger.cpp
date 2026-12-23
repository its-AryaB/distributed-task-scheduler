#include "common/logger.hpp"

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <spdlog/sinks/rotating_file_sink.h>

#include <atomic>
#include <filesystem>
#include <vector>

namespace dts {

namespace {
std::atomic<bool> initialized{false};
}  // namespace

void init_logger(const LoggingConfig& cfg) {
    // Atomic compare-and-swap: only the first caller initialises.
    bool expected = false;
    if (!initialized.compare_exchange_strong(expected, true)) {
        return;
    }

    try {
        std::vector<spdlog::sink_ptr> sinks;

        // Console sink — always present.
        sinks.push_back(std::make_shared<spdlog::sinks::stdout_color_sink_mt>());

        // File sink — only when a path is provided.
        if (!cfg.file.empty()) {
            auto log_dir = std::filesystem::path(cfg.file).parent_path();
            if (!log_dir.empty()) {
                std::filesystem::create_directories(log_dir);
            }
            sinks.push_back(std::make_shared<spdlog::sinks::rotating_file_sink_mt>(
                cfg.file,
                static_cast<std::size_t>(cfg.max_size_mb) * 1024 * 1024,
                cfg.max_files
            ));
        }

        auto logger = std::make_shared<spdlog::logger>(
            "dts", sinks.begin(), sinks.end()
        );

        logger->set_level(spdlog::level::from_str(cfg.level));
        logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [%t] %v");

        spdlog::set_default_logger(logger);
        spdlog::info("Logger initialised  level={}", cfg.level);
    } catch (...) {
        // Init failed — allow a future retry.
        initialized.store(false);
        throw;
    }
}

void reset_logger() {
    spdlog::shutdown();
    initialized.store(false);
}

}  // namespace dts
