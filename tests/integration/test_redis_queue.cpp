/// Integration tests for RedisTaskQueue.
/// Requires a running Redis on localhost:6379.
/// Tests are skipped if Redis is unreachable.

#include "storage/redis_queue.hpp"
#include <gtest/gtest.h>
#include <thread>
#include <chrono>

using namespace dts;

static bool redis_available() {
    try {
        RedisConfig cfg;
        cfg.host = "localhost";
        cfg.port = 6379;
        RedisConnection conn(cfg);
        return conn.ok();
    } catch (...) { return false; }
}

class RedisQueueTest : public ::testing::Test {
protected:
    std::unique_ptr<RedisTaskQueue> queue;

    void SetUp() override {
        if (!redis_available()) GTEST_SKIP() << "Redis not available";
        RedisConfig cfg;
        cfg.host = "localhost";
        cfg.port = 6379;
        queue = std::make_unique<RedisTaskQueue>(cfg);
        queue->flush_all();
    }

    void TearDown() override {
        if (queue) queue->flush_all();
    }
};

TEST_F(RedisQueueTest, PushAndPopSingle) {
    ASSERT_GE(queue->push("t1", 5), 0);
    EXPECT_EQ(queue->size(), 1);
    auto r = queue->pop_and_lease("w1", 60);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->task_id, "t1");
    EXPECT_EQ(queue->size(), 0);
}

TEST_F(RedisQueueTest, PriorityOrdering) {
    queue->push("low", 10);
    queue->push("high", 1);
    queue->push("mid", 5);

    auto r1 = queue->pop_and_lease("w1", 60);
    auto r2 = queue->pop_and_lease("w1", 60);
    auto r3 = queue->pop_and_lease("w1", 60);

    ASSERT_TRUE(r1 && r2 && r3);
    EXPECT_EQ(r1->task_id, "high");
    EXPECT_EQ(r2->task_id, "mid");
    EXPECT_EQ(r3->task_id, "low");
}

TEST_F(RedisQueueTest, FIFOWithinSamePriority) {
    queue->push("first",  5);
    queue->push("second", 5);
    queue->push("third",  5);

    auto r1 = queue->pop_and_lease("w1", 60);
    auto r2 = queue->pop_and_lease("w1", 60);
    auto r3 = queue->pop_and_lease("w1", 60);

    EXPECT_EQ(r1->task_id, "first");
    EXPECT_EQ(r2->task_id, "second");
    EXPECT_EQ(r3->task_id, "third");
}

TEST_F(RedisQueueTest, DuplicatePushRejected) {
    EXPECT_GE(queue->push("t1", 5), 0);
    EXPECT_EQ(queue->push("t1", 5), -1);
}

TEST_F(RedisQueueTest, PopEmptyReturnsNullopt) {
    EXPECT_FALSE(queue->pop_and_lease("w1", 60).has_value());
}

TEST_F(RedisQueueTest, LeaseAcquiredOnPop) {
    queue->push("t1", 5);
    auto r = queue->pop_and_lease("w1", 60);
    ASSERT_TRUE(r);
    EXPECT_TRUE(queue->has_lease("t1"));
}

TEST_F(RedisQueueTest, LeaseRenewOwnershipCheck) {
    queue->push("t1", 5);
    auto r = queue->pop_and_lease("w1", 60);
    EXPECT_TRUE(queue->renew_lease("t1", "w1", r->fence_token, 60));
    EXPECT_FALSE(queue->renew_lease("t1", "wrong", r->fence_token, 60));
    EXPECT_FALSE(queue->renew_lease("t1", "w1", r->fence_token + 99, 60));
}

TEST_F(RedisQueueTest, LeaseReleaseOwnershipCheck) {
    queue->push("t1", 5);
    auto r = queue->pop_and_lease("w1", 60);
    EXPECT_FALSE(queue->release_lease("t1", "wrong", r->fence_token));
    EXPECT_TRUE(queue->release_lease("t1", "w1", r->fence_token));
    EXPECT_FALSE(queue->has_lease("t1"));
}

TEST_F(RedisQueueTest, FenceTokenIncrements) {
    queue->push("t1", 5);
    auto r1 = queue->pop_and_lease("w1", 60);
    queue->release_lease("t1", "w1", r1->fence_token);

    queue->push("t1", 5);
    auto r2 = queue->pop_and_lease("w2", 60);
    EXPECT_GT(r2->fence_token, r1->fence_token);
}

TEST_F(RedisQueueTest, LeaseExpiresAfterTTL) {
    queue->push("t1", 5);
    auto r = queue->pop_and_lease("w1", 1);  // 1-second TTL
    EXPECT_TRUE(queue->has_lease("t1"));
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    EXPECT_FALSE(queue->has_lease("t1"));
}
