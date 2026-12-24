#pragma once
#include "anydrip/proxy/pool.hpp"
#include "anydrip/core/metrics.hpp"
#include "anydrip/gateway/gateway.hpp"

namespace anydrip {
class Admin {
    Database &db;
    Options opt;
    J cfg, health;
    Pool pool;
    asio::thread_pool providers{2};
    Tick nextHealth = 0;
    bool testing = false;
    void testProviders();
    void providersCommand(const J &q, Done done);
    void log(std::string area, std::string event, J meta = J::object());
    std::atomic_bool busyManager = false;
    asio::thread_pool managerWorker{1};
    asio::io_context &io;
    Gateway &gateway;

  public:
    void join();
    void post(std::function<void()> job);
    void pulse();
    void serve(Peer c);
    Admin(Database &db, Options opt, asio::io_context &ctx, Gateway &g);

  private:
    J summary();
    void action(J q, Done done);
    void runtime(Peer c, const J &q);
};

} // namespace anydrip
