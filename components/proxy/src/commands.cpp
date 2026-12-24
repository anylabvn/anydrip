#include "anydrip/proxy/pool.hpp"
namespace anydrip {
J Pool::summary() {
    while (!scanned.empty() && scanned.front() <= now() - 60000)
        scanned.pop_front();
    J counts = J::object(), bySource = J::object(), byProtocol = J::object(), errors = J::object();
    auto inc = [](J &o, std::string k) {
        if (!o.is_object())
            o = J::object();
        o[k] = o.value(k, 0) + 1;
    };
    for (auto &[u, r] : rows.items()) {
        auto status = str(r, "status");
        inc(counts, status);
        inc(byProtocol[u.substr(0, u.find(':'))], status);
        if (!str(r, "error").empty())
            inc(errors, str(r, "error"));
        for (auto &name : r["sources"])
            inc(bySource[name.get<std::string>()], status);
    }
    return {{"config", cfg},
            {"sources", sources},
            {"bySource", bySource},
            {"byProtocol", byProtocol},
            {"errors", errors},
            {"counts", counts},
            {"total", rows.size()},
            {"checking", inspecting.size()},
            {"perMinute", scanned.size()},
            {"pending", pending},
            {"running", scanning},
            {"hold", hold},
            {"pressure", pressure},
            {"slots", candidates()},
            {"lastSync", remote},
            {"syncing", syncing},
            {"probe", opt.probe}};
}
void Pool::command(const J &q, Done done) {
    auto op = str(q, "op"), name = str(q, "name");
    auto body = q.value("body", J::object());
    if (op == "pool") {
        std::string needle = lower(str(q, "q")), status = str(q, "status");
        int offset = std::max(0, q.value("offset", 0)),
            limit = std::clamp(q.value("limit", 100), 1, 25000), n = 0;
        J entries = J::object();
        for (auto &[u, r] : rows.items()) {
            if (!status.empty() && r["status"] != status)
                continue;
            if (!needle.empty() && u.find(needle) == std::string::npos &&
                lower(dump(r["sources"])).find(needle) == std::string::npos)
                continue;
            if (n++ >= offset && int(entries.size()) < limit)
                entries[u] = r;
        }
        done({{"items", entries}, {"total", n}});
        return;
    }
    if (op == "sync") {
        sync(q.value("apply", false), done);
        return;
    }
    if (op == "source") {
        require(label(name) && name != "manual");
        if (q.value("remove", false)) {
            sources.erase(name);
            db.erase("source:" + name);
        } else {
            std::string url = str(body, "url"), proto = str(body, "protocol", "http");
            require((safeURL(url) || url.starts_with("file:")) && !endpoint("1.1.1.1:80", proto).empty(),
                    "Use a URL without secrets or file:list.txt");
            require(sources.contains(name) || sources.size() < 128);
            sources[name] = {{"url", url},
                             {"protocol", proto},
                             {"enabled", body.value("enabled", true)},
                             {"rev", uid()}};
            db.put("source:" + name, sources[name]);
        }
    } else if (op == "collect") {
        for (auto &[k, s] : sources.items())
            if (name.empty() || k == name) {
                s["pending"] = true;
                db.put("source:" + k, s);
            }
        collect();
    } else if (op == "import") {
        int n = ingest(str(q, "text"), "manual", str(q, "protocol", "http"), true);
        log("pool", "import", {{"count", n}});
        done({{"parsed", n}});
        return;
    } else if (op == "change") {
        std::string todo = str(q, "action");
        auto urls = q.at("urls");
        require(urls.is_array() && !urls.empty() && urls.size() <= 25000);
        require(
            std::set<std::string>{"enable", "disable", "trust", "revoke", "approve", "check", "delete"}
                .contains(todo));
        for (auto &u : urls) {
            require(u.is_string() && rows.contains(u.get<std::string>()));
            if (todo == "approve")
                require(rows[u.get<std::string>()]["trusted"] == true, "Trust first");
        }
        require(todo != "check" || !opt.probe.empty(), "Configure --probe first");
        for (auto &value : urls) {
            std::string u = value;
            auto &r = rows[u];
            if (todo == "delete") {
                rows.erase(u);
                db.erase("proxy:" + u);
                continue;
            }
            if (todo == "check")
                r["due"] = true;
            if (todo == "enable" || todo == "disable")
                r["enabled"] = todo == "enable";
            if (todo == "trust" || todo == "revoke") {
                r["trusted"] = todo == "trust";
                r["approved"] = false;
            }
            if (todo == "approve")
                r["approved"] = true;
            persist(u);
        }
        log("pool", todo, {{"count", urls.size()}});
    } else if (op == "scanner") {
        std::string a = str(q, "action");
        require(!opt.probe.empty() || a == "stop", "Configure --probe first");
        if (a == "start" || a == "resume") {
            scanning = true;
            hold = false;
        } else if (a == "pause")
            hold = true;
        else if (a == "stop") {
            scanning = false;
            hold = true;
        } else
            require(false);
        saveScan();
        log("scanner", a);
    } else if (op == "monitor") {
        monitor();
    } else
        require(false, "Unsupported action");
    log("audit", op, {{"name", tag(name, "")}});
    done({{"ok", true}});
}

} // namespace anydrip
