#include "storage/memory_store.hpp"
#include <algorithm>

namespace dts {

// ═══════════════════════════════════════════════════════════════════════════
// MemoryTaskStore
// ═══════════════════════════════════════════════════════════════════════════

bool MemoryTaskStore::create_task(const Task& task) {
    std::lock_guard<std::mutex> lk(mu_);
    auto [_, ok] = tasks_.emplace(task.id, task);
    return ok;
}

std::optional<Task> MemoryTaskStore::get_task(const std::string& id) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return std::nullopt;
    return it->second;
}

std::vector<Task> MemoryTaskStore::list_tasks(const TaskFilter& f) {
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<Task> out;
    for (auto& [_, t] : tasks_) {
        if (f.status && t.status != *f.status) continue;
        if (f.priority && t.priority != *f.priority) continue;
        out.push_back(t);
    }
    // Sort by priority ASC, created_at ASC.
    std::sort(out.begin(), out.end(), [](const Task& a, const Task& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.created_at < b.created_at;
    });
    // Apply offset + limit.
    if (f.offset >= static_cast<int>(out.size())) return {};
    auto begin = out.begin() + f.offset;
    auto end   = (f.offset + f.limit < static_cast<int>(out.size()))
                     ? begin + f.limit : out.end();
    return {begin, end};
}

bool MemoryTaskStore::update_status(const std::string& id,
                                     TaskStatus expected, TaskStatus to) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(id);
    if (it == tasks_.end()) return false;
    if (it->second.status != expected) return false;
    if (!is_valid_transition(expected, to)) return false;
    it->second.status     = to;
    it->second.updated_at = Clock::now();
    return true;
}

bool MemoryTaskStore::assign_to_worker(const std::string& task_id,
                                        const std::string& worker_id,
                                        int64_t fence_token) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    if (it->second.status != TaskStatus::QUEUED) return false;
    it->second.status      = TaskStatus::RUNNING;
    it->second.worker_id   = worker_id;
    it->second.fence_token = fence_token;
    it->second.started_at  = Clock::now();
    it->second.updated_at  = Clock::now();
    return true;
}

bool MemoryTaskStore::complete_task(const std::string& task_id,
                                     const std::string& worker_id,
                                     int64_t fence_token,
                                     TaskStatus terminal,
                                     const nlohmann::json& result) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    auto& t = it->second;
    if (t.status != TaskStatus::RUNNING) return false;
    if (t.worker_id != worker_id)       return false;
    if (t.fence_token != fence_token)   return false;
    t.status       = terminal;
    t.result       = result;
    t.completed_at = Clock::now();
    t.updated_at   = Clock::now();
    return true;
}

bool MemoryTaskStore::requeue_for_retry(const std::string& task_id,
                                         int64_t expected_fence_token) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    auto& t = it->second;
    if (t.status != TaskStatus::FAILED && t.status != TaskStatus::RUNNING)
        return false;
    if (t.fence_token != expected_fence_token) return false;
    t.status       = TaskStatus::QUEUED;
    t.worker_id.clear();
    t.retry_count += 1;
    t.updated_at   = Clock::now();
    t.started_at.reset();
    return true;
}

bool MemoryTaskStore::move_to_dead_letter(const std::string& task_id) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    if (it->second.status != TaskStatus::FAILED) return false;
    it->second.status     = TaskStatus::DEAD_LETTER;
    it->second.updated_at = Clock::now();
    return true;
}

bool MemoryTaskStore::cancel_task(const std::string& task_id) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = tasks_.find(task_id);
    if (it == tasks_.end()) return false;
    auto s = it->second.status;
    if (s != TaskStatus::PENDING && s != TaskStatus::QUEUED) return false;
    it->second.status     = TaskStatus::CANCELLED;
    it->second.updated_at = Clock::now();
    return true;
}

std::vector<Task> MemoryTaskStore::find_stuck_pending(int grace_s, int limit) {
    std::lock_guard<std::mutex> lk(mu_);
    auto cutoff = Clock::now() - std::chrono::seconds(grace_s);
    std::vector<Task> out;
    for (auto& [_, t] : tasks_) {
        if (t.status == TaskStatus::PENDING && t.created_at < cutoff) {
            out.push_back(t);
            if (static_cast<int>(out.size()) >= limit) break;
        }
    }
    return out;
}

