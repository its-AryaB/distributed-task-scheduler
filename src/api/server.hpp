#pragma once

#include "storage/storage.hpp"
#include "scheduler/scheduler.hpp"
#include "common/config.hpp"

#include <httplib.h>
#include <memory>
#include <thread>

namespace dts {

class ApiServer {
public:
    ApiServer(std::shared_ptr<TaskStore> store,
              std::shared_ptr<TaskQueue> queue,
              std::shared_ptr<Scheduler> scheduler,
              ServerConfig cfg,
              TaskConfig task_cfg);

    /// Start listening in a background thread.
    void start();

    /// Stop the server.
    void stop();

    /// Access the underlying httplib server for testing.
    httplib::Server& server() { return svr_; }

private:
    void setup_routes();

    // Route handlers.
    void handle_create_task(const httplib::Request& req, httplib::Response& res);
    void handle_get_task(const httplib::Request& req, httplib::Response& res);
    void handle_list_tasks(const httplib::Request& req, httplib::Response& res);
    void handle_cancel_task(const httplib::Request& req, httplib::Response& res);
    void handle_health(const httplib::Request& req, httplib::Response& res);

    std::shared_ptr<TaskStore>  store_;
    std::shared_ptr<TaskQueue>  queue_;
    std::shared_ptr<Scheduler>  scheduler_;
    ServerConfig                cfg_;
    TaskConfig                  task_cfg_;
    httplib::Server             svr_;
    std::thread                 thread_;
};

}  // namespace dts
