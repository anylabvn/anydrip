#pragma once
#include "anydrip/network/http.hpp"
#include "anydrip/gateway/guard.hpp"
#include "anydrip/network/errors.hpp"

namespace anydrip {
struct Request {
    Peer c;
    std::string id = uid(), path, model, harness, provider, group, mode;
    std::vector<std::string> scopes;
    Tick birth = now(), start = 0, last = 0, due = birth, deadline = 0, queueUntil = 0, ttfb = 0;
    int tries = 0, priority = 0;
    bool running = false, cancelled = false, canRetry = false, inference = false;
    CURL *easy = nullptr;
    curl_slist *fields = nullptr;
    std::string held, error;
    int code = 0;
    Headers response;
    bool sse = false, plain = false, paused = false, raw = false, ready = false;
    std::size_t cap = 0, initial = 0;
    Events events;
    void clear();
    ~Request();
    void commit();
    static std::size_t onHeader(char *ptr, std::size_t, std::size_t n, void *user);
    static std::size_t onData(char *ptr, std::size_t, std::size_t n, void *user);
};
using Job = std::shared_ptr<Request>;

} // namespace anydrip
