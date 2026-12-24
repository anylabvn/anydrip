#include "anydrip/proxy/pool.hpp"
namespace anydrip {
int Pool::ingest(const std::string &input, std::string name, std::string scheme, bool local) {
    require(input.size() <= 4194304);
    int count = 0;
    std::istringstream in(input);
    std::string line;
    std::set<std::string> seenEndpoints;
    db.sql("BEGIN IMMEDIATE");
    try {
        while (getline(in, line)) {
            auto u = endpoint(line, scheme, local);
            if (u.empty() || !seenEndpoints.insert(u).second)
                continue;
            if (!rows.contains(u)) {
                if (rows.size() >= 25000)
                    continue;
                rows[u] = {{"enabled", true}, {"trusted", false},    {"approved", false},
                           {"status", "new"}, {"generation", uid()}, {"sources", J::array()}};
            }
            auto &r = rows[u];
            auto &src = r["sources"];
            if (find(src.begin(), src.end(), name) == src.end() && src.size() < 32) {
                src.push_back(name);
                persist(u);
            }
            count++;
        }
        db.sql("COMMIT");
    } catch (...) {
        db.sql("ROLLBACK");
        rows = db.all("proxy:");
        throw;
    }
    return count;
}

void Pool::collect() {
    for (auto &[name, s] : sources.items()) {
        if (int(fetching.size()) >= cfg.value("fetchWorkers", 0))
            break;
        if (!s.value("pending", false) || fetching.contains(name) || !s.value("enabled", true))
            continue;
        fetching.insert(name);
        auto url = str(s, "url");
        auto rev = str(s, "rev");
        asio::post(collectors, [this, url, name, rev] {
            Result r;
            try {
                if (url.starts_with("file:")) {
                    std::filesystem::path root = std::filesystem::canonical(opt.sources),
                                          p = std::filesystem::canonical(root / url.substr(5));
                    require(p.parent_path() == root && p.extension() == ".txt" &&
                            std::filesystem::is_regular_file(p) &&
                            std::filesystem::file_size(p) <= 4194304);
                    std::ifstream f(p);
                    require(f.good());
                    r.data.assign(std::istreambuf_iterator<char>(f), {});
                } else
                    r = fetch(url, 8000);
            } catch (...) {
                r.error = "source_file";
            }
            post([this, name, rev, r = std::move(r)] {
                fetching.erase(name);
                if (!sources.contains(name) || str(sources[name], "rev") != rev)
                    return;
                auto &s = sources[name];
                int n = r.error.empty() ? ingest(r.data, name, str(s, "protocol", "http")) : 0;
                s["pending"] = false;
                s["updated"] = epoch();
                s["count"] = n;
                s["error"] = n ? "" : r.error.empty() ? "no_valid_proxies" : r.error;
                db.put("source:" + name, s);
                log("source", "updated", {{"source", name}, {"size", n}, {"error", s["error"]}});
            });
        });
    }
}

void Pool::result(std::string url, std::string rev, Result res) {
    inspecting.erase(url);
    if (!rows.contains(url) || str(rows[url], "generation") != rev || stopping)
        return;
    auto &r = rows[url];
    scanned.push_back(now());
    if (res.error.empty() && res.status != 204 && trim(res.data) != "anydrip-ok")
        res.error = "probe_mismatch";
    bool ok = res.error.empty();
    if (ok)
        r["verified"] = epoch();
    r["ms"] = res.ms;
    r["checked"] = epoch();
    r["error"] = res.error;
    r["total"] = r.value("total", 0) + 1;
    r["passed"] = r.value("passed", 0) + int(ok);
    r["quality"] = int(100.0 * r.value("passed", 0) / r.value("total", 1));
    r["due"] = false;
    // A probe service refusing traffic is not evidence of a broken proxy.
    bool refused = res.status == 429 || res.status == 401 || res.status == 403;
    if (!refused) {
        r["failures"] = ok ? 0 : r.value("failures", 0) + 1;
        r["wins"] = ok ? r.value("wins", 0) + 1 : 0;
        if (ok && (r["status"] != "quarantine" || r["wins"] >= cfg["recovery"]))
            r["status"] = "healthy";
        if (!ok && r["failures"] >= cfg["quarantine"])
            r["status"] = "quarantine";
        else if (!ok && r["status"] != "healthy" && r["status"] != "quarantine")
            r["status"] = "failed";
    }
    persist(url);
    log("health", ok ? "passed" : "failed",
        {{"endpoint", url}, {"error", res.error}, {"ms", res.ms}, {"state", r["status"]}});
    if (!refused && authorized(r) && cfg["syncSec"] != 0)
        next["syncSec"] = std::min(next["syncSec"], now() + 1000);
}

void Pool::check() {
    if (hold || opt.probe.empty())
        return;
    int workers = cfg["checkWorkers"], count = 0, ready = 0;
    std::vector<std::pair<Tick, std::string>> queue;
    for (auto &[url, r] : rows.items()) {
        if (!r.value("enabled", false) || !allowed(url))
            continue;
        if (fresh(r)) {
            ++count;
            if (authorized(r))
                ++ready;
        }
        if (inspecting.contains(url))
            continue;
        bool due = r.value("due", false);
        if (!due && !scanning)
            continue;
        if (!due && r["status"] != "new")
            continue;
        queue.emplace_back(due ? r.value("checked", Tick(0)) - epoch() - 1 : 0, url);
    }
    int target = cfg["target"], reserve = cfg["reserve"];
    pressure = "manual";
    if (cfg["autoTune"] == true) {
        if (ready < target || count <= cfg.value("lowReserve", 5))
            pressure = "refill";
        else if (count < target + reserve) {
            pressure = "balanced";
            workers = std::max(1, workers / 2);
        } else {
            pressure = "idle";
            workers = 1;
        }
    }
    std::sort(queue.begin(), queue.end());
    pending = int(queue.size());
    for (auto &[_, url] : queue) {
        if (int(inspecting.size()) >= workers)
            break;
        auto &row = rows[url];
        if (pressure == "idle" && !row.value("due", false))
            break;
        inspecting.insert(url);
        int timeout = cfg["probeMs"];
        std::string rev = str(row, "generation");
        asio::post(checks, [this, url, timeout, rev] {
            auto r = fetch(opt.probe, timeout, url);
            post([this, url, rev, r = std::move(r)] { result(url, rev, r); });
        });
    }
}

} // namespace anydrip
