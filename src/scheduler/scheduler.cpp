#include "scheduler/scheduler.hpp"
#include <spdlog/spdlog.h>

namespace dts {

Scheduler::Scheduler(std::shared_ptr<TaskStore> store,
                     std::shared_ptr<TaskQueue> queue,
                     SchedulerConfig cfg,
                     RetryPolicy retry_policy)
    : store_(std::move(store))
    , queue_(std::move(queue))
    , cfg_(cfg)
    , retry_(retry_policy) {}

void Scheduler::set_dispatch(DispatchFn fn) {
    dispatch_fn_ = std::move(fn);
}

void Scheduler::start() {
    if (running_.exchange(true)) return;  // already running
    thread_ = std::thread(&Scheduler::run_loop, this);
}

void Scheduler::stop() {
    running_.store(false);
    if (thread_.joinable()) thread_.join();
}

bool Scheduler::dispatch_one() {
    if (!dispatch_fn_) return false;

    auto popped = queue_->pop_and_lease("scheduler", cfg_.recovery_grace_period_s);
    if (!popped) return false;

    auto& [task_id, fence_token] = *popped;

    // Use "scheduler" as the lease holder consistently: the worker will
    // read this same value from the store when renewing or releasing the
    // lease, keeping identity aligned.
    if (!store_->assign_to_worker(task_id, "scheduler", fence_token)) {
        spdlog::warn("Scheduler: failed to assign task {} — may already be taken",
                      task_id);
        return false;
    }

    if (!dispatch_fn_(task_id, fence_token)) {
        spdlog::warn("Scheduler: dispatch callback rejected task {}", task_id);
        store_->requeue_for_retry(task_id, fence_token);
        queue_->push(task_id,
                     store_->get_task(task_id).value_or(Task{}).priority);
        return false;
    }

    spdlog::debug("Scheduler: dispatched task {} fence={}", task_id, fence_token);
    return true;
}

int Scheduler::recover_stuck_pending() {
    auto stuck = store_->find_stuck_pending(cfg_.recovery_grace_period_s, 50);
    int recovered = 0;
    for (auto& t : stuck) {
        if (store_->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED)) {
            if (queue_->push(t.id, t.priority) >= 0) {
                ++recovered;
                spdlog::info("Scheduler: recovered stuck PENDING task {}", t.id);
            }
        }
    }
    return recovered;
}

bool Scheduler::handle_task_failure(const std::string& task_id,
                                     int64_t fence_token) {
    auto task_opt = store_->get_task(task_id);
    if (!task_opt) return false;
    auto& t = *task_opt;

    if (retry_.should_retry(t.retry_count)) {
        if (store_->requeue_for_retry(task_id, fence_token)) {
            queue_->push(task_id, t.priority);
            spdlog::info("Scheduler: retrying task {} (attempt {})",
                          task_id, t.retry_count + 1);
            return true;
        }
    } else {
        // First move to FAILED if still RUNNING, then to DEAD_LETTER.
        store_->complete_task(task_id, t.worker_id, fence_token,
                              TaskStatus::FAILED, nullptr);
        store_->move_to_dead_letter(task_id);
        spdlog::info("Scheduler: task {} moved to DEAD_LETTER", task_id);
    }
    return false;
}

void Scheduler::run_loop() {
    using namespace std::chrono;
    auto last_sweep = steady_clock::now();

    while (running_.load()) {
        dispatch_one();

        // Periodic recovery sweep.
        auto now = steady_clock::now();
        if (duration_cast<seconds>(now - last_sweep).count()
                >= static_cast<int64_t>(cfg_.recovery_sweep_interval_s)) {
            recover_stuck_pending();
            last_sweep = now;
        }

        std::this_thread::sleep_for(milliseconds(cfg_.poll_interval_ms));
    }
}

}  // namespace dts
