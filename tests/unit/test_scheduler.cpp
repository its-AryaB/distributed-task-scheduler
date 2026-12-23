#include "scheduler/scheduler.hpp"
#include "storage/memory_store.hpp"
#include "common/uuid.hpp"

#include <gtest/gtest.h>

using namespace dts;

class SchedulerTest : public ::testing::Test {
protected:
    std::shared_ptr<MemoryTaskStore> store  = std::make_shared<MemoryTaskStore>();
    std::shared_ptr<MemoryTaskQueue> queue  = std::make_shared<MemoryTaskQueue>();
    SchedulerConfig cfg;
    RetryPolicy     retry;

    std::unique_ptr<Scheduler> sched;

    void SetUp() override {
        cfg.poll_interval_ms          = 10;
        cfg.recovery_sweep_interval_s = 1;
        cfg.recovery_grace_period_s   = 0;  // immediate for tests
        retry.max_retries = 3;

        sched = std::make_unique<Scheduler>(store, queue, cfg, retry);
    }

    Task enqueue_task(int priority = 5) {
        Task t;
        t.id       = generate_uuid();
        t.priority = priority;
        t.payload  = {{"type", "test"}};
        store->create_task(t);
        store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
        queue->push(t.id, t.priority);
        return t;
    }
};

TEST_F(SchedulerTest, DispatchOneCallsCallback) {
    auto t = enqueue_task();
    bool dispatched = false;
    std::string dispatched_id;

    sched->set_dispatch([&](const std::string& id, int64_t ft) {
        dispatched = true;
        dispatched_id = id;
        return true;
    });

    ASSERT_TRUE(sched->dispatch_one());
    EXPECT_TRUE(dispatched);
    EXPECT_EQ(dispatched_id, t.id);
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::RUNNING);
}

TEST_F(SchedulerTest, DispatchOneReturnsFalseWhenEmpty) {
    sched->set_dispatch([](auto&, auto) { return true; });
    EXPECT_FALSE(sched->dispatch_one());
}

TEST_F(SchedulerTest, RecoverStuckPendingTasks) {
    // Create a task that's stuck in PENDING (not in queue).
    Task t;
    t.id = generate_uuid();
    t.priority = 3;
    t.payload  = {{"type", "stuck"}};
    // Backdated to look stuck.
    t.created_at = Clock::now() - std::chrono::seconds(60);
    store->create_task(t);

    int recovered = sched->recover_stuck_pending();
    EXPECT_EQ(recovered, 1);
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::QUEUED);
    EXPECT_EQ(queue->size(), 1);
}

TEST_F(SchedulerTest, HandleFailureRetriesWhenAllowed) {
    auto t = enqueue_task();
    sched->set_dispatch([](auto&, auto) { return true; });
    sched->dispatch_one();

    auto got = store->get_task(t.id);
    int64_t ft = got->fence_token;

    // Mark as failed.
    store->complete_task(t.id, got->worker_id, ft, TaskStatus::FAILED, nullptr);

    EXPECT_TRUE(sched->handle_task_failure(t.id, ft));
    auto after = store->get_task(t.id);
    EXPECT_EQ(after->status, TaskStatus::QUEUED);
    EXPECT_EQ(after->retry_count, 1);
}

TEST_F(SchedulerTest, HandleFailureDeadLettersWhenRetriesExhausted) {
    retry.max_retries = 0;
    sched = std::make_unique<Scheduler>(store, queue, cfg, retry);

    auto t = enqueue_task();
    sched->set_dispatch([](auto&, auto) { return true; });
    sched->dispatch_one();

    auto got = store->get_task(t.id);
    sched->handle_task_failure(t.id, got->fence_token);

    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::DEAD_LETTER);
}

TEST_F(SchedulerTest, PriorityOrderPreserved) {
    auto low  = enqueue_task(10);
    auto high = enqueue_task(1);

    std::vector<std::string> order;
    sched->set_dispatch([&](const std::string& id, int64_t) {
        order.push_back(id);
        return true;
    });

    sched->dispatch_one();
    sched->dispatch_one();

    ASSERT_EQ(order.size(), 2u);
    EXPECT_EQ(order[0], high.id);
    EXPECT_EQ(order[1], low.id);
}
