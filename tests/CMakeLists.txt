# ── Unit tests (always built, no external services needed) ───────────────────
add_executable(unit_tests
    unit/test_config.cpp
    unit/test_uuid.cpp
    unit/test_logger.cpp
    unit/test_task.cpp
    unit/test_memory_store.cpp
    unit/test_priority_queue.cpp
    unit/test_scheduler.cpp
    unit/test_worker.cpp
    unit/test_retry_policy.cpp
    unit/test_api.cpp
    unit/test_full_lifecycle.cpp
    unit/test_smoke.cpp
)
target_link_libraries(unit_tests PRIVATE
    scheduler_core
    GTest::gtest_main
)
file(COPY ${CMAKE_SOURCE_DIR}/config/scheduler.yaml
     DESTINATION ${CMAKE_CURRENT_BINARY_DIR}/fixtures)
include(GoogleTest)
gtest_discover_tests(unit_tests
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)

# ── Integration tests (require Docker services: Redis + PostgreSQL) ──────────
add_executable(integration_tests
    integration/test_redis_queue.cpp
    integration/test_pg_store.cpp
)
target_link_libraries(integration_tests PRIVATE
    scheduler_core
    GTest::gtest_main
)
gtest_discover_tests(integration_tests
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
)
