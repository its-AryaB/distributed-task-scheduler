# Architecture

## Overview

The scheduler is built around two abstract interfaces — `TaskStore` (persistent records) and `TaskQueue` (priority queue + leases) — with the business logic decoupled from the storage backend.

```
                         ┌─────────────────┐
   Client (curl/etc.) ──▶│   REST API       │
                         │  (cpp-httplib)   │
                         └────┬────────┬────┘
                              │        │
                    write task│        │read status
                              ▼        ▼
                         ┌─────────────────┐
                         │   TaskStore      │  ← abstract interface
                         │  (in-memory now, │
                         │   PostgreSQL     │
                         │   planned)       │
                         └────────┬────────┘
                                  │
                        push task ID + priority
                                  ▼
                         ┌─────────────────┐
                         │   TaskQueue      │  ← abstract interface
                         │  (in-memory now, │
                         │   Redis planned) │
                         └────────┬────────┘
                                  │
                        scheduler pops highest
                        priority task
                                  ▼
                         ┌─────────────────┐
                         │   Scheduler      │
                         │ (dispatch loop + │
                         │  recovery sweep) │
                         └────────┬────────┘
                                  │
                    ┌─────────────┼─────────────┐
                    ▼             ▼              ▼
              ┌──────────┐ ┌──────────┐  ┌──────────┐
              │ Worker 0 │ │ Worker 1 │  │ Worker N │
              └──────────┘ └──────────┘  └──────────┘
```

## Component Details

### TaskStore Interface

Defines CRUD operations for tasks plus conditional-update methods that enforce the state machine. Key methods:

- `create_task`, `get_task`, `list_tasks`
- `assign_to_worker` — QUEUED → RUNNING, sets worker_id + fence_token
- `complete_task` — RUNNING → COMPLETED/FAILED, requires matching worker_id + fence_token
- `requeue_for_retry` — FAILED/RUNNING → QUEUED, increments retry_count
- `find_stuck_pending`, `find_orphaned_running` — recovery sweep queries

**Implementations:**
- `MemoryTaskStore` (implemented, used for testing) — std::map with a mutex.
- PostgreSQL backend (not yet implemented) — would use libpqxx with the schema in `sql/init.sql`.

### TaskQueue Interface

Defines push/pop operations with integrated lease management:

- `push(task_id, priority)` — enqueue with composite score
- `pop_and_lease(worker_id, ttl)` — atomic dequeue + lease acquisition
- `renew_lease`, `release_lease` — ownership-checked via worker_id + fence_token

**Implementations:**
- `MemoryTaskQueue` (implemented) — std::set with a composite score (priority × 10¹⁴ + sequence). Mimics Redis sorted-set semantics.
- Redis backend (not yet implemented) — would use Lua scripts for atomic enqueue, dequeue+lease, and ownership-checked renewal.

### Scheduler

Runs a loop that:
1. Pops the highest-priority task from the queue
2. Marks it RUNNING in the store
3. Dispatches to the worker pool via a callback

Periodically runs a recovery sweep to find PENDING tasks that were never queued (Postgres-Redis consistency gap).

### Worker Pool

A fixed-size thread pool. Workers:
1. Receive a work item (task_id + fence_token)
2. Check idempotency key (skip if already completed)
3. Execute the task via a pluggable `TaskExecutor` function
4. Verify lease ownership before writing results
5. Write results to the store (guarded by fence_token)

### REST API

Built on cpp-httplib. Routes are defined in `src/api/server.cpp`. Input validation rejects bad JSON, missing payloads, and out-of-range values with appropriate HTTP status codes.

## Safety Mechanisms

### Fence Tokens

Each time a task is assigned (or reassigned after lease expiry), it gets a new fence token from a per-task counter. The token is stored in both the queue (lease value) and the store. All writes to the store require the correct fence token, preventing a stale worker from overwriting a newer assignment.

### Idempotency Keys

Tasks can carry an optional idempotency key. Before executing, the worker checks the execution log for a completed entry with the same key. If found, the task is marked COMPLETED without re-executing.

### Retry Policy

Configurable via `RetryPolicy`: max retries, base delay, multiplier, and max delay. Failed tasks are re-queued with exponential backoff. After exhausting retries, tasks move to DEAD_LETTER.

## Planned Additions

These are designed but not yet implemented:

1. **Redis `TaskQueue` backend** with Lua scripts for:
   - Atomic enqueue (INCR seq + ZADD + SADD in one script)
   - Atomic dequeue + lease (ZPOPMIN + SET NX in one script)
   - Ownership-checked lease renewal and release

2. **PostgreSQL `TaskStore` backend** using libpqxx with:
   - `FOR UPDATE SKIP LOCKED` for multi-scheduler recovery sweeps
   - Conditional updates with fence_token guards

3. **`main.cpp` wiring** to start the API server, scheduler, and worker pool from the command line using the configured backends.

4. **Redis Lua scripts** as string constants in `src/scheduler/redis_scripts.hpp`, loaded via `SCRIPT LOAD` and called with `EVALSHA`.
