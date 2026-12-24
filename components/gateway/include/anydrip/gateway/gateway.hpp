#pragma once
#include "anydrip/core/config.hpp"
#include "anydrip/gateway/limits.hpp"
#include "anydrip/gateway/request.hpp"

namespace anydrip {
class Gateway {
    asio::io_context &io;
    Options opt;
    J cfg;
    asio::steady_timer timer;
    CURLM *multi = curl_multi_init();
    std::map<std::string, Job> jobs;
    std::vector<std::weak_ptr<Client>> pendingWrites;
    std::map<std::string, Window> windows;
    Window incoming, retries;
    Tick total = 0, failed = 0, replayed = 0, seq = 0, consumed = 0, waitTotal = 0, timeTotal = 0,
         upTotal = 0;
    bool paused = false, drain = false, shutdown = false;
    std::function<void(J)> log;

  public:
    Gateway(asio::io_context &ctx, Options options, J settings, std::function<void(J)> logger);
    ~Gateway();
    J stats();
    void submit(Peer c);
    void beginShutdown();
    Gateway(const Gateway &) = delete;
    Gateway &operator=(const Gateway &) = delete;
    void configure(J settings);
    void pause();
    void resume(bool drainQueue = false);
    bool cancel(const std::string &id);

  private:
    J info(Job r);
    void event(Job r, std::string phase, std::string err = "");
    bool eligible(Job r, Tick t);
    void launch(Job r, Tick t);
    void detach(Job r);
    void finish(Job r, std::string err, int status = 0, Tick retryMs = 0);
    void complete(Job r, CURLcode result);
    void tick();
};

} // namespace anydrip
