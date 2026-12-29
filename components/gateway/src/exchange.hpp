#pragma once
#include "anydrip/gateway/guard.hpp"
#include "anydrip/network/curl_loop.hpp"
#include "anydrip/network/http.hpp"
#include <optional>
#include <set>

namespace anydrip {
struct BufferBudget;
enum class StreamMode { Passthrough, Adaptive, Initial, Full };

// 401/403/429 are the provider's verdict on the member's identity or exit address, not a broken route.
inline bool refusalStatus(int code) { return code == 401 || code == 403 || code == 429; }

// How one upstream response is inspected, buffered and released to the client.
struct RelayPolicy {
    StreamMode mode = StreamMode::Passthrough;
    bool inference = false, dropCookies = false;
    std::size_t cap = 0, initial = 0, backlog = 0, eventLimit = 0;
    // Hold a refusal response instead of committing its head, so the relay can try another member.
    bool holdRefusal = false;
    // Hold the response head until the first body byte arrives, so a member that sends headers and
    // then stalls can still fail over before anything reaches the client.
    bool holdHead = false;
};

// One upstream HTTP attempt for one client: the transfer, the response head and the bytes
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
    BufferBudget *budget = nullptr; // set by the input relay; the held buffer is charged against it
    Tick budgetReserved = 0;
    bool ready = false, raw = false, sse = false, plain = false, paused = false, established = false;
    bool attached = false; // the easy handle is currently registered with the CurlLoop

    Exchange() = default;
    Exchange(const Exchange &) = delete;
    Exchange &operator=(const Exchange &) = delete;
    ~Exchange() { release(); }

    // Fresh handle carrying the client's method and body. Add headers, then start().
    CURL *prepare(const std::string &url, long timeoutMs, long connectMs, const std::string &proxy = {},
                  bool shielded = false);
    void addHeader(const std::string &name, const std::string &value);
    void removeHeader(const std::string &name); // suppresses a header curl would add on its own
    bool start(CurlLoop &loop, CurlLoop::Done done);
    void stop(CurlLoop &loop); // detaches from the loop; the easy handle is reused by the next prepare
    void commit(bool end = false); // sends the response head and held bytes; from here nothing may be replayed
    void resume(); // the client drained enough to take more
    void release();
    void onResponseHead(int status, const Headers &headers);
    DataFlow feedData(std::string_view part);
};
} // namespace anydrip
