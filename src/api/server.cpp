#include "api/server.hpp"
#include "task/task.hpp"
#include "common/uuid.hpp"

#include <spdlog/spdlog.h>
#include <nlohmann/json.hpp>

namespace dts {

using json = nlohmann::json;

ApiServer::ApiServer(std::shared_ptr<TaskStore> store,
                     std::shared_ptr<TaskQueue> queue,
                     std::shared_ptr<Scheduler> scheduler,
                     ServerConfig cfg,
                     TaskConfig task_cfg)
    : store_(std::move(store))
    , queue_(std::move(queue))
    , scheduler_(std::move(scheduler))
    , cfg_(cfg)
    , task_cfg_(task_cfg) {
    setup_routes();
}

void ApiServer::start() {
    thread_ = std::thread([this] {
        spdlog::info("API server listening on {}:{}", cfg_.host, cfg_.port);
        svr_.listen(cfg_.host, cfg_.port);
    });
}

void ApiServer::stop() {
    svr_.stop();
    if (thread_.joinable()) thread_.join();
}

void ApiServer::setup_routes() {
    svr_.Post("/api/v1/tasks",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_create_task(req, res);
        });

    svr_.Get(R"(/api/v1/tasks/([0-9a-f\-]{36}))",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_get_task(req, res);
        });

    svr_.Get("/api/v1/tasks",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_list_tasks(req, res);
        });

    svr_.Delete(R"(/api/v1/tasks/([0-9a-f\-]{36}))",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_cancel_task(req, res);
        });

    svr_.Get("/api/v1/health",
        [this](const httplib::Request& req, httplib::Response& res) {
            handle_health(req, res);
        });
}

void ApiServer::handle_create_task(const httplib::Request& req,
                                    httplib::Response& res) {
    json body;
    try {
        body = json::parse(req.body);
    } catch (const json::exception&) {
        res.status = 400;
        res.set_content(R"({"error":"invalid JSON body"})", "application/json");
        return;
    }

    // Validate required field.
    if (!body.contains("payload") || !body["payload"].is_object()) {
        res.status = 400;
        res.set_content(R"({"error":"'payload' object is required"})",
                        "application/json");
        return;
    }

    int priority = body.value("priority", task_cfg_.default_priority);
    if (priority < 1 || priority > 10) {
        res.status = 400;
        res.set_content(R"({"error":"priority must be 1-10"})",
                        "application/json");
        return;
    }

    int max_retries = body.value("max_retries", task_cfg_.max_retries);
    if (max_retries < 0 || max_retries > 1000) {
        res.status = 400;
        res.set_content(R"({"error":"max_retries must be 0-1000"})",
                        "application/json");
        return;
    }

    Task task;
    task.id              = generate_uuid();
    task.status          = TaskStatus::PENDING;
    task.priority        = priority;
    task.payload         = body["payload"];
    task.max_retries     = max_retries;
    task.idempotency_key = body.value("idempotency_key", "");

    if (!store_->create_task(task)) {
        res.status = 500;
        res.set_content(R"({"error":"failed to create task"})",
                        "application/json");
        return;
    }

    // Enqueue.
    if (queue_->push(task.id, task.priority) >= 0) {
        store_->update_status(task.id, TaskStatus::PENDING, TaskStatus::QUEUED);
    }
    // If push fails, the recovery sweep will pick it up.

    res.status = 201;
    res.set_content(task_to_json(task).dump(), "application/json");
}

void ApiServer::handle_get_task(const httplib::Request& req,
                                 httplib::Response& res) {
    auto id = req.matches[1].str();
    auto task = store_->get_task(id);
    if (!task) {
        res.status = 404;
        res.set_content(R"({"error":"task not found"})", "application/json");
        return;
    }
    res.set_content(task_to_json(*task).dump(), "application/json");
}

void ApiServer::handle_list_tasks(const httplib::Request& req,
                                   httplib::Response& res) {
    TaskFilter filter;
    if (req.has_param("status")) {
        auto s = status_from_string(req.get_param_value("status"));
        if (s) filter.status = *s;
    }
    if (req.has_param("priority")) {
        try { filter.priority = std::stoi(req.get_param_value("priority")); }
        catch (...) {}
    }
    if (req.has_param("limit")) {
        try { filter.limit = std::stoi(req.get_param_value("limit")); }
        catch (...) {}
    }
    if (req.has_param("offset")) {
        try { filter.offset = std::stoi(req.get_param_value("offset")); }
        catch (...) {}
    }

    auto tasks = store_->list_tasks(filter);
    json arr = json::array();
    for (auto& t : tasks) arr.push_back(task_to_json(t));
    res.set_content(arr.dump(), "application/json");
}

void ApiServer::handle_cancel_task(const httplib::Request& req,
                                    httplib::Response& res) {
    auto id = req.matches[1].str();
    auto task = store_->get_task(id);
    if (!task) {
        res.status = 404;
        res.set_content(R"({"error":"task not found"})", "application/json");
        return;
    }
    if (!store_->cancel_task(id)) {
        res.status = 409;
        res.set_content(
            R"({"error":"task cannot be cancelled in its current state"})",
            "application/json");
        return;
    }
    auto updated = store_->get_task(id);
    res.set_content(task_to_json(*updated).dump(), "application/json");
}

void ApiServer::handle_health(const httplib::Request& /*req*/,
                               httplib::Response& res) {
    json j;
    j["status"]      = "ok";
    j["queue_depth"] = queue_->size();
    res.set_content(j.dump(), "application/json");
}

}  // namespace dts
