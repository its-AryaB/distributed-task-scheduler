#pragma once

#include "storage/storage.hpp"
#include "common/config.hpp"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <vector>

namespace dts {

/// A unit of work dispatched to a worker.
struct WorkItem {
    std::string task_id;
    int64_t     fence_token;
};

/// Function that actually executes a task payload and returns
/// {success, result_json}.  Pluggable for testing.
using TaskExecutor = std::function<
    std::pair<bool, nlohmann::json>(const Task& task)>;

/// Callback the worker invokes after finishing a task so the scheduler
/// can decide whether to retry on failure.
using CompletionCallback = std::function<
    void(const std::string& task_id, int64_t fence_token, bool success)>;

/// A pool of worker threads that consume dispatched tasks.
class WorkerPool {
public:
    WorkerPool(std::shared_ptr<TaskStore> store,
               std::shared_ptr<TaskQueue> queue,
               WorkerConfig cfg);

    /// Set the function that runs task payloads.
    void set_executor(TaskExecutor fn);

    /// Set the callback invoked after each task completes.
    void set_completion_callback(CompletionCallback fn);

    /// Start the thread pool.
    void start();

    /// Signal all workers to stop and join threads.
    void stop();

    /// Enqueue a work item for processing.
    bool submit(WorkItem item);

    /// How many tasks are waiting in the internal dispatch queue.
    size_t pending_count() const;

private:
    void worker_loop(int worker_index);
    void execute_task(const WorkItem& item, int worker_index);

    std::shared_ptr<TaskStore> store_;
    std::shared_ptr<TaskQueue> queue_;
    WorkerConfig               cfg_;
    TaskExecutor               executor_;
    CompletionCallback         completion_cb_;

    // Dispatch queue — scheduler pushes, workers pop.
    mutable std::mutex              mu_;
    std::condition_variable         cv_;
    std::queue<WorkItem>            work_queue_;
    std::atomic<bool>               running_{false};
    std::vector<std::thread>        threads_;
};

}  // namespace dts
