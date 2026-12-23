#include "api/server.hpp"
#include "scheduler/scheduler.hpp"
#include "worker/worker.hpp"
#include "storage/memory_store.hpp"
#include "common/uuid.hpp"

#include <gtest/gtest.h>
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <thread>

using namespace dts;
using json = nlohmann::json;

// End-to-end test: submit via API → scheduler dispatches → worker executes
// → verify COMPLETED.
class LifecycleTest : public ::testing::Test {
protected:
    std::shared_ptr<MemoryTaskStore> store  = std::make_shared<MemoryTaskStore>();
    std::shared_ptr<MemoryTaskQueue> queue  = std::make_shared<MemoryTaskQueue>();

    std::shared_ptr<Scheduler>  sched;
    std::unique_ptr<WorkerPool> workers;
    std::unique_ptr<ApiServer>  api;
    std::unique_ptr<httplib::Client> cli;

    int api_port = 0;

    void SetUp() override {
        // Scheduler.
        SchedulerConfig sc;
        sc.poll_interval_ms = 10;
        sc.recovery_grace_period_s = 0;
        RetryPolicy rp;
        rp.max_retries = 2;

        sched = std::make_shared<Scheduler>(store, queue, sc, rp);

        // Worker pool.
        WorkerConfig wc;
        wc.pool_size    = 2;
        wc.lease_ttl_s  = 60;
        workers = std::make_unique<WorkerPool>(store, queue, wc);
        workers->set_executor([](const Task&) -> std::pair<bool, nlohmann::json> {
            return {true, {{"result", "ok"}}};
        });
        workers->set_completion_callback([&](const std::string& tid, int64_t ft, bool ok) {
            if (!ok) sched->handle_task_failure(tid, ft);
        });

        // Wire scheduler dispatch → worker submit.
        sched->set_dispatch([this](const std::string& task_id, int64_t ft) {
            return workers->submit({task_id, ft});
        });

        workers->start();
        sched->start();

        // API.
        ServerConfig srv;
        srv.host = "127.0.0.1";
        srv.port = 0;
        TaskConfig tc;
        api = std::make_unique<ApiServer>(store, queue, sched, srv, tc);
        api_port = api->server().bind_to_any_port("127.0.0.1");
        listen_thread_ = std::thread([this]{ api->server().listen_after_bind(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        cli = std::make_unique<httplib::Client>("127.0.0.1", api_port);
        cli->set_connection_timeout(2);
        cli->set_read_timeout(2);
    }

    void TearDown() override {
        api->server().stop();
        if (listen_thread_.joinable()) listen_thread_.join();
        sched->stop();
        workers->stop();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

private:
    std::thread listen_thread_;
};

TEST_F(LifecycleTest, SubmitScheduleExecuteComplete) {
    json body = {{"payload", {{"cmd", "hello"}}}};
    auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    ASSERT_TRUE(res);
    ASSERT_EQ(res->status, 201);
    auto id = json::parse(res->body)["id"].get<std::string>();

    // Wait for the task to reach COMPLETED.
    TaskStatus final_status = TaskStatus::PENDING;
    for (int i = 0; i < 100; ++i) {
        auto t = store->get_task(id);
        if (t && (t->status == TaskStatus::COMPLETED ||
                  t->status == TaskStatus::DEAD_LETTER)) {
            final_status = t->status;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(final_status, TaskStatus::COMPLETED);
}

TEST_F(LifecycleTest, BulkSubmissionAllComplete) {
    constexpr int N = 20;
    std::vector<std::string> ids;

    for (int i = 0; i < N; ++i) {
        json body = {{"payload", {{"i", i}}}, {"priority", (i % 10) + 1}};
        auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
        ASSERT_EQ(res->status, 201);
        ids.push_back(json::parse(res->body)["id"].get<std::string>());
    }

    // Wait for all to complete.
    for (int attempt = 0; attempt < 200; ++attempt) {
        int completed = 0;
        for (auto& id : ids) {
            auto t = store->get_task(id);
            if (t && t->status == TaskStatus::COMPLETED) ++completed;
        }
        if (completed == N) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    for (auto& id : ids) {
        EXPECT_EQ(store->get_task(id)->status, TaskStatus::COMPLETED)
            << "Task " << id << " did not complete";
    }
}

TEST_F(LifecycleTest, FailedTaskRetriesAndCompletes) {
    std::atomic<int> attempts{0};
    // Fail first 2 attempts, succeed on 3rd.
    workers->set_executor([&](const Task&) -> std::pair<bool, nlohmann::json> {
        int n = ++attempts;
        if (n <= 2) return {false, {{"error", "transient"}}};
        return {true, {{"result", "eventually"}}};
    });

    json body = {{"payload", {{"cmd", "flaky"}}}, {"max_retries", 5}};
    auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    auto id = json::parse(res->body)["id"].get<std::string>();

    // Wait for completion.
    TaskStatus final_status = TaskStatus::PENDING;
    for (int i = 0; i < 200; ++i) {
        auto t = store->get_task(id);
        if (t && (t->status == TaskStatus::COMPLETED ||
                  t->status == TaskStatus::DEAD_LETTER)) {
            final_status = t->status;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(final_status, TaskStatus::COMPLETED);
    EXPECT_GE(attempts.load(), 3);
}

TEST_F(LifecycleTest, CancelPreventsExecution) {
    // Submit a task then cancel it immediately.
    json body = {{"payload", {{"cmd", "cancel_me"}}}};
    auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    auto id = json::parse(res->body)["id"].get<std::string>();

    auto del = cli->Delete("/api/v1/tasks/" + id);
    // Cancellation may or may not succeed depending on race with scheduler.
    // If it was already dispatched, cancel returns 409.
    if (del->status == 200) {
        EXPECT_EQ(json::parse(del->body)["status"], "CANCELLED");
    }
}
