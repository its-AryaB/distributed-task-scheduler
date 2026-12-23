#include "retry/retry_policy.hpp"

#include <gtest/gtest.h>

using namespace dts;

TEST(RetryPolicyTest, ShouldRetryWithinLimit) {
    RetryPolicy p;
    p.max_retries = 3;

    EXPECT_TRUE(p.should_retry(0));
    EXPECT_TRUE(p.should_retry(1));
    EXPECT_TRUE(p.should_retry(2));
    EXPECT_FALSE(p.should_retry(3));
    EXPECT_FALSE(p.should_retry(4));
}

TEST(RetryPolicyTest, ZeroRetriesMeansNoRetry) {
    RetryPolicy p;
    p.max_retries = 0;
    EXPECT_FALSE(p.should_retry(0));
}

TEST(RetryPolicyTest, ExponentialBackoff) {
    RetryPolicy p;
    p.base_delay_ms = 1000;
    p.multiplier    = 2.0;
    p.max_delay_ms  = 30000;

    // attempt 0: 1000 * 2^0 = 1000
    EXPECT_EQ(p.delay_for(0).count(), 1000);
    // attempt 1: 1000 * 2^1 = 2000
    EXPECT_EQ(p.delay_for(1).count(), 2000);
    // attempt 2: 1000 * 2^2 = 4000
    EXPECT_EQ(p.delay_for(2).count(), 4000);
}

TEST(RetryPolicyTest, BackoffCappedAtMax) {
    RetryPolicy p;
    p.base_delay_ms = 1000;
    p.multiplier    = 2.0;
    p.max_delay_ms  = 5000;

    // attempt 3: 1000 * 2^3 = 8000, capped to 5000
    EXPECT_EQ(p.delay_for(3).count(), 5000);
    EXPECT_EQ(p.delay_for(10).count(), 5000);
}
