#include "task/task.hpp"

#include <gtest/gtest.h>

using namespace dts;

// ── Status string conversion ────────────────────────────────────────────────

TEST(TaskStatusTest, ToStringCoversAll) {
    EXPECT_STREQ(to_string(TaskStatus::PENDING),     "PENDING");
    EXPECT_STREQ(to_string(TaskStatus::QUEUED),      "QUEUED");
    EXPECT_STREQ(to_string(TaskStatus::RUNNING),     "RUNNING");
    EXPECT_STREQ(to_string(TaskStatus::COMPLETED),   "COMPLETED");
    EXPECT_STREQ(to_string(TaskStatus::FAILED),      "FAILED");
    EXPECT_STREQ(to_string(TaskStatus::DEAD_LETTER), "DEAD_LETTER");
    EXPECT_STREQ(to_string(TaskStatus::CANCELLED),   "CANCELLED");
}

TEST(TaskStatusTest, FromStringRoundTrips) {
    for (auto s : {TaskStatus::PENDING, TaskStatus::QUEUED, TaskStatus::RUNNING,
                   TaskStatus::COMPLETED, TaskStatus::FAILED,
                   TaskStatus::DEAD_LETTER, TaskStatus::CANCELLED}) {
        auto parsed = status_from_string(to_string(s));
        ASSERT_TRUE(parsed.has_value());
        EXPECT_EQ(*parsed, s);
    }
}

TEST(TaskStatusTest, FromStringRejectsGarbage) {
    EXPECT_FALSE(status_from_string("NOPE").has_value());
    EXPECT_FALSE(status_from_string("").has_value());
    EXPECT_FALSE(status_from_string("pending").has_value());  // case-sensitive
}

// ── State machine transitions ───────────────────────────────────────────────

TEST(TaskTransitionTest, PendingTransitions) {
    EXPECT_TRUE (is_valid_transition(TaskStatus::PENDING, TaskStatus::QUEUED));
    EXPECT_TRUE (is_valid_transition(TaskStatus::PENDING, TaskStatus::CANCELLED));
    EXPECT_FALSE(is_valid_transition(TaskStatus::PENDING, TaskStatus::RUNNING));
    EXPECT_FALSE(is_valid_transition(TaskStatus::PENDING, TaskStatus::COMPLETED));
}

TEST(TaskTransitionTest, QueuedTransitions) {
    EXPECT_TRUE (is_valid_transition(TaskStatus::QUEUED, TaskStatus::RUNNING));
    EXPECT_TRUE (is_valid_transition(TaskStatus::QUEUED, TaskStatus::CANCELLED));
    EXPECT_FALSE(is_valid_transition(TaskStatus::QUEUED, TaskStatus::COMPLETED));
    EXPECT_FALSE(is_valid_transition(TaskStatus::QUEUED, TaskStatus::PENDING));
}

TEST(TaskTransitionTest, RunningTransitions) {
    EXPECT_TRUE (is_valid_transition(TaskStatus::RUNNING, TaskStatus::COMPLETED));
    EXPECT_TRUE (is_valid_transition(TaskStatus::RUNNING, TaskStatus::FAILED));
    EXPECT_TRUE (is_valid_transition(TaskStatus::RUNNING, TaskStatus::QUEUED));
    EXPECT_FALSE(is_valid_transition(TaskStatus::RUNNING, TaskStatus::PENDING));
    EXPECT_FALSE(is_valid_transition(TaskStatus::RUNNING, TaskStatus::CANCELLED));
}

TEST(TaskTransitionTest, FailedTransitions) {
    EXPECT_TRUE (is_valid_transition(TaskStatus::FAILED, TaskStatus::QUEUED));
    EXPECT_TRUE (is_valid_transition(TaskStatus::FAILED, TaskStatus::DEAD_LETTER));
    EXPECT_FALSE(is_valid_transition(TaskStatus::FAILED, TaskStatus::RUNNING));
    EXPECT_FALSE(is_valid_transition(TaskStatus::FAILED, TaskStatus::COMPLETED));
}

TEST(TaskTransitionTest, TerminalStatesAreTerminal) {
    for (auto term : {TaskStatus::COMPLETED, TaskStatus::DEAD_LETTER,
                      TaskStatus::CANCELLED}) {
        for (auto any : {TaskStatus::PENDING, TaskStatus::QUEUED,
                         TaskStatus::RUNNING, TaskStatus::FAILED,
                         TaskStatus::COMPLETED, TaskStatus::DEAD_LETTER,
                         TaskStatus::CANCELLED}) {
            EXPECT_FALSE(is_valid_transition(term, any))
                << to_string(term) << " -> " << to_string(any)
                << " should be invalid";
        }
    }
}

// ── Task JSON serialisation ─────────────────────────────────────────────────

TEST(TaskJsonTest, RoundTripFields) {
    Task t;
    t.id              = "test-uuid-123";
    t.status          = TaskStatus::RUNNING;
    t.priority        = 3;
    t.payload         = {{"cmd", "echo hi"}};
    t.idempotency_key = "key-1";

    auto j = task_to_json(t);
    EXPECT_EQ(j["id"], "test-uuid-123");
    EXPECT_EQ(j["status"], "RUNNING");
    EXPECT_EQ(j["priority"], 3);
    EXPECT_EQ(j["payload"]["cmd"], "echo hi");
    EXPECT_EQ(j["idempotency_key"], "key-1");
    EXPECT_TRUE(j["started_at"].is_null());
    EXPECT_TRUE(j["completed_at"].is_null());
}