std::vector<Task> MemoryTaskStore::find_orphaned_running(int stale_s, int limit) {
    std::lock_guard<std::mutex> lk(mu_);
    auto cutoff = Clock::now() - std::chrono::seconds(stale_s);
    std::vector<Task> out;
    for (auto& [_, t] : tasks_) {
        if (t.status == TaskStatus::RUNNING && t.updated_at < cutoff) {
            out.push_back(t);
            if (static_cast<int>(out.size()) >= limit) break;
        }
    }
    return out;
}

bool MemoryTaskStore::create_execution_log(const ExecutionLogEntry& entry) {
    std::lock_guard<std::mutex> lk(mu_);
    auto [_, ok] = exec_log_.emplace(entry.id, entry);
    return ok;
}

bool MemoryTaskStore::complete_execution_log(const std::string& entry_id,
                                              TaskStatus status,
                                              const nlohmann::json& result,
                                              const std::string& error_msg) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = exec_log_.find(entry_id);
    if (it == exec_log_.end()) return false;
    it->second.status        = status;
    it->second.result        = result;
    it->second.error_message = error_msg;
    it->second.completed_at  = Clock::now();
    return true;
}

bool MemoryTaskStore::has_completed_idempotency_key(const std::string& key) {
    std::lock_guard<std::mutex> lk(mu_);
    for (auto& [_, e] : exec_log_) {
        if (e.idempotency_key == key && e.status == TaskStatus::COMPLETED)
            return true;
    }
    return false;
}

size_t MemoryTaskStore::task_count() const {
    std::lock_guard<std::mutex> lk(mu_);
    return tasks_.size();
}

void MemoryTaskStore::clear() {
    std::lock_guard<std::mutex> lk(mu_);
    tasks_.clear();
    exec_log_.clear();
}

// ═══════════════════════════════════════════════════════════════════════════
// MemoryTaskQueue
// ═══════════════════════════════════════════════════════════════════════════

static constexpr double PRIORITY_MULTIPLIER = 1e14;

int64_t MemoryTaskQueue::push(const std::string& task_id, int priority) {
    std::lock_guard<std::mutex> lk(mu_);
    if (queued_ids_.count(task_id)) return -1;  // already queued
    int64_t s = ++seq_;
    double score = static_cast<double>(priority) * PRIORITY_MULTIPLIER + s;
    queue_.insert({task_id, score});
    queued_ids_.insert(task_id);
    return s;
}

std::optional<TaskQueue::PopResult>
MemoryTaskQueue::pop_and_lease(const std::string& worker_id, int /*lease_ttl_s*/) {
    std::lock_guard<std::mutex> lk(mu_);
    if (queue_.empty()) return std::nullopt;
    auto it = queue_.begin();
    std::string tid = it->task_id;
    queue_.erase(it);
    queued_ids_.erase(tid);

    int64_t ft = ++fence_counters_[tid];
    leases_[tid] = {worker_id, ft};
    return PopResult{tid, ft};
}

bool MemoryTaskQueue::renew_lease(const std::string& task_id,
                                   const std::string& worker_id,
                                   int64_t fence_token, int /*ttl*/) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = leases_.find(task_id);
    if (it == leases_.end()) return false;
    if (it->second.worker_id != worker_id)       return false;
    if (it->second.fence_token != fence_token)    return false;
    return true;  // in-memory: nothing to actually extend
}

bool MemoryTaskQueue::release_lease(const std::string& task_id,
                                     const std::string& worker_id,
                                     int64_t fence_token) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = leases_.find(task_id);
    if (it == leases_.end()) return false;
    if (it->second.worker_id != worker_id)    return false;
    if (it->second.fence_token != fence_token) return false;
    leases_.erase(it);
    return true;
}

bool MemoryTaskQueue::has_lease(const std::string& task_id) {
    std::lock_guard<std::mutex> lk(mu_);
    return leases_.count(task_id) > 0;
}

int64_t MemoryTaskQueue::size() {
    std::lock_guard<std::mutex> lk(mu_);
    return static_cast<int64_t>(queue_.size());
}

void MemoryTaskQueue::expire_all_leases() {
    std::lock_guard<std::mutex> lk(mu_);
    leases_.clear();
}

}  // namespace dts
