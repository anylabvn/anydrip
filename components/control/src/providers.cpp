#include "anydrip/control/admin.hpp"
namespace anydrip {
void Admin::testProviders() {
    if (testing)
        return;
    testing = true;
    auto ids = db.get("watch", J::array());
    asio::post(providers, [this, ids] {
        J results = J::object();
        for (auto &id : ids) {
            if (stopping)
                break;
            Tick t = now();
            bool ok = false;
            try {
                auto j =
                    Router{opt.router}.manage({{"resource", "test"}, {"id", id}, {"method", "POST"}});
                ok = j.value("valid", false);
            } catch (...) {
            }
            results[id.get<std::string>()] = {{"ok", ok}, {"ms", now() - t}, {"at", epoch()}};
        }
        post([this, results] {
            testing = false;
            health = results;
            db.put("health", health);
            for (auto &[id, h] : health.items())
                log("provider", "test", {{"id", id}, {"health", h}});
        });
    });
}

void Admin::providersCommand(const J &q, Done done) {
    auto op = str(q, "op");
    J cmds = op == "batch" ? q.at("items") : J::array({q});
    require(cmds.is_array() && !cmds.empty() && cmds.size() <= 50);
    for (auto &cmd : cmds)
        if (cmd.contains("template")) {
            std::string key = str(cmd, "template");
            J pattern = db.get("template:" + key);
            require(!pattern.empty());
            pattern.update(cmd, true);
            cmd = pattern;
        }
    asio::post(providers, [this, cmds, op, done] {
        J results = J::array();
        for (auto &cmd : cmds) {
            if (stopping)
                break;
            Tick t = now();
            J r;
            try {
                r = Router{opt.router}.manage(cmd);
            } catch (const std::invalid_argument &e) {
                r = {{"error", e.what()}};
            } catch (...) {
                r = {{"error", "Unsupported 9Router schema"}};
            }
            J audit = {{"resource", tag(str(cmd, "resource"))},
                       {"method", tag(str(cmd, "method", "GET"))},
                       {"id", tag(str(cmd, "id"), "")},
                       {"ms", now() - t},
                       {"ok", !r.contains("error") && r.value("valid", true)}};
            post([this, audit] { log("provider", "router", audit); });
            results.push_back(r);
        }
        done(op == "batch" ? results : results.empty() ? J::object() : results[0]);
    });
}

} // namespace anydrip
