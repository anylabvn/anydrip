#include "context.hpp"
#include "anydrip/control/guarded.hpp"
#include "anydrip/network/transport.hpp"

// Asks proxy.checkUrl once, directly and with no proxy: when every member of a fleet fails at
// the same moment, this is what tells a dead proxy from a dead service. No fleet traffic, no quota.
namespace anydrip {
void checkAddress(ControlContext &c, std::function<void(bool)> done) {
    const auto url = c.settings->text("proxy.checkUrl");
    if (url.empty()) { // nothing to ask: the caller treats it as inconclusive
        done(false);
        return;
    }
    const int timeout = c.settings->integer("proxy.checkTimeoutMs");
    postGuarded(c.views, [url, timeout, done = std::move(done)]() mutable {
        bool reachable = false;
        try {
            // Any HTTP answer proves the path to the check service works; only a transport
            // failure means the address itself is unreachable.
            reachable = fetch(url, timeout).status != 0;
        } catch (...) {
        }
        done(reachable);
    }, [done = std::move(done)] { done(false); });
}
} // namespace anydrip
