add_executable(bench_scheduler bench_scheduler.cpp)
target_link_libraries(bench_scheduler PRIVATE
    scheduler_core
    benchmark::benchmark
    benchmark::benchmark_main
)
