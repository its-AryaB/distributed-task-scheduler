cmake_minimum_required(VERSION 3.20)
project(distributed-task-scheduler
    VERSION 0.1.0
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ── Options ──────────────────────────────────────────────────────────────────
option(BUILD_TESTS "Build unit and integration tests" ON)
option(BUILD_BENCHMARKS "Build performance benchmarks" OFF)

# ── Dependency fetching ──────────────────────────────────────────────────────
include(FetchContent)

FetchContent_Declare(spdlog
    GIT_REPOSITORY https://github.com/gabime/spdlog.git
    GIT_TAG        v1.15.3)
FetchContent_Declare(yaml-cpp
    GIT_REPOSITORY https://github.com/jbeder/yaml-cpp.git
    GIT_TAG        0.8.0)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)
FetchContent_Declare(nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3)
FetchContent_Declare(httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG        v0.18.7)

FetchContent_MakeAvailable(spdlog yaml-cpp nlohmann_json httplib)

if(BUILD_TESTS)
    FetchContent_Declare(googletest
        GIT_REPOSITORY https://github.com/google/googletest.git
        GIT_TAG        v1.15.2)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(googletest)
    enable_testing()
endif()

if(BUILD_BENCHMARKS)
    FetchContent_Declare(benchmark
        GIT_REPOSITORY https://github.com/google/benchmark.git
        GIT_TAG        v1.9.1)
    set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(benchmark)
endif()

# ── System libraries (hiredis, libpq) ────────────────────────────────────────
# Resolve system libraries through the active toolchain (including vcpkg on Windows).
# Optional prefix hints can be supplied via CMAKE_PREFIX_PATH.
find_path(HIREDIS_INCLUDE_DIR NAMES hiredis/hiredis.h REQUIRED)
find_library(HIREDIS_LIBRARY NAMES hiredis hiredis_static REQUIRED)
find_path(LIBPQ_INCLUDE_DIR NAMES libpq-fe.h PATH_SUFFIXES postgresql REQUIRED)
find_library(LIBPQ_LIBRARY NAMES libpq pq REQUIRED)

# ── Main library ─────────────────────────────────────────────────────────────
add_library(scheduler_core STATIC
    src/common/config.cpp
    src/common/logger.cpp
    src/common/uuid.cpp
    src/storage/memory_store.cpp
    src/storage/redis_queue.cpp
    src/storage/pg_store.cpp
    src/scheduler/scheduler.cpp
    src/worker/worker.cpp
    src/api/server.cpp
)
target_include_directories(scheduler_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${HIREDIS_INCLUDE_DIR}
    ${LIBPQ_INCLUDE_DIR}
)
target_link_libraries(scheduler_core PUBLIC
    spdlog::spdlog
    yaml-cpp::yaml-cpp
    nlohmann_json::nlohmann_json
    httplib::httplib
    ${HIREDIS_LIBRARY}
    ${LIBPQ_LIBRARY}
)

if(WIN32)
    target_link_libraries(scheduler_core PUBLIC ws2_32)
endif()

# ── Main executable ─────────────────────────────────────────────────────────
add_executable(scheduler src/main.cpp)
target_link_libraries(scheduler PRIVATE scheduler_core)

# ── Tests ────────────────────────────────────────────────────────────────────
if(BUILD_TESTS)
    add_subdirectory(tests)
endif()

# ── Benchmarks ───────────────────────────────────────────────────────────────
if(BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()
