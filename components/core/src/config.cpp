#include "anydrip/core/config.hpp"
#include "defaults.hpp"

namespace anydrip {
Options::Options() {
    const auto net = J::parse(bundled::network);
    listen = net.at("listen");
    port = net.at("gatewayPort");
    admin = net.at("adminPort");
    maxConnections = net.at("connections");
    prefix = net.at("prefix");
    probe = net.at("probe");
    router = "http://127.0.0.1:" + dump(net.at("routerPort"));
}

const J &defaults() {
    static const J cfg = J::parse(bundled::gateway);
    return cfg;
}

J validated(J patch, J base) {
    require(patch.is_object());
    static std::map<std::string, int> high = {{"connectMs", 120000},
                                              {"memoryMiB", 4096},
                                              {"graceMs", 30000},
                                              {"lowReserve", 10000},
                                              {"monitorQuietSec", 86400},
                                              {"rps", 5000},
                                              {"rpm", 100000},
                                              {"active", 128},
                                              {"gapMs", 60000},
                                              {"queue", 1000},
                                              {"waitMs", 600000},
                                              {"deadlineMs", 3600000},
                                              {"timeoutMs", 3600000},
                                              {"retries", 8},
                                              {"backoffMs", 60000},
                                              {"retryBudget", 1000},
                                              {"breaker", 500},
                                              {"cooldownMs", 600000},
                                              {"bufferKiB", 65536},
                                              {"initialKiB", 1024},
                                              {"fetchWorkers", 6},
                                              {"checkWorkers", 24},
                                              {"probeMs", 30000},
                                              {"target", 100},
                                              {"reserve", 10000},
                                              {"quarantine", 100},
                                              {"recovery", 100},
                                              {"freshSec", 86400},
                                              {"fetchSec", 86400},
                                              {"healthSec", 86400},
                                              {"scanSec", 86400},
                                              {"syncSec", 86400},
                                              {"monitorSec", 86400},
                                              {"providerSec", 86400},
                                              {"logRows", 200000}};
    for (auto &[k, v] : patch.items()) {
        require(base.contains(k), "Unknown setting " + tag(k));
        if (high.contains(k)) {
            int minV = (k == "rps" || k == "rpm" || k == "gapMs" || k == "retries" ||
                        k == "retryBudget" || k == "reserve" || (k.ends_with("Sec") && k != "freshSec"))
                           ? 0
                           : 1;
            require(v.is_number_integer() && v >= minV && v <= high.at(k), "Out of range " + k);
        } else if (k == "mode")
            require(std::set<std::string>{"adaptive", "passthrough", "initial", "full"}.contains(
                str(patch, k)));
        else if (k == "autoTune")
            require(v.is_boolean());
        else if (k == "protocols") {
            require(v.is_array());
            for (auto &p : v)
                require(p == "http" || p == "https" || p == "socks4" || p == "socks5");
        } else {
            require(v.is_object() && v.size() <= 512);
            for (auto &[id, val] : v.items()) {
                require(label(id));
                if (k == "rules") {
                    require(val.is_object());
                    for (auto &[key, n] : val.items())
                        require((key == "rps" || key == "rpm" || key == "gapMs" || key == "active") &&
                                n.is_number_integer() && n >= 0 && n <= high.at(key));
                } else if (k == "priority")
                    require(val.is_number_integer() && val >= 0 && val <= 9);
                else
                    require(val.is_string() && label(val.get<std::string>()));
            }
        }
        base[k] = v;
    }
    require(base["initialKiB"] <= base["bufferKiB"], "Initial exceeds buffer");
    require(base["bufferKiB"].get<int>() <= 1024 * base["memoryMiB"].get<int>(),
            "Buffer exceeds memory budget");
    return base;
}

} // namespace anydrip
