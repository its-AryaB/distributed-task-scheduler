-- ─────────────────────────────────────────────────────────────────────────────
-- Distributed Task Scheduler – PostgreSQL Schema
-- ─────────────────────────────────────────────────────────────────────────────

-- Task status values:
--   PENDING      – persisted but not yet pushed to Redis queue
--   QUEUED       – sitting in the Redis priority queue
--   RUNNING      – claimed by a worker, lease active
--   COMPLETED    – finished successfully
--   FAILED       – this attempt failed (transient – scheduler decides next step)
--   DEAD_LETTER  – all retries exhausted, permanently failed
--   CANCELLED    – cancelled by user before completion

CREATE TABLE IF NOT EXISTS tasks (
    id              UUID PRIMARY KEY,
    status          VARCHAR(20)  NOT NULL DEFAULT 'PENDING',
    priority        INTEGER      NOT NULL DEFAULT 5
                        CHECK (priority BETWEEN 1 AND 10),
    payload         JSONB        NOT NULL,
    result          JSONB,
    worker_id       VARCHAR(64),
    fence_token     BIGINT       NOT NULL DEFAULT 0,
    retry_count     INTEGER      NOT NULL DEFAULT 0,
    max_retries     INTEGER      NOT NULL DEFAULT 3,
    idempotency_key VARCHAR(256),
    created_at      TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    updated_at      TIMESTAMPTZ  NOT NULL DEFAULT NOW(),
    started_at      TIMESTAMPTZ,
    completed_at    TIMESTAMPTZ,

    CONSTRAINT chk_status CHECK (
        status IN (
            'PENDING', 'QUEUED', 'RUNNING',
            'COMPLETED', 'FAILED', 'DEAD_LETTER',
            'CANCELLED'
        )
    )
);

-- Fast lookup by status (recovery sweeps, listing endpoints).
CREATE INDEX IF NOT EXISTS idx_tasks_status
    ON tasks(status);

-- Priority + created_at for ordered listing.
CREATE INDEX IF NOT EXISTS idx_tasks_priority
    ON tasks(priority, created_at);

-- Recovery sweep: stuck PENDING tasks.
CREATE INDEX IF NOT EXISTS idx_tasks_pending_recovery
    ON tasks(created_at)
    WHERE status = 'PENDING';

-- Recovery sweep: orphaned RUNNING tasks.
CREATE INDEX IF NOT EXISTS idx_tasks_running_recovery
    ON tasks(updated_at)
    WHERE status = 'RUNNING';


-- ─────────────────────────────────────────────────────────────────────────────
-- Execution log – one row per attempt, used for idempotency + audit.
-- ─────────────────────────────────────────────────────────────────────────────

CREATE TABLE IF NOT EXISTS execution_log (
    id              UUID PRIMARY KEY,
    task_id         UUID         NOT NULL REFERENCES tasks(id),
    idempotency_key VARCHAR(256),
    worker_id       VARCHAR(64)  NOT NULL,
    fence_token     BIGINT       NOT NULL,
    attempt_number  INTEGER      NOT NULL DEFAULT 1,
    started_at      TIMESTAMPTZ  NOT NULL,
    completed_at    TIMESTAMPTZ,
    status          VARCHAR(20)  NOT NULL,
    result          JSONB,
    error_message   TEXT
);

-- Look up all attempts for a given task.
CREATE INDEX IF NOT EXISTS idx_execlog_task
    ON execution_log(task_id);

-- Idempotency guard: at most one COMPLETED row per idempotency_key.
CREATE UNIQUE INDEX IF NOT EXISTS idx_execlog_idempotency
    ON execution_log(idempotency_key)
    WHERE idempotency_key IS NOT NULL AND status = 'COMPLETED';
