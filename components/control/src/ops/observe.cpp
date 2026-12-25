#include "ops.hpp"

namespace anydrip::ops {
namespace {
constexpr int traceSpans = 1000; // one request crosses a few hops and attempts, never near this
}

void monitor(ControlContext &c, Request request) {
    J gateway = c.gateway.stats(), tunnel = c.relay->stats();
    c.post([&c, request, gateway = std::move(gateway), tunnel = std::move(tunnel)] {
        request.done()(monitorSnapshot(c, gateway, tunnel));
    });
}

void events(ControlContext &c, Request request) { request.done()(c.db.events(request.q)); }

void trace(ControlContext &c, Request request) {
    const auto id = str(request.q, "id");
    if (id.empty())
        throw ApiError("invalid_request", "Thiếu mã theo vết.", "id");
    J spans = c.db.events({{"filter", {{"area", "trace"}, {"trace", id}}}, {"limit", traceSpans}}).at("rows");
    std::stable_sort(spans.begin(), spans.end(), [](const J &a, const J &b) {
        return a.value("at", Tick(0)) < b.value("at", Tick(0));
    });
    request.done()({{"trace", id}, {"spans", spans}});
}

// Read-only 9Router view, off the control thread because it blocks on the network.
void router(ControlContext &c, Request request) {
    const RouterClient client{c.opt.router, c.settings->integer("router.apiTimeoutMs")};
    offload(c, request, [client, request] {
        try {
            request.done()(routerView(client, request.q));
        } catch (const RouterError &error) {
            request.done()({{"error", "router_failed"}, {"message", error.what()}});
        } catch (const std::invalid_argument &error) {
            request.done()({{"error", "invalid_request"}, {"message", error.what()}});
        }
    });
}
} // namespace anydrip::ops
