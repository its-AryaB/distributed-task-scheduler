#pragma once

#include <chrono>
#include <cstdint>
#include <algorithm>

namespace dts {

/// Computes exponential-backoff delay for retries.
struct RetryPolicy {
    int      max_retries       = 3;
    int      base_delay_ms     = 1000;    // 1 second
    int      max_delay_ms      = 30'000;  // 30 seconds
    double   multiplier        = 2.0;

    /// True if `retry_count` has not exceeded the limit.
    bool should_retry(int retry_count) const {
        return retry_count < max_retries;
    }

    /// Delay before the next retry (exponential backoff with cap).
    std::chrono::milliseconds delay_for(int retry_count) const {
        double delay = base_delay_ms;
        for (int i = 0; i < retry_count; ++i) {
            delay *= multiplier;
        }
        auto capped = static_cast<int64_t>(
            std::min(delay, static_cast<double>(max_delay_ms)));
        return std::chrono::milliseconds(capped);
    }
};

}  // namespace dts
