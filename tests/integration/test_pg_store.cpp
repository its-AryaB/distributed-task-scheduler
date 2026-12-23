/// Integration tests for PgTaskStore.
/// Requires a running PostgreSQL with the scheduler DB and schema applied.
/// Tests are skipped if PostgreSQL is unreachable.

#include "storage/pg_store.hpp"
#include "common/uuid.hpp"
#include <gtest/gtest.h>

using namespace dts;

static PostgresConfig test_pg_config() {
    PostgresConfig cfg;
    cfg.host     = "localhost";
    cfg.port     = 5432;
    cfg.dbname   = "scheduler";
    cfg.user     = "scheduler";
    cfg.password = "scheduler_pass";
    return cfg;
}

static bool pg_available() {
    try {
        PgConnection conn(test_pg_config());
        return conn.ok();
    } catch (...) { return false; }
}

class PgStoreTest : public ::testing::Test {
protected:
    std::unique_ptr<PgTaskStore> store;

    void SetUp() override {
        if (!pg_available()) GTEST_SKIP() << "PostgreSQL not available";
        store = std::make_unique<PgTaskStore>(test_pg_config());
        // Clean tables for a fresh test.
        PgConnection conn(test_pg_config());
        conn.exec("DELETE FROM execution_log");
        conn.exec("DELETE FROM tasks");
    }

    Task make_task(int priority = 5) {
        Task t;
        t.id       = generate_uuid();
        t.priority = priority;
        t.payload  = {{"type", "test"}};
        return t;
    }
};

TEST_F(PgStoreTest, CreateAndRetrieve) {
    auto t = make_task();
    ASSERT_TRUE(store->create_task(t));
    auto got = store->get_task(t.id);
    ASSERT_TRUE(got.has_value());
    EXPECT_EQ(got->id, t.id);
    EXPECT_EQ(got->status, TaskStatus::PENDING);
    EXPECT_EQ(got->priority, 5);
}

TEST_F(PgStoreTest, DuplicateIdRejected) {
    auto t = make_task();
    ASSERT_TRUE(store->create_task(t));
    EXPECT_FALSE(store->create_task(t));
}

TEST_F(PgStoreTest, GetMissingReturnsNullopt) {
    EXPECT_FALSE(store->get_task("no-such-id").has_value());
}

TEST_F(PgStoreTest, StatusTransition) {
    auto t = make_task();
    store->create_task(t);
    EXPECT_TRUE(store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED));
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::QUEUED);
}

TEST_F(PgStoreTest, InvalidTransitionRejected) {
    auto t = make_task();
    store->create_task(t);
    EXPECT_FALSE(store->update_status(t.id, TaskStatus::PENDING, TaskStatus::RUNNING));
}

TEST_F(PgStoreTest, AssignAndComplete) {
    auto t = make_task();
    store->create_task(t);
    store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    ASSERT_TRUE(store->assign_to_worker(t.id, "w1", 42));
    auto got = store->get_task(t.id);
    EXPECT_EQ(got->status, TaskStatus::RUNNING);
    EXPECT_EQ(got->worker_id, "w1");
    EXPECT_EQ(got->fence_token, 42);

    ASSERT_TRUE(store->complete_task(t.id, "w1", 42,
                                      TaskStatus::COMPLETED, {{"ok", true}}));
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::COMPLETED);
}

TEST_F(PgStoreTest, FenceTokenGuard) {
    auto t = make_task();
    store->create_task(t);
    store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store->assign_to_worker(t.id, "w1", 42);
    EXPECT_FALSE(store->complete_task(t.id, "w1", 99,
                                       TaskStatus::COMPLETED, nullptr));
    EXPECT_FALSE(store->complete_task(t.id, "wrong", 42,
                                       TaskStatus::COMPLETED, nullptr));
}

TEST_F(PgStoreTest, RequeueAndDeadLetter) {
    auto t = make_task();
    store->create_task(t);
    store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    store->assign_to_worker(t.id, "w1", 1);
    store->complete_task(t.id, "w1", 1, TaskStatus::FAILED, nullptr);

    ASSERT_TRUE(store->requeue_for_retry(t.id, 1));
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::QUEUED);

    // Now test dead letter path.
    store->assign_to_worker(t.id, "w2", 2);
    store->complete_task(t.id, "w2", 2, TaskStatus::FAILED, nullptr);
    ASSERT_TRUE(store->move_to_dead_letter(t.id));
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::DEAD_LETTER);
}

TEST_F(PgStoreTest, CancelTask) {
    auto t = make_task();
    store->create_task(t);
    EXPECT_TRUE(store->cancel_task(t.id));
    EXPECT_EQ(store->get_task(t.id)->status, TaskStatus::CANCELLED);
}

TEST_F(PgStoreTest, ListWithFilters) {
    auto t1 = make_task(1);
    auto t2 = make_task(5);
    store->create_task(t1);
    store->create_task(t2);
    store->update_status(t2.id, TaskStatus::PENDING, TaskStatus::QUEUED);

    auto pending = store->list_tasks({TaskStatus::PENDING});
    EXPECT_EQ(pending.size(), 1u);
    EXPECT_EQ(pending[0].id, t1.id);
}

TEST_F(PgStoreTest, ExecutionLogAndIdempotency) {
    ExecutionLogEntry e;
    e.id              = generate_uuid();
    e.task_id         = generate_uuid();
    e.idempotency_key = "key-abc";
    e.worker_id       = "w1";
    e.fence_token     = 1;
    e.status          = TaskStatus::RUNNING;

    // Need a task row for FK.
    Task t; t.id = e.task_id; t.payload = {{"x",1}};
    store->create_task(t);

    ASSERT_TRUE(store->create_execution_log(e));
    EXPECT_FALSE(store->has_completed_idempotency_key("key-abc"));

    store->complete_execution_log(e.id, TaskStatus::COMPLETED, nullptr, "");
    EXPECT_TRUE(store->has_completed_idempotency_key("key-abc"));
}
