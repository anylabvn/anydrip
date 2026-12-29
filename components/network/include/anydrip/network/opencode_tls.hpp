#pragma once
#include "anydrip/core/base.hpp"
#include "anydrip/network/errors.hpp"
#include "anydrip/network/transport.hpp"
#include <asio.hpp>
#include <functional>
#include <memory>

namespace anydrip {
// True for URLs on opencode.ai or one of its subdomains. Its free tier only answers clients
// whose TLS ClientHello matches its own CLI, so these requests need the dedicated transport.
bool opencodeHostUrl(const std::string &url);

// One HTTPS/1.1 exchange whose ClientHello reproduces the Bun runtime opencode.ai's free tier
// accepts: its cipher list, groups, signature algorithms and extension set. Runs on the caller's
// io_context; every callback fires there, never synchronously from start().
class OpencodeExchange {
  public:
    struct Callbacks {
        std::function<void(int status, const Headers &headers)> head;
        std::function<DataFlow(std::string_view)> data; // Pause stops reading until resume()
        std::function<void(CURLcode)> done;
        std::function<void()> established; // TLS handshake finished, request about to be sent
    };
    OpencodeExchange(asio::io_context &io, Callbacks callbacks);
    ~OpencodeExchange();
    OpencodeExchange(const OpencodeExchange &) = delete;
    OpencodeExchange &operator=(const OpencodeExchange &) = delete;

    void start(const std::string &url, const std::string &method, const Headers &headers, const std::string &body,
               const std::string &proxy, long timeoutMs, long connectMs);
    void pause();
    void resume();
    void cancel();
    int connectCode() const; // HTTP proxy CONNECT status, 0 when no proxy answered

  private:
    struct State;
    std::shared_ptr<State> state;
};

// Blocking variant for worker threads (proxy provider checks). Never call on the IO thread.
Result opencodeFetch(const std::string &url, int timeoutMs, const std::string &proxy, const std::string &verb,
                     const std::string &body, const std::vector<std::pair<std::string, std::string>> &headers);

// A fresh opencode session id: ses_ + 12 hex of ~(now_ms * 0x1000 + 1) + 14 base62. The free
// tier tracks quota per session id, so every probe mints a new one instead of reusing an
// exhausted session.
std::string opencodeSessionId();

// Headers for one OpenCode free-tier request. An empty session leaves the session headers for
// a probe to fill with a fresh id per attempt.
Headers opencodeHeaders(const std::string &session, const std::string &userAgent);

// Replaces the OpenCode session headers in `headers` with a fresh session id. Returns false
// when no session header was present.
bool opencodeFreshSession(Headers &headers);

// Runs one OpenCode probe request: builds the headers with a fresh session id and calls `send`;
// when the service answers 429, retries once with another fresh session id. The returned
// result carries the longest Retry-After seen on a 429.
Result opencodeProbe(const std::string &userAgent, const std::function<Result(const Headers &)> &send);
} // namespace anydrip
