#include "common/config.hpp"
#include "common/logger.hpp"
#include "common/uuid.hpp"
#include "storage/memory_store.hpp"
#include "storage/redis_queue.hpp"
#include "storage/pg_store.hpp"
#include "scheduler/scheduler.hpp"
#include "worker/worker.hpp"
#include "api/server.hpp"

#include <spdlog/spdlog.h>

#include <atomic>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>

// ── Signal handling ─────────────────────────────────────────────────────────
namespace {

std::atomic<bool> g_running{true};

void signal_handler(int /*sig*/) {
    g_running.store(false);
}

void print_usage(const char* prog) {
    std::cout
        << "Usage: " << prog << " [options]\n"
        << "\n"
        << "Options:\n"
        << "  --mode=<mode>        Run mode: all | api | scheduler | worker  (default: all)\n"
        << "  --backend=<backend>  Storage: memory | redis+pg  (default: memory)\n"
        << "  --config=<path>      Path to scheduler.yaml  (default: config/scheduler.yaml)\n"
        << "  --help               Show this message\n";
}

std::string extract_flag(const std::string& arg, const std::string& prefix) {
    if (arg.rfind(prefix, 0) == 0) {
        return arg.substr(prefix.size());
    }
    return {};
}

}  // namespace

// ── Default task executor ───────────────────────────────────────────────────

static std::pair<bool, nlohmann::json> default_executor(const dts::Task& task) {
    int sleep_ms = 0;
    if (task.payload.contains("sleep_ms") && task.payload["sleep_ms"].is_number()) {
        sleep_ms = task.payload["sleep_ms"].get<int>();
    }
    if (sleep_ms > 0) {
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    if (task.payload.contains("fail") && task.payload["fail"].get<bool>()) {
        return {false, {{"error", "deliberate failure"}}};
    }
    return {true, {{"status", "completed"}}};
}

// ── Entry point ─────────────────────────────────────────────────────────────

int main(int argc, char* argv[]) {
    std::string mode        = "all";
    std::string backend     = "memory";
    std::string config_path = "config/scheduler.yaml";

    for (int i = 1; i < argc; ++i) {
        std::string arg(argv[i]);
        if (arg == "--help" || arg == "-h") { print_usage(argv[0]); return EXIT_SUCCESS; }
        if (auto v = extract_flag(arg, "--mode=");    !v.empty()) { mode = v;        continue; }
        if (auto v = extract_flag(arg, "--backend=");  !v.empty()) { backend = v;    continue; }
        if (auto v = extract_flag(arg, "--config=");  !v.empty()) { config_path = v; continue; }
        std::cerr << "Unknown option: " << arg << "\n";
        print_usage(argv[0]);
        return EXIT_FAILURE;
    }

    if (mode != "all" && mode != "api" && mode != "scheduler" && mode != "worker") {
        std::cerr << "Invalid mode: " << mode << "\n";
        return EXIT_FAILURE;
    }
    if (backend != "memory" && backend != "redis+pg") {
        std::cerr << "Invalid backend: " << backend
                  << " (use 'memory' or 'redis+pg')\n";
        return EXIT_FAILURE;
    }

    auto cfg = dts::load_config(config_path);
    dts::init_logger(cfg.logging);

    spdlog::info("Distributed Task Scheduler v{}", "0.1.0");
    spdlog::info("Mode: {}  Backend: {}", mode, backend);

    // ── Storage backends ────────────────────────────────────────────────
    std::shared_ptr<dts::TaskStore> store;
    std::shared_ptr<dts::TaskQueue> queue;

    if (backend == "redis+pg") {
        spdlog::info("Connecting to PostgreSQL {}:{}/{}",
                      cfg.postgres.host, cfg.postgres.port, cfg.postgres.dbname);
        store = std::make_shared<dts::PgTaskStore>(cfg.postgres);

        spdlog::info("Connecting to Redis {}:{}",
                      cfg.redis.host, cfg.redis.port);
        queue = std::make_shared<dts::RedisTaskQueue>(
            cfg.redis, cfg.scheduler.sequence_overflow_limit);
    } else {
        spdlog::info("Storage: in-memory (data is not persisted)");
        store = std::make_shared<dts::MemoryTaskStore>();
        queue = std::make_shared<dts::MemoryTaskQueue>();
    }

    // ── Scheduler ───────────────────────────────────────────────────────
    dts::RetryPolicy retry;
    retry.max_retries = cfg.task.max_retries;

    auto scheduler = std::make_shared<dts::Scheduler>(
        store, queue, cfg.scheduler, retry);

    // ── Worker pool ─────────────────────────────────────────────────────
    auto workers = std::make_unique<dts::WorkerPool>(store, queue, cfg.worker);
    workers->set_executor(default_executor);
    workers->set_completion_callback(
        [&scheduler](const std::string& task_id, int64_t fence_token, bool ok) {
            if (!ok) scheduler->handle_task_failure(task_id, fence_token);
        });

    auto* wp = workers.get();
    scheduler->set_dispatch(
        [wp](const std::string& task_id, int64_t fence_token) {
            return wp->submit({task_id, fence_token});
        });

    // ── API server ──────────────────────────────────────────────────────
    auto api = std::make_unique<dts::ApiServer>(
        store, queue, scheduler, cfg.server, cfg.task);

    // ── Start ───────────────────────────────────────────────────────────
    std::signal(SIGINT,  signal_handler);
    std::signal(SIGTERM, signal_handler);

    if (mode == "all" || mode == "worker")    workers->start();
    if (mode == "all" || mode == "scheduler") scheduler->start();

    if (mode == "all" || mode == "api") {
        spdlog::info("API listening on {}:{}", cfg.server.host, cfg.server.port);
        std::thread api_thread([&api, &cfg] {
            api->server().listen(cfg.server.host, cfg.server.port);
        });
        while (g_running.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        spdlog::info("Shutdown signal received");
        api->server().stop();
        if (api_thread.joinable()) api_thread.join();
    } else {
        while (g_running.load())
            std::this_thread::sleep_for(std::chrono::milliseconds(200));
        spdlog::info("Shutdown signal received");
    }

    scheduler->stop();
    workers->stop();
    spdlog::info("All components stopped. Exiting.");
    return EXIT_SUCCESS;
}
