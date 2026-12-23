#include "worker/worker.hpp"
#include "common/uuid.hpp"

#include <spdlog/spdlog.h>

namespace dts {

WorkerPool::WorkerPool(std::shared_ptr<TaskStore> store,
                       std::shared_ptr<TaskQueue> queue,
                       WorkerConfig cfg)
    : store_(std::move(store))
    , queue_(std::move(queue))
    , cfg_(cfg) {}

void WorkerPool::set_executor(TaskExecutor fn) {
    executor_ = std::move(fn);
}

void WorkerPool::set_completion_callback(CompletionCallback fn) {
    completion_cb_ = std::move(fn);
}

void WorkerPool::start() {
    if (running_.exchange(true)) return;
    for (uint32_t i = 0; i < cfg_.pool_size; ++i) {
        threads_.emplace_back(&WorkerPool::worker_loop, this, static_cast<int>(i));
    }
    spdlog::info("WorkerPool: started {} workers", cfg_.pool_size);
}

void WorkerPool::stop() {
    running_.store(false);
    cv_.notify_all();
    for (auto& t : threads_) {
        if (t.joinable()) t.join();
    }
    threads_.clear();
    spdlog::info("WorkerPool: all workers stopped");
}

bool WorkerPool::submit(WorkItem item) {
    {
        std::lock_guard<std::mutex> lk(mu_);
        work_queue_.push(std::move(item));
    }
    cv_.notify_one();
    return true;
}

size_t WorkerPool::pending_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return work_queue_.size();
}

void WorkerPool::worker_loop(int idx) {
    spdlog::debug("Worker-{}: started", idx);
    while (running_.load()) {
        WorkItem item;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::milliseconds(100),
                         [&]{ return !work_queue_.empty() || !running_.load(); });
            if (!running_.load() && work_queue_.empty()) break;
            if (work_queue_.empty()) continue;
            item = std::move(work_queue_.front());
            work_queue_.pop();
        }
        execute_task(item, idx);
    }
    spdlog::debug("Worker-{}: stopped", idx);
}

void WorkerPool::execute_task(const WorkItem& item, int idx) {
    std::string worker_id = "worker-" + std::to_string(idx);

    // Update the persistent store with the real worker id.
    // The scheduler already set status=RUNNING with a placeholder; we just
    // update worker_id.  If assign_to_worker fails (task was reclaimed),
    // we bail out.
    auto task_opt = store_->get_task(item.task_id);
    if (!task_opt) {
        spdlog::warn("Worker-{}: task {} not found, skipping", idx, item.task_id);
        return;
    }
    auto& task = *task_opt;

    // Check idempotency.
    if (!task.idempotency_key.empty() &&
        store_->has_completed_idempotency_key(task.idempotency_key)) {
        spdlog::info("Worker-{}: task {} already completed (idempotency), skipping",
                      idx, item.task_id);
        store_->complete_task(item.task_id, task.worker_id, item.fence_token,
                              TaskStatus::COMPLETED, nullptr);
        queue_->release_lease(item.task_id, task.worker_id, item.fence_token);
        return;
    }

    // Write execution log entry.
    ExecutionLogEntry log_entry;
    log_entry.id              = generate_uuid();
    log_entry.task_id         = item.task_id;
    log_entry.idempotency_key = task.idempotency_key;
    log_entry.worker_id       = worker_id;
    log_entry.fence_token     = item.fence_token;
    log_entry.attempt_number  = task.retry_count + 1;
    log_entry.started_at      = Clock::now();
    log_entry.status          = TaskStatus::RUNNING;
    store_->create_execution_log(log_entry);

    // Execute.
    bool success = false;
    nlohmann::json result = nullptr;
    if (executor_) {
        try {
            auto [ok, res] = executor_(task);
            success = ok;
            result  = res;
        } catch (const std::exception& e) {
            spdlog::error("Worker-{}: task {} threw: {}", idx, item.task_id, e.what());
            result = {{"error", e.what()}};
        }
    } else {
        // No executor configured — auto-complete (useful for testing).
        success = true;
        result  = {{"status", "auto_completed"}};
    }

    // Verify lease still valid before writing results.
    if (!queue_->renew_lease(item.task_id, task.worker_id,
                              item.fence_token, cfg_.lease_ttl_s)) {
        spdlog::warn("Worker-{}: lease lost for task {}, discarding result",
                      idx, item.task_id);
        store_->complete_execution_log(log_entry.id, TaskStatus::FAILED,
                                        nullptr, "lease_lost");
        return;
    }

    auto terminal = success ? TaskStatus::COMPLETED : TaskStatus::FAILED;
    store_->complete_task(item.task_id, task.worker_id,
                           item.fence_token, terminal, result);
    store_->complete_execution_log(log_entry.id, terminal, result,
                                    success ? "" : "execution_failed");
    queue_->release_lease(item.task_id, task.worker_id, item.fence_token);

    spdlog::info("Worker-{}: task {} {}", idx, item.task_id,
                  success ? "COMPLETED" : "FAILED");

    if (completion_cb_) {
        completion_cb_(item.task_id, item.fence_token, success);
    }
}

}  // namespace dts
