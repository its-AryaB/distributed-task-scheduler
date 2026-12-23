#include "worker/worker.hpp"
#include "storage/memory_store.hpp"
#include "common/uuid.hpp"

#include <gtest/gtest.h>
#include <atomic>
#include <chrono>
#include <thread>

using namespace dts;

class WorkerTest : public ::testing::Test {
protected:
    std::shared_ptr<MemoryTaskStore> store = std::make_shared<MemoryTaskStore>();
    std::shared_ptr<MemoryTaskQueue> queue = std::make_shared<MemoryTaskQueue>();
    WorkerConfig cfg;

    void SetUp() override {
        cfg.pool_size = 2;
        cfg.lease_ttl_s = 60;
    }

    /// Create a task via the proper flow: PENDING → QUEUED → pop → RUNNING.
    /// Returns the task with the queue-generated fence token.
    Task make_running_task(const std::string& worker_id = "scheduler") {
        Task t;
        t.id          = generate_uuid();
        t.priority    = 5;
        t.payload     = {{"type", "test"}};
        store->create_task(t);
        store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
        queue->push(t.id, t.priority);
        auto pop = queue->pop_and_lease(worker_id, 60);
        store->assign_to_worker(t.id, worker_id, pop->fence_token);
        return *store->get_task(t.id);
    }
};

TEST_F(WorkerTest, ExecutesTaskToCompletion) {
    auto t = make_running_task();

    std::atomic<bool> completed{false};
    WorkerPool pool(store, queue, cfg);
    pool.set_executor([](const Task& task) -> std::pair<bool, nlohmann::json> {
        return {true, {{"result", "done"}}};
    });
    pool.set_completion_callback([&](auto&, auto, bool ok) {
        completed = true;
    });
    pool.start();
    pool.submit({t.id, t.fence_token});

    // Wait for completion.
    for (int i = 0; i < 50 && !completed; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));

    pool.stop();
    EXPECT_TRUE(completed);
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::COMPLETED);
}

TEST_F(WorkerTest, FailedExecutionSetsFailedStatus) {
    auto t = make_running_task();

    std::atomic<bool> done{false};
    WorkerPool pool(store, queue, cfg);
    pool.set_executor([](const Task&) -> std::pair<bool, nlohmann::json> {
        return {false, {{"error", "boom"}}};
    });
    pool.set_completion_callback([&](auto&, auto, bool) { done = true; });
    pool.start();
    pool.submit({t.id, t.fence_token});

    for (int i = 0; i < 50 && !done; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pool.stop();

    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::FAILED);
}

TEST_F(WorkerTest, IdempotencyKeySkipsDuplicate) {
    // Create a task with an idempotency key via proper flow.
    Task t2;
    t2.id              = generate_uuid();
    t2.priority        = 5;
    t2.payload         = {{"type", "idem_test"}};
    t2.idempotency_key = "unique-key-123";
    store->create_task(t2);
    store->update_status(t2.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    queue->push(t2.id, t2.priority);
    auto pop = queue->pop_and_lease("scheduler", 60);
    store->assign_to_worker(t2.id, "scheduler", pop->fence_token);
    t2 = *store->get_task(t2.id);

    // Mark this key as already completed in the execution log.
    ExecutionLogEntry e;
    e.id              = generate_uuid();
    e.task_id         = "other-task";
    e.idempotency_key = "unique-key-123";
    e.worker_id       = "w-old";
    e.fence_token     = 0;
    e.status          = TaskStatus::COMPLETED;
    store->create_execution_log(e);

    std::atomic<int> exec_count{0};
    WorkerPool pool(store, queue, cfg);
    pool.set_executor([&](const Task&) -> std::pair<bool, nlohmann::json> {
        exec_count++;
        return {true, {}};
    });
    pool.start();
    pool.submit({t2.id, t2.fence_token});

    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    pool.stop();

    // Executor should NOT have been called — idempotency key was already done.
    EXPECT_EQ(exec_count.load(), 0);
    EXPECT_EQ(store->get_task(t2.id)->status, TaskStatus::COMPLETED);
}

TEST_F(WorkerTest, MultipleConcurrentTasks) {
    std::atomic<int> exec_count{0};
    std::atomic<int> done_count{0};

    WorkerPool pool(store, queue, cfg);
    pool.set_executor([&](const Task&) -> std::pair<bool, nlohmann::json> {
        exec_count++;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return {true, {}};
    });
    pool.set_completion_callback([&](auto&, auto, bool) { done_count++; });
    pool.start();

    constexpr int N = 10;
    for (int i = 0; i < N; ++i) {
        auto t = make_running_task();
        pool.submit({t.id, t.fence_token});
    }

    for (int i = 0; i < 100 && done_count < N; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    pool.stop();

    EXPECT_EQ(done_count.load(), N);
    EXPECT_EQ(exec_count.load(), N);
}
