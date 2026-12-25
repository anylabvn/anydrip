#include "router_watch.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
namespace {
constexpr Tick msPerSecond = 1000;

bool proxyError(const std::string &line) {
    return line.find("proxy failed") != std::string::npos || line.find("econnreset") != std::string::npos;
}
}

RouterWatch::RouterWatch(std::string base, asio::thread_pool &pool, Supply &proxies, Post poster)
    : url(std::move(base)), worker(pool), supply(proxies), post(std::move(poster)) {}

void RouterWatch::configure(const Settings &settings) {
    statusMs = settings.integer("fleet.reconcileSec") * msPerSecond;
    logMs = settings.integer("router.logCheckSec") * msPerSecond;
    quietMs = settings.integer("router.logRecheckQuietSec") * msPerSecond;
    timeoutMs = settings.integer("router.apiTimeoutMs");
    nextStatus = nextLog = 0;
}

void RouterWatch::pulse() {
    if (!statusBusy && now() >= nextStatus) {
        statusBusy = true;
        nextStatus = now() + statusMs;
        asio::post(worker, [this, router = RouterClient{url, timeoutMs}] {
            J status;
            try {
                status = routerView(router, {{"action", "status"}});
            } catch (const std::exception &) {
                status = {{"reachable", false}, {"authenticated", false}, {"version", nullptr}};
            }
            post([this, status] {
                statusBusy = false;
                state = {{"reachable", status["reachable"]}, {"authenticated", status["authenticated"]},
                         {"version", status["version"]}};
            });
        });
    }
    if (logMs && !logBusy && now() >= nextLog)
        readLog();
}

void RouterWatch::readLog() {
    logBusy = true;
    nextLog = now() + logMs;
    asio::post(worker, [this, router = RouterClient{url, timeoutMs}] {
        J lines = J::array();
        try {
            lines = router.call("GET", "translator/console-logs").value("logs", J::array());
        } catch (const std::exception &) {
            // Reachability is reported by the status probe.
        }
        post([this, lines] {
            logBusy = false;
            std::set<std::size_t> current;
            bool alarm = false;
            for (const auto &line : lines)
                if (line.is_string()) {
                    const auto text = lower(line.get<std::string>());
                    const auto hash = std::hash<std::string>{}(text);
                    current.insert(hash);
                    alarm |= baseline && !seenLines.contains(hash) && proxyError(text);
                }
            seenLines = std::move(current);
            baseline = true;
            if (alarm)
                supply.suspectAll(quietMs);
        });
    });
}
} // namespace anydrip
