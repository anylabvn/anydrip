#include "anydrip/proxy/supply.hpp"
#include "anydrip/proxy/endpoint.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
namespace {
constexpr std::string_view filePrefix = "file:";
constexpr std::size_t maxFileUrl = 260;    // Windows MAX_PATH
constexpr std::size_t maxSourcesPerProxy = 32; // keeps one record small
constexpr long firstHttpError = 400;
constexpr std::size_t maxSources = 128;        // one row each in the console

bool listFile(const std::string &url) {
    return url.starts_with(filePrefix) && url.size() <= maxFileUrl && url.ends_with(".txt") &&
           url.substr(filePrefix.size()).find_first_of("/\\:") == std::string::npos &&
           url.find("..", filePrefix.size()) == std::string::npos;
}

std::string readList(const std::string &dir, const std::string &url, std::size_t limit) {
    const auto root = std::filesystem::canonical(dir);
    const auto file = std::filesystem::canonical(root / url.substr(filePrefix.size()));
    require(file.parent_path() == root && std::filesystem::is_regular_file(file) &&
            std::filesystem::file_size(file) <= limit);
    std::ifstream in(file, std::ios::binary);
    require(in.good());
    return {std::istreambuf_iterator<char>(in), {}};
}
} // namespace

// Drops the oldest never-working entry so a fresh list can still enter a full inventory.
bool Supply::makeRoom() {
    if (int(records.size()) < config.maxEntries)
        return true;
    auto victim = records.end();
    for (auto it = records.begin(); it != records.end(); ++it) {
        const auto &r = it->second;
        if (r.allowed || r.blocked || r.verifiedAt || !r.total || checking.contains(it->first))
            continue;
        if (victim == records.end() || r.addedAt < victim->second.addedAt)
            victim = it;
    }
    if (victim == records.end())
        return false;
    db.erase("proxy:" + victim->first);
    records.erase(victim);
    return true;
}

int Supply::ingest(const std::string &text, const std::string &source, const std::string &scheme, bool local,
                   bool loopback) {
    require(text.size() <= config.sourceBytes, "Danh sách proxy vượt quá giới hạn kích thước.");
    std::istringstream in(text);
    std::string line;
    std::set<std::string> seen;
    int count = 0;
    db.sql("BEGIN IMMEDIATE");
    try {
        while (std::getline(in, line)) {
            const auto url = endpoint(line, scheme, local, loopback);
            if (url.empty() || !seen.insert(url).second)
                continue;
            auto it = records.find(url);
            if (it == records.end()) {
                if (!makeRoom())
                    continue;
                ProxyRecord record;
                record.url = url;
                record.addedAt = epoch();
                it = records.emplace(url, std::move(record)).first;
            }
            auto &names = it->second.sources;
            if (std::find(names.begin(), names.end(), source) == names.end() && names.size() < maxSourcesPerProxy) {
                names.push_back(source);
                persist(it->second);
            }
            ++count;
        }
        db.sql("COMMIT");
    } catch (...) {
        db.sql("ROLLBACK");
        throw;
    }
    return count;
}

void Supply::saveSource(const J &body) {
    require(body.is_object(), "Nguồn proxy phải là một đối tượng.");
    const auto name = str(body, "name");
    require(label(name) && name != "manual", "Tên nguồn không hợp lệ.");
    J next = feeds.contains(name) ? feeds.at(name) : J::object();
    const auto url = str(body, "url", str(next, "url"));
    const auto protocol = str(body, "protocol", str(next, "protocol", "http"));
    require((safeURL(url) || listFile(url)) && !endpoint("1.1.1.1:80", protocol).empty(),
            "Dùng URL không chứa mật khẩu hoặc tên tệp dạng file:danh-sach.txt, giao thức http/https/socks4/socks5.");
    for (auto key : {"enabled", "trusted"})
        require(!body.contains(key) || body[key].is_boolean(), "Cờ bật/tin cậy của nguồn phải là đúng hoặc sai.");
    require(feeds.contains(name) || feeds.size() < maxSources, "Đã đạt số nguồn tối đa.");
    next.update(J{{"url", url},
                  {"protocol", protocol},
                  {"enabled", body.value("enabled", next.value("enabled", true))},
                  {"trusted", body.value("trusted", next.value("trusted", false))},
                  {"rev", uid()},
                  {"updated", 0}});
    feeds[name] = std::move(next);
    persistSource(name);
    searchNow();
    hooks.changed();
}

void Supply::removeSource(const std::string &name) {
    require(feeds.erase(name) == 1, "Không tìm thấy nguồn proxy.");
    db.erase("source:" + name);
    hooks.changed();
}

void Supply::fetchSources(const std::string &name) {
    require(name.empty() || feeds.contains(name), "Không tìm thấy nguồn proxy.");
    for (auto &[key, feed] : feeds)
        if (name.empty() || key == name) {
            feed["pending"] = true;
            persistSource(key);
        }
    searchNow();
    fetchDue();
}

