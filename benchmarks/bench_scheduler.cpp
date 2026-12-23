#include "storage/memory_store.hpp"
#include "scheduler/scheduler.hpp"
#include "common/uuid.hpp"

#include <benchmark/benchmark.h>

using namespace dts;

static void BM_QueuePush(benchmark::State& state) {
    MemoryTaskQueue queue;
    int i = 0;
    for (auto _ : state) {
        queue.push("task-" + std::to_string(i++), 5);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_QueuePush);

static void BM_QueuePushPop(benchmark::State& state) {
    MemoryTaskQueue queue;
    int i = 0;
    for (auto _ : state) {
        std::string id = "task-" + std::to_string(i++);
        queue.push(id, (i % 10) + 1);
        queue.pop_and_lease("w", 60);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_QueuePushPop);

static void BM_TaskCreateAndAssign(benchmark::State& state) {
    auto store = std::make_shared<MemoryTaskStore>();
    for (auto _ : state) {
        Task t;
        t.id       = generate_uuid();
        t.priority = 5;
        t.payload  = {{"type", "bench"}};
        store->create_task(t);
        store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
        store->assign_to_worker(t.id, "w-1", 1);
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_TaskCreateAndAssign);

static void BM_FullDispatchCycle(benchmark::State& state) {
    auto store = std::make_shared<MemoryTaskStore>();
    auto queue = std::make_shared<MemoryTaskQueue>();
    SchedulerConfig cfg;
    RetryPolicy rp;
    Scheduler sched(store, queue, cfg, rp);
    sched.set_dispatch([](const std::string&, int64_t) { return true; });

    for (auto _ : state) {
        Task t;
        t.id       = generate_uuid();
        t.priority = (state.iterations() % 10) + 1;
        t.payload  = {{"type", "bench"}};
        store->create_task(t);
        store->update_status(t.id, TaskStatus::PENDING, TaskStatus::QUEUED);
        queue->push(t.id, t.priority);
        sched.dispatch_one();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_FullDispatchCycle);

static void BM_UuidGeneration(benchmark::State& state) {
    for (auto _ : state) {
        benchmark::DoNotOptimize(generate_uuid());
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_UuidGeneration);
