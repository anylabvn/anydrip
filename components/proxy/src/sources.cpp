#include "anydrip/proxy/supply.hpp"
#include "anydrip/proxy/endpoint.hpp"
#include "anydrip/network/transport.hpp"
#include <algorithm>

namespace anydrip {
namespace {
constexpr std::string_view filePrefix = "file:";
constexpr std::size_t maxFileUrl = 260;    // Windows MAX_PATH
constexpr std::size_t maxSourcesPerProxy = 32; // keeps one record small
constexpr long firstHttpError = 400;
constexpr std::size_t maxSources = 128;        // one row each in the console
constexpr int maxPerSource = 2500;             // one huge list must not crowd out the rest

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

int Supply::ingest(const std::string &text, const std::string &source, const std::string &scheme, bool local,
                   bool loopback, int *added) {
    require(text.size() <= config.sourceBytes, "Danh sách proxy vượt quá giới hạn kích thước.");
    std::istringstream in(text);
    std::string line;
    std::vector<std::string> urls;
    std::set<std::string> seen;
    while (std::getline(in, line)) {
        const auto url = endpoint(line, scheme, local, loopback);
        if (!url.empty() && seen.insert(url).second)
            urls.push_back(url);
    }
    const Tick at = epoch();
    // One huge list must not crowd out the rest: trim any source above its share, oldest first.
    std::map<std::string, int> counts;
    std::map<std::string, std::vector<std::pair<Tick, std::string>>> evictable;
    int have = 0;
    for (const auto &[url, r] : records) {
        bool hasSource = false;
        for (const auto &name : r.sources) {
            ++counts[name];
            if (name == source)
                hasSource = true;
        }
        have += hasSource;
        if (r.allowed || r.blocked || r.verifiedAt || checking.contains(url) || r.cooldownUntil > at)
            continue;
        if (r.total && r.passed)
            continue;
        for (const auto &name : r.sources)
            evictable[name].emplace_back(r.addedAt, url);
    }
    std::set<std::string> dropSet;
    for (auto &[name, rows] : evictable) {
        const int over = counts[name] - maxPerSource;
        if (over <= 0)
            continue;
        std::sort(rows.begin(), rows.end());
        for (int i = 0; i < over && i < int(rows.size()); ++i)
            dropSet.insert(rows[i].second);
    }
    if (!dropSet.empty()) {
        db.transaction([&] {
            for (const auto &url : dropSet) {
                const auto it = records.find(url);
                if (it == records.end())
                    continue;
                if (std::find(it->second.sources.begin(), it->second.sources.end(), source) !=
                    it->second.sources.end())
                    --have;
                db.erase("proxy:" + url);
                records.erase(it);
            }
        });
    }
    const int room = std::max(0, maxPerSource - have);
    std::vector<std::string> freshUrls;
    for (const auto &url : urls) {
        if (records.find(url) == records.end()) {
            if (int(freshUrls.size()) >= room)
                break;
            freshUrls.push_back(url);
        }
    }
    // Drops the oldest never-working entries in one pass so a fresh list can enter a full inventory.
    const int overflow = int(records.size()) + int(freshUrls.size()) - config.maxEntries;
    if (overflow > 0) {
        std::vector<std::pair<Tick, std::string>> unchecked, failed;
        for (const auto &[url, r] : records) {
            if (r.allowed || r.blocked || r.verifiedAt || checking.contains(url) || r.cooldownUntil > at)
                continue;
            if (!r.total)
                unchecked.emplace_back(r.addedAt, url);
            else if (!r.passed)
                failed.emplace_back(r.checkedAt ? r.checkedAt : r.addedAt, url);
        }
        std::sort(unchecked.begin(), unchecked.end());
        std::sort(failed.begin(), failed.end());
        std::vector<std::string> drop;
        drop.reserve(overflow);
        for (const auto &[_, url] : unchecked) {
            if (int(drop.size()) >= overflow)
                break;
            drop.push_back(url);
        }
        for (const auto &[_, url] : failed) {
            if (int(drop.size()) >= overflow)
                break;
            drop.push_back(url);
        }
        if (!drop.empty()) {
            db.transaction([&] {
                for (const auto &url : drop) {
                    db.erase("proxy:" + url);
                    records.erase(url);
                }
            });
        }
    }
    std::set<std::string> freshSet(freshUrls.begin(), freshUrls.end());
    int count = 0;
    db.transaction([&] {
        for (const auto &url : urls) {
            auto it = records.find(url);
            if (it == records.end()) {
                if (!freshSet.contains(url) || int(records.size()) >= config.maxEntries)
                    continue;
                ProxyRecord record;
                record.url = url;
                record.addedAt = epoch();
                it = records.emplace(url, std::move(record)).first;
                if (added)
                    ++*added;
            }
            auto &names = it->second.sources;
            if (std::find(names.begin(), names.end(), source) == names.end() && names.size() < maxSourcesPerProxy) {
                names.push_back(source);
                persist(it->second);
            }
            ++count;
        }
        if (!local) {
            // A listener that left the list is rechecked now instead of waiting for its timer.
            for (auto &[url, record] : records) {
                if (seen.contains(url) || record.due || record.blocked || checking.contains(url))
                    continue;
                if (std::find(record.sources.begin(), record.sources.end(), source) == record.sources.end())
                    continue;
                record.due = true;
                persist(record);
            }
        }
    });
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
    policyDirty = true;
    invalidate();
    searchNow();
    hooks.changed();
}

void Supply::removeSource(const std::string &name) {
    require(feeds.erase(name) == 1, "Không tìm thấy nguồn proxy.");
    db.erase("source:" + name);
    policyDirty = true;
    invalidate();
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
        const auto &rules = policy();
        hungry = std::none_of(records.begin(), records.end(), [&](const auto &entry) {
            return classify(entry.second, rules, at).state == ProxyState::Unchecked;
        });
    }
    std::vector<std::pair<std::string, const J *>> due;
    for (auto &[name, feed] : feeds) {
        const Tick age = at - feed.value("updated", Tick(0));
        const bool wanted = feed.value("pending", false) ||
                            (config.sourceRefreshMs && need && age >= config.sourceRefreshMs) ||
                            (hungry && age >= std::max(backoff, config.backoffMs));
        // Under the trusted-sources policy an untrusted list cannot cover demand by itself,
        // but it is still collected so the operator can allow entries from it.
        if (!wanted || !feed.value("enabled", true) || fetching.contains(name))
            continue;
        due.emplace_back(name, &feed);
    }
    // Pending and least recently fetched first: a busy refresh cycle must not starve later feeds.
    std::sort(due.begin(), due.end(), [](const auto &a, const auto &b) {
        const bool ap = a.second->value("pending", false), bp = b.second->value("pending", false);
        if (ap != bp)
            return ap;
        const Tick au = a.second->value("updated", Tick(0)), bu = b.second->value("updated", Tick(0));
        return au != bu ? au < bu : a.first < b.first;
    });
    for (const auto &[name, feed] : due) {
        if (int(fetching.size()) >= config.fetchConcurrency)
            break;
        fetching.insert(name);
        asio::post(*fetchWorkers, [this, name = name, url = str(*feed, "url"), rev = str(*feed, "rev"),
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
    int found = 0, added = 0;
    try {
        if (error.empty()) {
            // Only a trusted source whose own address is a literal loopback IP may list loopback proxies.
            const bool loopback = loopbackSourceAllowed(it->second.value("trusted", false), str(it->second, "url"));
            found = ingest(data, name, str(it->second, "protocol", "http"), false, loopback, &added);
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
    // New entries are worth checking now, not on the next background tick.
    if (added > 0)
        searchNow();
    invalidate();
    checkDue();
}

J Supply::sources() const {
    const auto &rules = policy();
    const auto at = epoch();
    struct Stats {
        int total = 0, checked = 0, passed = 0, usable = 0;
    };
    std::map<std::string, Stats> stats;
    for (const auto &[_, record] : records) {
        if (record.sources.empty())
            continue;
        const bool usable = classify(record, rules, at).state == ProxyState::Usable;
        for (std::size_t i = 0; i < record.sources.size(); ++i) {
            const auto &name = record.sources[i];
            if (std::find(record.sources.begin(), record.sources.begin() + std::ptrdiff_t(i), name) !=
                record.sources.begin() + std::ptrdiff_t(i))
                continue;
            auto &s = stats[name];
            ++s.total;
            s.checked += record.total > 0;
            s.passed += record.passed > 0;
            s.usable += usable;
        }
    }
    J rows = J::array();
    for (const auto &[name, feed] : feeds) {
        const auto found = stats.find(name);
        const Stats empty;
        const auto &s = found == stats.end() ? empty : found->second;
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
                        {"yield", {{"listed", feed.value("count", 0)}, {"held", s.total}, {"checked", s.checked},
                                   {"passed", s.passed}, {"usable", s.usable}}}});
    }
    return rows;
}
} // namespace anydrip