// A source is fetched when asked, on its refresh period, or when demand is unmet and the
// inventory holds nothing left to try.
void Supply::fetchDue() {
    if (!fetchWorkers)
        return;
    const auto at = epoch();
    bool hungry = false;
    if (need && usableCount() < need + config.reserve) {
        const auto rules = policy();
        hungry = std::none_of(records.begin(), records.end(), [&](const auto &entry) {
            return classify(entry.second, rules, at).state == ProxyState::Unchecked;
        });
    }
    for (auto &[name, feed] : feeds) {
        if (int(fetching.size()) >= config.fetchConcurrency)
            break;
        const Tick age = at - feed.value("updated", Tick(0));
        const bool due = feed.value("pending", false) ||
                         (config.sourceRefreshMs && need && age >= config.sourceRefreshMs) ||
                         (hungry && age >= std::max(backoff, config.backoffMs));
        // Under the trusted-sources policy an untrusted list cannot cover demand by itself,
        // but it is still collected so the operator can allow entries from it.
        if (!due || !feed.value("enabled", true) || fetching.contains(name))
            continue;
        fetching.insert(name);
        asio::post(*fetchWorkers, [this, name = name, url = str(feed, "url"), rev = str(feed, "rev"),
                                   dir = sourcesDir, limit = config.sourceBytes,
                                   timeout = config.fetchTimeoutMs, flag = alive, post = hooks.post] {
            if (!*flag)
                return;
            std::string data, error;
            try {
                if (url.starts_with(filePrefix))
                    data = readList(dir, url, limit);
                else {
                    Result response = fetch(url, timeout);
                    error = response.error;
                    if (error.empty() && response.status >= firstHttpError)
                        error = "source_http_" + std::to_string(response.status);
                    data = std::move(response.data);
                }
            } catch (...) {
                error = "source_unreadable";
            }
            post([this, name, rev, data = std::move(data), error = std::move(error), flag] {
                if (*flag)
                    fetchFinished(name, rev, data, error);
            });
        });
    }
}

void Supply::fetchFinished(const std::string &name, const std::string &revision, std::string data,
                           std::string error) {
    fetching.erase(name);
    auto it = feeds.find(name);
    if (it == feeds.end() || str(it->second, "rev") != revision)
        return;
    int found = 0;
    try {
        if (error.empty()) {
            // Only a trusted source whose own address is a literal loopback IP may list loopback proxies.
            const bool loopback = loopbackSourceAllowed(it->second.value("trusted", false), str(it->second, "url"));
            found = ingest(data, name, str(it->second, "protocol", "http"), false, loopback);
        }
    } catch (...) {
        error = "source_rejected";
    }
    if (!found && error.empty())
        error = "no_valid_proxies";
    it->second["pending"] = false;
    it->second["updated"] = epoch();
    it->second["count"] = found;
    it->second["error"] = error;
    persistSource(name);
    hooks.log("supply", "source_fetched", {{"source", name}, {"count", found}, {"error", error},
                                           {"level", error.empty() ? "info" : "warn"}});
    hooks.changed();
}

J Supply::sources() const {
    const auto rules = policy();
    const auto at = epoch();
    J rows = J::array();
    for (const auto &[name, feed] : feeds) {
        int total = 0, checked = 0, passed = 0, usable = 0;
        for (const auto &[_, record] : records) {
            if (std::find(record.sources.begin(), record.sources.end(), name) == record.sources.end())
                continue;
            ++total;
            checked += record.total > 0;
            passed += record.passed > 0;
            usable += classify(record, rules, at).state == ProxyState::Usable;
        }
        const auto status = !feed.value("enabled", true)          ? "disabled"
                            : fetching.contains(name)             ? "fetching"
                            : feed.value("pending", false)        ? "pending"
                            : !str(feed, "error").empty()         ? "error"
                            : feed.value("updated", Tick(0)) > 0  ? "updated"
                                                                  : "new";
        rows.push_back({{"name", name},
                        {"url", str(feed, "url")},
                        {"protocol", str(feed, "protocol", "http")},
                        {"enabled", feed.value("enabled", true)},
                        {"trusted", feed.value("trusted", false)},
                        {"status", status},
                        {"error", str(feed, "error")},
                        {"fetchedAt", feed.value("updated", Tick(0))},
                        // Periodic refresh only; a shortage can fetch sooner.
                        {"nextFetchAt", feed.value("enabled", true) && config.sourceRefreshMs
                                            ? feed.value("updated", Tick(0)) + config.sourceRefreshMs
                                            : Tick(0)},
                        {"yield", {{"listed", feed.value("count", 0)}, {"held", total}, {"checked", checked},
                                   {"passed", passed}, {"usable", usable}}}});
    }
    return rows;
}
} // namespace anydrip
