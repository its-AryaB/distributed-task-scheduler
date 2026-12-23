#include "api/server.hpp"
#include "storage/memory_store.hpp"
#include "scheduler/scheduler.hpp"

#include <gtest/gtest.h>
#include <httplib.h>
#include <nlohmann/json.hpp>
#include <thread>

using namespace dts;
using json = nlohmann::json;

class ApiTest : public ::testing::Test {
protected:
    std::shared_ptr<MemoryTaskStore> store  = std::make_shared<MemoryTaskStore>();
    std::shared_ptr<MemoryTaskQueue> queue  = std::make_shared<MemoryTaskQueue>();
    std::shared_ptr<Scheduler>       sched;
    std::unique_ptr<ApiServer>       api;
    std::unique_ptr<httplib::Client>  cli;

    void SetUp() override {
        SchedulerConfig sc;
        RetryPolicy rp;
        sched = std::make_shared<Scheduler>(store, queue, sc, rp);

        ServerConfig srv;
        srv.host = "127.0.0.1";
        srv.port = 0;
        TaskConfig tc;

        api = std::make_unique<ApiServer>(store, queue, sched, srv, tc);

        int port = api->server().bind_to_any_port("127.0.0.1");
        listen_thread_ = std::thread([this]{ api->server().listen_after_bind(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

        cli = std::make_unique<httplib::Client>("127.0.0.1", port);
        cli->set_connection_timeout(2);
        cli->set_read_timeout(2);
    }

    void TearDown() override {
        api->server().stop();
        if (listen_thread_.joinable()) listen_thread_.join();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }

private:
    std::thread listen_thread_;
};

TEST_F(ApiTest, CreateTaskReturns201) {
    json body = {{"payload", {{"cmd", "echo"}}}};
    auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 201);

    auto j = json::parse(res->body);
    EXPECT_TRUE(j.contains("id"));
    EXPECT_EQ(j["priority"], 5);  // default
}

TEST_F(ApiTest, CreateTaskWithPriority) {
    json body = {{"payload", {{"cmd", "run"}}}, {"priority", 1}};
    auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    ASSERT_TRUE(res);
    auto j = json::parse(res->body);
    EXPECT_EQ(j["priority"], 1);
}

TEST_F(ApiTest, CreateTaskRejects_InvalidPriority) {
    json body = {{"payload", {{"x", 1}}}, {"priority", 11}};
    auto res = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 400);
}

TEST_F(ApiTest, CreateTaskRejects_MissingPayload) {
    auto res = cli->Post("/api/v1/tasks", R"({"priority":5})", "application/json");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 400);
}

TEST_F(ApiTest, CreateTaskRejects_InvalidJson) {
    auto res = cli->Post("/api/v1/tasks", "not json", "application/json");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 400);
}

TEST_F(ApiTest, GetTaskReturns200) {
    json body = {{"payload", {{"x", 1}}}};
    auto create = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    auto id = json::parse(create->body)["id"].get<std::string>();

    auto res = cli->Get("/api/v1/tasks/" + id);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 200);
    EXPECT_EQ(json::parse(res->body)["id"], id);
}

TEST_F(ApiTest, GetTaskReturns404) {
    auto res = cli->Get("/api/v1/tasks/00000000-0000-0000-0000-000000000000");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 404);
}

TEST_F(ApiTest, ListTasksReturnsArray) {
    json body = {{"payload", {{"x", 1}}}};
    cli->Post("/api/v1/tasks", body.dump(), "application/json");
    cli->Post("/api/v1/tasks", body.dump(), "application/json");

    auto res = cli->Get("/api/v1/tasks");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 200);
    auto arr = json::parse(res->body);
    EXPECT_GE(arr.size(), 2u);
}

TEST_F(ApiTest, ListTasksFiltersByStatus) {
    json body = {{"payload", {{"x", 1}}}};
    cli->Post("/api/v1/tasks", body.dump(), "application/json");

    auto res = cli->Get("/api/v1/tasks?status=COMPLETED");
    ASSERT_TRUE(res);
    auto arr = json::parse(res->body);
    EXPECT_EQ(arr.size(), 0u);
}

TEST_F(ApiTest, CancelTaskWorks) {
    json body = {{"payload", {{"x", 1}}}};
    auto create = cli->Post("/api/v1/tasks", body.dump(), "application/json");
    auto id = json::parse(create->body)["id"].get<std::string>();

    auto res = cli->Delete("/api/v1/tasks/" + id);
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 200);
    EXPECT_EQ(json::parse(res->body)["status"], "CANCELLED");
}

TEST_F(ApiTest, HealthEndpoint) {
    auto res = cli->Get("/api/v1/health");
    ASSERT_TRUE(res);
    EXPECT_EQ(res->status, 200);
    auto j = json::parse(res->body);
    EXPECT_EQ(j["status"], "ok");
    EXPECT_TRUE(j.contains("queue_depth"));
}
