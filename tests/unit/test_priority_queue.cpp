#include "storage/memory_store.hpp"

#include <gtest/gtest.h>

using namespace dts;

class QueueTest : public ::testing::Test {
protected:
    MemoryTaskQueue queue;
};

TEST_F(QueueTest, PushAndPopSingle) {
    ASSERT_GE(queue.push("t1", 5), 0);
    EXPECT_EQ(queue.size(), 1);

    auto r = queue.pop_and_lease("w1", 60);
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->task_id, "t1");
    EXPECT_EQ(queue.size(), 0);
}

TEST_F(QueueTest, HigherPriorityPoppedFirst) {
    // Priority 1 = highest, 10 = lowest.
    queue.push("low", 10);
    queue.push("high", 1);
    queue.push("mid", 5);

    auto r1 = queue.pop_and_lease("w1", 60);
    auto r2 = queue.pop_and_lease("w1", 60);
    auto r3 = queue.pop_and_lease("w1", 60);

    ASSERT_TRUE(r1 && r2 && r3);
    EXPECT_EQ(r1->task_id, "high");
    EXPECT_EQ(r2->task_id, "mid");
    EXPECT_EQ(r3->task_id, "low");
}

TEST_F(QueueTest, SamePriorityFIFO) {
    queue.push("first",  5);
    queue.push("second", 5);
    queue.push("third",  5);

    auto r1 = queue.pop_and_lease("w1", 60);
    auto r2 = queue.pop_and_lease("w1", 60);
    auto r3 = queue.pop_and_lease("w1", 60);

    EXPECT_EQ(r1->task_id, "first");
    EXPECT_EQ(r2->task_id, "second");
    EXPECT_EQ(r3->task_id, "third");
}

TEST_F(QueueTest, EmptyPopReturnsNullopt) {
    EXPECT_FALSE(queue.pop_and_lease("w1", 60).has_value());
}

TEST_F(QueueTest, DuplicatePushRejected) {
    EXPECT_GE(queue.push("t1", 5), 0);
    EXPECT_EQ(queue.push("t1", 5), -1);
    EXPECT_EQ(queue.size(), 1);
}

TEST_F(QueueTest, PopAcquiresLease) {
    queue.push("t1", 5);
    auto r = queue.pop_and_lease("w1", 60);
    ASSERT_TRUE(r.has_value());
    EXPECT_TRUE(queue.has_lease("t1"));
}

TEST_F(QueueTest, LeaseRenewalChecksOwnership) {
    queue.push("t1", 5);
    auto r = queue.pop_and_lease("w1", 60);

    // Correct owner can renew.
    EXPECT_TRUE(queue.renew_lease("t1", "w1", r->fence_token, 60));
    // Wrong worker can't.
    EXPECT_FALSE(queue.renew_lease("t1", "w-wrong", r->fence_token, 60));
    // Wrong fence token can't.
    EXPECT_FALSE(queue.renew_lease("t1", "w1", r->fence_token + 1, 60));
}

TEST_F(QueueTest, LeaseReleaseChecksOwnership) {
    queue.push("t1", 5);
    auto r = queue.pop_and_lease("w1", 60);

    // Wrong worker can't release.
    EXPECT_FALSE(queue.release_lease("t1", "w-wrong", r->fence_token));
    // Correct owner can release.
    EXPECT_TRUE(queue.release_lease("t1", "w1", r->fence_token));
    EXPECT_FALSE(queue.has_lease("t1"));
}

TEST_F(QueueTest, FenceTokenIncrements) {
    queue.push("t1", 5);
    auto r1 = queue.pop_and_lease("w1", 60);
    queue.release_lease("t1", "w1", r1->fence_token);

    // Re-push and pop — fence token should be higher.
    queue.push("t1", 5);
    auto r2 = queue.pop_and_lease("w2", 60);
    EXPECT_GT(r2->fence_token, r1->fence_token);
}
