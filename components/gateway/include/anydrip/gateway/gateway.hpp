#pragma once
#include "anydrip/network/http.hpp"
#include "anydrip/network/trace.hpp"
#include "anydrip/gateway/output_target.hpp"

namespace anydrip {
class Settings;

struct GatewayEndpoint {
    std::string router, prefix; // 9Router base URL and path prefix
    int connections = 0;        // listener cap, also bounds concurrent output forwards
};
struct GatewayHooks {
    Sink event; // request log rows
    Sink span;  // trace spans, hops "input", "router", "output"
};

// Composes the input relay (client -> 9Router), the output relay (9Router -> provider) and the
// server-side series sampler. IO-thread owned. Holds no relay logic of its own.
class Gateway {
  public:
    Gateway(asio::io_context &, GatewayEndpoint, std::shared_ptr<const Settings>, GatewayHooks);
    ~Gateway();
    Gateway(const Gateway &) = delete;
    Gateway &operator=(const Gateway &) = delete;

    // Input side.
    void submit(Peer client);
    void pause();
    void resume(bool drain = false);
    bool cancel(const std::string &id);

    // Output side. The returned correlation belongs in the RouteLease of this exchange.
    Correlation forward(Peer client, OutputTarget target, OutputDone done = {});
    void reject(Peer client, const OutputTarget &target, const std::string &reason, int status = 503,
                Tick retryMs = 0, OutputDone done = {});
    void route(const std::string &requestId, const std::string &proxy); // selected raw route

    void configure(std::shared_ptr<const Settings>);
    void beginShutdown(); // stops the io_context once every response is flushed
    void setUsableProbe(std::function<int()> usableProxies); // fills series points
    // {at,startedAt,uptimeMs,input,router:{active,totals,latency,errors,circuits},output:{http},series}
    J stats();

  private:
    struct State;
    std::unique_ptr<State> state;
};
} // namespace anydrip
