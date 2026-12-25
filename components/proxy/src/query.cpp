#include "anydrip/proxy/supply.hpp"
#include "anydrip/proxy/endpoint.hpp"

namespace anydrip {
namespace {
constexpr int defaultPage = 100;   // rows when the caller does not say
constexpr int largestPage = 25000; // bounds one response
}

J Supply::list(const J &query) const {
    const auto filter = query.contains("filter") && query["filter"].is_object() ? query["filter"] : J::object();
    const auto state = str(filter, "state"), protocol = str(filter, "protocol"), source = str(filter, "source"),
               text = lower(str(filter, "text"));
    const auto rules = policy();
    const auto at = epoch();
    std::vector<J> rows;
    for (const auto &[url, record] : records) {
        const auto verdict = classify(record, rules, at);
        const auto &names = record.sources;
        if ((!state.empty() && state != stateName(verdict.state)) ||
            (!protocol.empty() && protocol != record.protocol()) ||
            (!source.empty() && std::find(names.begin(), names.end(), source) == names.end()) ||
            (!text.empty() && url.find(text) == std::string::npos))
            continue;
        rows.push_back({{"id", url},
                        {"url", url},
                        {"protocol", record.protocol()},
                        {"state", stateName(verdict.state)},
                        {"reason", verdict.reason},
                        {"sources", names},
                        {"allowed", record.allowed},
                        {"blocked", record.blocked},
                        {"checking", checking.contains(url)},
                        {"ms", record.total ? J(record.ms) : J(nullptr)},
                        {"quality", record.total ? J(record.quality()) : J(nullptr)},
                        {"checks", record.total},
                        {"failures", record.failures},
                        {"checkedAt", record.checkedAt},
                        {"verifiedAt", record.verifiedAt},
                        {"cooldownUntil", record.cooldownUntil},
                        {"error", record.error}});
    }
    std::string key = str(query, "sort", "url");
    const bool descending = key.starts_with('-');
    if (descending)
        key.erase(0, 1);
    static const std::set<std::string> sortable = {"url", "protocol", "state", "ms", "quality",
                                                   "checkedAt", "verifiedAt", "failures"};
    require(sortable.contains(key), "Không sắp xếp được theo cột này.");
    std::stable_sort(rows.begin(), rows.end(), [&](const J &a, const J &b) {
        return descending ? b.at(key) < a.at(key) : a.at(key) < b.at(key);
    });
    const int total = int(rows.size());
    const int offset = std::clamp(query.value("offset", 0), 0, total);
    const int limit = std::clamp(query.value("limit", defaultPage), 1, largestPage);
    J page = J::array();
    for (int i = offset; i < total && i < offset + limit; ++i)
        page.push_back(std::move(rows[i]));
    return {{"rows", page}, {"total", total}};
}

int Supply::add(const std::string &text) {
    const int count = ingest(text, "manual", "http", true);
    // Typing an address is an explicit decision: admit it, unless it was blocked before.
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        auto it = records.find(endpoint(line, "http", true));
        if (it == records.end() || it->second.blocked)
            continue;
        it->second.allowed = true;
        it->second.due = true;
        persist(it->second);
    }
    searchNow();
    hooks.log("supply", "proxy_added", {{"count", count}, {"level", "info"}});
    hooks.changed();
    return count;
}

int Supply::apply(const std::string &action, const J &ids) {
    require(action == "check" || action == "allow" || action == "block" || action == "remove",
            "Thao tác proxy không được hỗ trợ.");
    require(ids.is_array() && !ids.empty() && ids.size() <= largestPage, "Chọn ít nhất một proxy.");
    for (const auto &id : ids)
        require(id.is_string() && records.contains(id.get<std::string>()), "Proxy không còn trong danh sách.");
    require(action != "check" || probeConfigured(), "Chưa đặt địa chỉ kiểm tra proxy.");
    db.sql("BEGIN IMMEDIATE");
    try {
        for (const auto &id : ids) {
            const auto url = id.get<std::string>();
            auto it = records.find(url);
            if (it == records.end())
                continue;
            if (action == "remove") {
                records.erase(it);
                db.erase("proxy:" + url);
                continue;
            }
            auto &record = it->second;
            if (action == "allow")
                allowProxy(record);
            else if (action == "block")
                blockProxy(record);
            else
                record.due = true;
            persist(record);
        }
        db.sql("COMMIT");
        searchNow();
    } catch (...) {
        db.sql("ROLLBACK");
        throw;
    }
    hooks.log("supply", "proxy_" + action, {{"count", ids.size()}, {"level", "info"}});
    hooks.changed();
    return int(ids.size());
}
} // namespace anydrip
