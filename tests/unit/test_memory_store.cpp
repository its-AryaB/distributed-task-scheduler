#include "storage/memory_store.hpp"
#include "common/uuid.hpp"

#include <gtest/gtest.h>

using namespace dts;

class MemoryStoreTest : public ::testing::Test {
protected:
    MemoryTaskStore store;

    Task make_task(int priority = 5) {
        Task t;
        t.id       = generate_uuid();
        t.priority = priority;
        t.payload  = {{"type", "test"}};
        return t;
    }
};

// ── CRUD ────────────────────────────────────────────────────────────────────

TEST_F(MemoryStoreTest, CreateAndGet) {
    auto t = make_task();
    ASSERT_TRUE(store.create_task(t));
    auto got = store.get_task(t.id);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->id, t.id);
    EXPECT_EQ(got->status, TaskStatus::PENDING);
}

TEST_F(MemoryStoreTest, DuplicateIdRejected) {
    auto t = make_task();
    ASSERT_TRUE(store.create_task(t));
    EXPECT_FALSE(store.create_task(t));
}

TEST_F(MemoryStoreTest, GetMissingReturnsNullopt) {
    EXPECT_FALSE(store.get_task("no-such-id").has_value());
}

TEST_F(MemoryStoreTest, ListFiltersStatus) {
    auto t1 = make_task(); store.create_task(t1);
    auto t2 = make_task(); store.create_task(t2);
    store.update_status(t2.id, TaskStatus::PENDING, TaskStatus::QUEUED);

    auto pending = store.list_tasks({TaskStatus::PENDING});
    EXPECT_EQ(pending.size(), 1u);
    EXPECT_EQ(pending[0].id, t1.id);
}

// ── Status transitions ──────────────────────────────────────────────────────

TEST_F(MemoryStoreTest, ValidTransitionSucceeds) {
    auto t = make_task(); store.create_task(t);
    EXPECT_TRUE(store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED));
    auto got = store.get_task(t.id);
    EXPECT_EQ(got->status, TaskStatus::QUEUED);
}

TEST_F(MemoryStoreTest, InvalidTransitionFails) {
    auto t = make_task(); store.create_task(t);
    // PENDING → RUNNING is not valid.
    EXPECT_FALSE(store.update_status(t.id, TaskStatus::PENDING, TaskStatus::RUNNING));
}

TEST_F(MemoryStoreTest, WrongExpectedStatusFails) {
    auto t = make_task(); store.create_task(t);
    // Status is PENDING, not QUEUED.
    EXPECT_FALSE(store.update_status(t.id, TaskStatus::QUEUED, TaskStatus::RUNNING));
}

// ── Assign / Complete / Fence token ─────────────────────────────────────────

TEST_F(MemoryStoreTest, AssignToWorkerSetsRunning) {
    auto t = make_task(); store.create_task(t);
    store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    ASSERT_TRUE(store.assign_to_worker(t.id, "w-1", 42));
    auto got = store.get_task(t.id);
    EXPECT_EQ(got->status, TaskStatus::RUNNING);
    EXPECT_EQ(got->worker_id, "w-1");
    EXPECT_EQ(got->fence_token, 42);
}

TEST_F(MemoryStoreTest, CompleteRequiresCorrectFenceToken) {
    auto t = make_task(); store.create_task(t);
    store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store.assign_to_worker(t.id, "w-1", 42);

    // Wrong fence token.
    EXPECT_FALSE(store.complete_task(t.id, "w-1", 99,
                                      TaskStatus::COMPLETED, {{"ok", true}}));
    // Correct fence token.
    EXPECT_TRUE(store.complete_task(t.id, "w-1", 42,
                                     TaskStatus::COMPLETED, {{"ok", true}}));
    EXPECT_EQ(store.get_task(t.id)->status, TaskStatus::COMPLETED);
}

TEST_F(MemoryStoreTest, CompleteRequiresCorrectWorkerId) {
    auto t = make_task(); store.create_task(t);
    store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store.assign_to_worker(t.id, "w-1", 42);

    // Wrong worker.
    EXPECT_FALSE(store.complete_task(t.id, "w-wrong", 42,
                                      TaskStatus::COMPLETED, nullptr));
}

// ── Retry / Dead letter ─────────────────────────────────────────────────────

TEST_F(MemoryStoreTest, RequeueIncreasesRetryCount) {
    auto t = make_task(); store.create_task(t);
    store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store.assign_to_worker(t.id, "w-1", 1);
    store.complete_task(t.id, "w-1", 1, TaskStatus::FAILED, nullptr);

    ASSERT_TRUE(store.requeue_for_retry(t.id, 1));
    auto got = store.get_task(t.id);
    EXPECT_EQ(got->status, TaskStatus::QUEUED);
    EXPECT_EQ(got->retry_count, 1);
}

TEST_F(MemoryStoreTest, MoveToDeadLetterFromFailed) {
    auto t = make_task(); store.create_task(t);
    store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store.assign_to_worker(t.id, "w-1", 1);
    store.complete_task(t.id, "w-1", 1, TaskStatus::FAILED, nullptr);

    ASSERT_TRUE(store.move_to_dead_letter(t.id));
    EXPECT_EQ(store.get_task(t.id)->status, TaskStatus::DEAD_LETTER);
}

// ── Cancel ──────────────────────────────────────────────────────────────────

TEST_F(MemoryStoreTest, CancelPendingSucceeds) {
    auto t = make_task(); store.create_task(t);
    EXPECT_TRUE(store.cancel_task(t.id));
    EXPECT_EQ(store.get_task(t.id)->status, TaskStatus::CANCELLED);
}

TEST_F(MemoryStoreTest, CancelRunningFails) {
    auto t = make_task(); store.create_task(t);
    store.update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store.assign_to_worker(t.id, "w-1", 1);
    EXPECT_FALSE(store.cancel_task(t.id));
}

// ── Idempotency ─────────────────────────────────────────────────────────────

TEST_F(MemoryStoreTest, IdempotencyKeyTracked) {
    ExecutionLogEntry e;
    e.id              = generate_uuid();
    e.task_id         = "t-1";
    e.idempotency_key = "key-abc";
    e.worker_id       = "w-1";
    e.fence_token     = 1;
    e.status          = TaskStatus::RUNNING;
    store.create_execution_log(e);

    EXPECT_FALSE(store.has_completed_idempotency_key("key-abc"));

    store.complete_execution_log(e.id, TaskStatus::COMPLETED, nullptr, "");
    EXPECT_TRUE(store.has_completed_idempotency_key("key-abc"));
}
