#pragma once
#include "anydrip/gateway/guard.hpp"
#include "anydrip/network/curl_loop.hpp"
#include "anydrip/network/http.hpp"
#include <optional>

namespace anydrip {
enum class StreamMode { Passthrough, Adaptive, Initial, Full };

// How one upstream response is inspected, buffered and released to the client.
struct RelayPolicy {
    StreamMode mode = StreamMode::Passthrough;
    bool inference = false, dropCookies = false;
    std::size_t cap = 0, initial = 0, backlog = 0, eventLimit = 0;
};

// One upstream HTTP attempt for one client: the curl transfer, the response head and the bytes
// held back until it is safe to release them. Owned by a relay job; never retries by itself.
struct Exchange {
    Peer client;
    std::string id;
    RelayPolicy policy;
    CURL *easy = nullptr;
    curl_slist *fields = nullptr;
    Headers response;
    std::string held, error;
    std::optional<Events> events;
    int code = 0;
    Tick sentAt = 0, ttfb = 0;
    bool ready = false, raw = false, sse = false, plain = false, paused = false, established = false;

    Exchange() = default;
    Exchange(const Exchange &) = delete;
    Exchange &operator=(const Exchange &) = delete;
    ~Exchange() { release(); }

    // Fresh handle carrying the client's method and body. Add headers, then start().
    CURL *prepare(const std::string &url, long timeoutMs, long connectMs);
    void addHeader(const std::string &name, const std::string &value);
    void removeHeader(const std::string &name); // suppresses a header curl would add on its own
    bool start(CurlLoop &loop, CurlLoop::Done done);
    void stop(CurlLoop &loop);
    void commit(); // sends the response head and held bytes; from here nothing may be replayed
    void resume(); // the client drained enough to take more
    void release();
};
} // namespace anydrip
