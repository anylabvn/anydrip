#pragma once
#include "anydrip/core/base.hpp"
#include <asio.hpp>
#include <curl/curl.h>

namespace anydrip {
// Drives a curl multi handle from asio readiness events and curl's own timer; no polling.
// IO-thread only. Completion handlers run outside every curl callback.
class CurlLoop {
  public:
    using Done = std::function<void(CURLcode)>;
    explicit CurlLoop(asio::io_context &io);
    ~CurlLoop();
    CurlLoop(const CurlLoop &) = delete;
    CurlLoop &operator=(const CurlLoop &) = delete;

    CURLM *handle() const;
    CURLSH *share() const; // DNS and TLS session cache shared by every transfer on this loop
    asio::io_context &io() const;
    bool add(CURL *easy, Done done);
    void remove(CURL *easy); // the completion handler is dropped, not called
    void forget(curl_socket_t socket); // stop watching a socket another owner takes over
    void close();

  private:
    struct State;
    std::shared_ptr<State> state;
};
} // namespace anydrip
