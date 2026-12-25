#pragma once
#include "anydrip/integrations/router.hpp"
#include "anydrip/proxy/supply.hpp"

namespace anydrip {
class Settings;

// Background look at 9Router: whether it answers, and, when enabled, whether its
// log reports proxy errors that justify rechecking proxies early.
class RouterWatch {
  public:
    using Post = std::function<void(std::function<void()>)>;
    RouterWatch(std::string url, asio::thread_pool &worker, Supply &supply, Post post);
    void configure(const Settings &settings);
    void pulse();
    J facts() const { return state; } // {reachable,authenticated,version}

  private:
    void readLog();
    std::string url;
    asio::thread_pool &worker;
    Supply &supply;
    Post post;
    J state = {{"reachable", false}, {"authenticated", false}, {"version", nullptr}};
    std::set<std::size_t> seenLines;
    Tick statusMs = 0, logMs = 0, quietMs = 0, nextStatus = 0, nextLog = 0;
    int timeoutMs = 0;
    bool statusBusy = false, logBusy = false, baseline = false;
};
} // namespace anydrip
