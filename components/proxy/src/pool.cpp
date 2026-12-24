#include "anydrip/proxy/pool.hpp"

namespace anydrip {
Pool::Pool(Database &store, Options options)
    : db(store), opt(options), cfg(validated(db.get("config"))), rows(db.all("proxy:")),
      sources(db.all("source:")), scanning(db.get("scanner").value("running", false)),
      hold(db.get("scanner").value("hold", false)), remote(db.get("lastSync")) {
    db.limit = cfg["logRows"];
}

void Pool::join() {
    stopping = true;
    collectors.join();
    checks.join();
    syncer.join();
    watcher.join();
    control.join();
}

void Pool::post(std::function<void()> f) {
    asio::post(control, [this, f = std::move(f)]() mutable {
        try {
            f();
        } catch (...) {
            std::cerr << "Background operation failed\n";
        }
    });
}

void Pool::log(std::string area, std::string event, J meta) {
    meta["area"] = area;
    meta["event"] = event;
    db.event(meta);
}

void Pool::persist(std::string url) {
    db.put("proxy:" + url, rows[url]);
}

void Pool::saveScan() {
    db.put("scanner", {{"running", scanning}, {"hold", hold}});
}

bool Pool::allowed(std::string url) {
    auto &p = cfg["protocols"];
    return find(p.begin(), p.end(), url.substr(0, url.find(':'))) != p.end();
}

bool Pool::fresh(J &r) {
    return r["status"] == "healthy" &&
           epoch() - r.value("verified", Tick(0)) < 1000LL * cfg.value("freshSec", 0);
}

bool Pool::authorized(J &r) {
    return r.value("trusted", false) && r.value("approved", false);
}

J Pool::candidates() {
    std::vector<std::tuple<int, int, Tick, std::string>> ranked;
    for (auto &[u, r] : rows.items())
        if (authorized(r) && fresh(r) && r["enabled"] == true && allowed(u))
            ranked.emplace_back(-r.value("quality", 0), r.value("ms", 0), r.value("checked", Tick(0)),
                                u);
    std::sort(ranked.begin(), ranked.end());
    J desired = J::array();
    int target = cfg["target"];
    auto keep = db.get("slots", J::array());
    for (auto &u : keep)
        if (u.is_string() && rows.contains(u.get<std::string>()) && int(desired.size()) < target) {
            auto &r = rows[u.get<std::string>()];
            if (authorized(r) && fresh(r) && r["enabled"] == true && allowed(u))
                desired.push_back(u);
        }
    for (auto &e : ranked)
        if (int(desired.size()) < target &&
            find(desired.begin(), desired.end(), std::get<3>(e)) == desired.end())
            desired.push_back(std::get<3>(e));
    return desired;
}

void Pool::configure(const J &settings) {
    cfg = settings;
    next.clear();
}
void Pool::sync(bool apply, Done done) {
    require(!syncing, "Sync busy");
    syncing = true;
    auto desired = candidates();
    asio::post(syncer, [this, desired, apply, done] {
        J r;
        try {
            r = Router{opt.router}.sync(desired, apply);
        } catch (const std::invalid_argument &e) {
            r = {{"error", e.what()}};
        } catch (...) {
            r = {{"error", "Incompatible response"}};
        }
        post([this, r, desired, apply, done] {
            syncing = false;
            remote = r;
            remote["at"] = epoch();
            db.put("lastSync", remote);
            if (r.value("applied", false))
                db.put("slots", desired);
            log("sync", apply ? "apply" : "preview",
                {{"error", str(r, "error")}, {"slots", desired.size()}});
            done(remote);
        });
    });
}

void Pool::monitor() {
    if (monitoring)
        return;
    monitoring = true;
    asio::post(watcher, [this] {
        J lines;
        try {
            lines = Router{opt.router}.request("translator/console-logs").at("logs");
        } catch (...) {
        }
        post([this, lines] {
            monitoring = false;
            if (!lines.is_array()) {
                log("monitor", "unavailable");
                return;
            }
            std::deque<std::size_t> seen;
            bool alert = false;
            for (auto &l : lines)
                if (l.is_string()) {
                    std::string s = lower(l.get<std::string>());
                    auto h = std::hash<std::string>{}(s);
                    seen.push_back(h);
                    if (!baseline || find(lastLines.begin(), lastLines.end(), h) != lastLines.end())
                        continue;
                    if (s.find("429") != std::string::npos ||
                        s.find("rate limit") != std::string::npos ||
                        s.find("freeusagelimit") != std::string::npos)
                        log("monitor", "quota");
                    else if (s.find("proxy failed") != std::string::npos ||
                             s.find("econnreset") != std::string::npos)
                        alert = true;
                    else if (s.find("error 5") != std::string::npos)
                        log("monitor", "upstream_5xx");
                }
            lastLines = std::move(seen);
            baseline = true;
            if (alert) {
                log("monitor", "verify_managed");
                for (auto &[u, r] : rows.items())
                    if (authorized(r) && epoch() - r.value("checked", Tick(0)) >
                                             cfg.value("monitorQuietSec", 15) * 1000LL) {
                        r["due"] = true;
                        persist(u);
                    }
            }
        });
    });
}

void Pool::pulse() {
    if (stopping)
        return;
    auto due = [&](std::string key) {
        int seconds = cfg[key];
        if (!seconds || now() < next[key])
            return false;
        next[key] = now() + 1000LL * seconds;
        return true;
    };
    if (due("fetchSec"))
        for (auto &[_, s] : sources.items())
            s["pending"] = true;
    if (due("monitorSec"))
        monitor();
    if (due("syncSec") && !syncing && !opt.probe.empty())
        sync(true, [](J) {});
    bool active = due("healthSec"), other = due("scanSec");
    if (active || other)
        for (auto &[u, r] : rows.items())
            if ((authorized(r) ? active : other) && r["status"] != "new" && !r.value("due", false)) {
                r["due"] = true;
                persist(u);
            }
    collect();
    check();
}

} // namespace anydrip
