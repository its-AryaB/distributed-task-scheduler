#pragma once

#include "storage/storage.hpp"
#include "retry/retry_policy.hpp"
#include "common/config.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <thread>

namespace dts {

/// Callback invoked when the scheduler dispatches a task to a worker.
/// The worker pool registers this callback.
using DispatchFn = std::function<bool(const std::string& task_id,
                                       int64_t fence_token)>;

class Scheduler {
public:
    Scheduler(std::shared_ptr<TaskStore> store,
              std::shared_ptr<TaskQueue> queue,
              SchedulerConfig cfg,
              RetryPolicy retry_policy);

    /// Register the function that the scheduler calls to hand a task off.
    void set_dispatch(DispatchFn fn);

    /// Start the scheduler loop in a background thread.
    void start();

    /// Signal the scheduler to stop and join its thread.
    void stop();

    /// Run one scheduling cycle (pop + dispatch).  Exposed for testing.
    bool dispatch_one();

    /// Run one recovery sweep.  Exposed for testing.
    int recover_stuck_pending();

    /// Re-queue or dead-letter a failed task based on retry policy.
    bool handle_task_failure(const std::string& task_id,
                             int64_t fence_token);

private:
    void run_loop();

    std::shared_ptr<TaskStore> store_;
    std::shared_ptr<TaskQueue> queue_;
    SchedulerConfig            cfg_;
    RetryPolicy                retry_;
    DispatchFn                 dispatch_fn_;

    std::atomic<bool>          running_{false};
    std::thread                thread_;
};

}  // namespace dts
