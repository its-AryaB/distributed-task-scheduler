# High-Performance Distributed Task Scheduler

A C++17 task scheduler with priority-based scheduling, concurrent workers, retry handling, and idempotent execution. Supports in-memory, Redis, and PostgreSQL storage backends.

## Current Status

The scheduler is implemented with two storage modes:

**In-memory mode** (`--backend=memory`, the default): supports task scheduling, retries, worker execution, and persistence within the process lifetime.

**Redis + PostgreSQL mode** (`--backend=redis+pg`): implemented and tested. `RedisTaskQueue` uses hiredis with Lua scripts for atomic operations. `PgTaskStore` uses libpq with parameterized queries and fence-token guards.

**Test results:** All 117 tests passed on Windows, including 96 unit and smoke tests and 21 Redis/PostgreSQL integration tests using Docker services.

## Architecture

```text
Client → REST API → TaskStore → TaskQueue → Scheduler → Worker Pool
```

Storage is behind two abstract interfaces:

| Interface | In-Memory | Redis + PostgreSQL |
|---|---|---|
| `TaskStore` | `MemoryTaskStore` (std::map + mutex) | `PgTaskStore` (libpq, parameterized SQL, fence tokens) |
| `TaskQueue` | `MemoryTaskQueue` (std::set, composite scoring) | `RedisTaskQueue` (sorted sets, Lua scripts, TTL leases) |

Other components:

- **REST API** (cpp-httplib): task submission, retrieval, cancellation, and health checks.
- **Scheduler**: Pops from queue, dispatches to workers, and runs recovery sweeps.
- **Worker Pool**: Configurable thread pool with lease verification and idempotency checks.
- **Retry Policy**: Exponential backoff. Exhausted tasks go to `DEAD_LETTER`.

### Task State Machine

```text
PENDING → QUEUED → RUNNING → COMPLETED
                     ├→ FAILED → QUEUED (retry) | DEAD_LETTER
                     └→ QUEUED (lease expired)
PENDING | QUEUED → CANCELLED
```

## Building

### Prerequisites

- CMake 3.20+ and a C++17 compiler (Visual Studio Build Tools with Desktop development with C++ on Windows; Clang 14+ / GCC 10+ elsewhere).
- hiredis and libpq (installed through the vcpkg manifest on Windows).
- Docker Desktop + Docker Compose (for Redis and PostgreSQL services).

C++ dependencies (spdlog, yaml-cpp, nlohmann/json, cpp-httplib, Google Test, and Google Benchmark) are fetched automatically by CMake.

### Windows (VS Code + Visual Studio Build Tools)

1. Install Visual Studio Build Tools with **Desktop development with C++**, MSVC, CMake tools, and a Windows 10/11 SDK.
2. Install CMake and clone the official vcpkg repository.
3. Bootstrap vcpkg and configure the project using its CMake toolchain file.
4. Open the project folder in VS Code.

Example configuration:

```cmd
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE="C:/path/to/vcpkg/scripts/buildsystems/vcpkg.cmake" -DCMAKE_BUILD_TYPE=Release
```

Build:

```cmd
cmake --build build --config Release -j 2
```

Run tests:

```cmd
ctest --test-dir build -C Release --output-on-failure
```

The vcpkg manifest installs hiredis and libpq for the `x64-windows` triplet. Docker Desktop is required for running Redis/PostgreSQL integration tests against live services.

### Build and Test (Linux/macOS)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTS=ON
cmake --build build --parallel
ctest --test-dir build --output-on-failure
```

### Benchmarks

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_BENCHMARKS=ON
cmake --build build --target bench_scheduler
./build/benchmarks/bench_scheduler
```

## Running

### In-memory mode

```bash
./build/scheduler --backend=memory
```

### Redis + PostgreSQL mode

Start infrastructure:

```bash
docker compose up -d
```

Run the scheduler:

```bash
./build/scheduler --backend=redis+pg
```

On Windows, the executable is generated under `build/Release/scheduler.exe`.

CLI flags:

- `--mode=all|api|scheduler|worker` — which components to start (default: all).
- `--backend=memory|redis+pg` — storage backend (default: memory).
- `--config=<path>` — config file (default: `config/scheduler.yaml`).

## API

Base URL: `http://localhost:8080`

```bash
# Submit a task
curl -X POST http://localhost:8080/api/v1/tasks \
  -H 'Content-Type: application/json' \
  -d '{"payload": {"cmd": "echo hello"}, "priority": 1}'

# Check task status
curl http://localhost:8080/api/v1/tasks/{id}

# List tasks
curl 'http://localhost:8080/api/v1/tasks?status=COMPLETED&limit=10'

# Cancel a task
curl -X DELETE http://localhost:8080/api/v1/tasks/{id}

# Health check
curl http://localhost:8080/api/v1/health
```

See [docs/api.md](docs/api.md) for the full reference.

## Configuration

`config/scheduler.yaml` — settings have compiled-in defaults and are range-validated on startup.

## Tests

**96 unit and smoke tests** cover:

| Suite | Count | Covers |
|---|---:|---|
| ConfigTest | 17 | YAML loading, defaults, range validation |
| UuidTest | 7 | Format, version/variant bits, thread safety |
| LoggerTest | 5 | File creation, re-init, console-only |
| TaskStatusTest / TransitionTest / JsonTest | 9 | State machine, serialization |
| MemoryStoreTest | 15 | CRUD, transitions, fence tokens, idempotency |
| QueueTest | 9 | Priority ordering, FIFO, leases |
| SchedulerTest | 6 | Dispatch, recovery, retry/dead-letter |
| WorkerTest | 4 | Execution, failure, idempotency, concurrency |
| RetryPolicyTest | 4 | Backoff calculation |
| ApiTest | 11 | HTTP endpoints, validation, error codes |
| LifecycleTest | 4 | End-to-end: submit, complete, bulk, retry, cancel |
| SmokeTest | 5 | Full-stack HTTP smoke tests |

**21 integration tests** cover Redis and PostgreSQL:

| Suite | Count | Covers |
|---|---:|---|
| RedisQueueTest | 10 | Priority ordering, FIFO, lease expiry, fence tokens, Lua atomicity |
| PgStoreTest | 11 | CRUD, transitions, fence-token guard, retry, dead-letter, idempotency |

**Verified result: 117/117 tests passed** with Redis and PostgreSQL services running through Docker Compose.

## Project Structure

```text
src/
  api/             REST API server
  scheduler/       Dispatch loop, recovery sweeps
  worker/          Thread pool, execution, lease checks
  task/            Data model, state machine, JSON serialization
  storage/         Interfaces and storage implementations
    storage.hpp    TaskStore + TaskQueue abstract interfaces
    memory_store.* In-memory (std::map/std::set)
    redis_queue.*  Redis (hiredis, Lua scripts)
    pg_store.*     PostgreSQL (libpq, parameterized queries)
  retry/           Exponential backoff policy
  common/          Config, logging, UUID
tests/
  unit/            Unit and smoke tests
  integration/     Redis and PostgreSQL integration tests
benchmarks/        Google Benchmark suite
sql/               PostgreSQL schema
config/            Scheduler configuration
docs/              API and project documentation
scripts/           Build and utility scripts
cmake/             CMake support files
```

## License

MIT — see [LICENSE](LICENSE).