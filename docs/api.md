# REST API Reference

Base URL: `http://localhost:8080/api/v1`

> **Note:** The API is fully implemented and exercised by the test suite. It currently runs against in-memory storage, so all data is lost when the process exits. The PostgreSQL and Redis backends are not yet wired up.

## Endpoints

### POST /tasks

Submit a new task.

**Request body:**
```json
{
  "payload": { "cmd": "echo hello" },
  "priority": 3,
  "max_retries": 5,
  "idempotency_key": "optional-unique-key"
}
```

| Field | Type | Required | Default | Description |
|---|---|---|---|---|
| payload | object | yes | — | Task data passed to the executor |
| priority | int | no | 5 | 1 (highest) to 10 (lowest) |
| max_retries | int | no | 3 | 0–1000. Retries on failure before DEAD_LETTER |
| idempotency_key | string | no | "" | Prevents duplicate execution across tasks |

**Response:** `201 Created`
```json
{
  "id": "550e8400-e29b-41d4-a716-446655440000",
  "status": "QUEUED",
  "priority": 3,
  "payload": { "cmd": "echo hello" },
  "result": null,
  "worker_id": "",
  "fence_token": 0,
  "retry_count": 0,
  "max_retries": 5,
  "idempotency_key": "optional-unique-key",
  "created_at": "2025-01-15T10:30:00Z",
  "updated_at": "2025-01-15T10:30:00Z",
  "started_at": null,
  "completed_at": null
}
```

**Error responses:**
- `400` — Invalid JSON, missing `payload`, priority out of range, max_retries out of range.

### GET /tasks/{id}

Retrieve a task by UUID.

**Response:** `200 OK` with the full task JSON object (same shape as the POST response).

**Error responses:**
- `404` — Task not found.

### GET /tasks

List tasks with optional filters.

| Param | Type | Description |
|---|---|---|
| status | string | Filter by status: PENDING, QUEUED, RUNNING, COMPLETED, FAILED, DEAD_LETTER, CANCELLED |
| priority | int | Filter by exact priority (1–10) |
| limit | int | Max results (default 50) |
| offset | int | Pagination offset (default 0) |

**Response:** `200 OK` with a JSON array of task objects. Results are sorted by priority ascending, then creation time ascending.

### DELETE /tasks/{id}

Cancel a task. Only succeeds if the task's current status is PENDING or QUEUED.

**Response:** `200 OK` with the updated task (status = CANCELLED).

**Error responses:**
- `404` — Task not found.
- `409` — Task cannot be cancelled in its current state (already RUNNING, COMPLETED, etc.).

### GET /health

Health check endpoint.

**Response:** `200 OK`
```json
{
  "status": "ok",
  "queue_depth": 42
}
```

## Task Status Values

| Status | Description |
|---|---|
| PENDING | Persisted but not yet pushed to the queue |
| QUEUED | In the priority queue, waiting to be dispatched |
| RUNNING | Assigned to a worker, execution in progress |
| COMPLETED | Finished successfully |
| FAILED | This attempt failed (transient — scheduler decides retry or dead-letter) |
| DEAD_LETTER | All retries exhausted, permanently failed |
| CANCELLED | Cancelled by the user before execution |
