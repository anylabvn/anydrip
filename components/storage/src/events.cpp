#include "statement.hpp"

namespace anydrip {
namespace {
constexpr std::array filterColumns{"level", "area", "trace", "fleet", "provider", "proxy"};
constexpr int defaultPage = 100, largestPage = 1000; // bounds one reply's size
constexpr std::size_t eventBatch = 64;              // events per write transaction
constexpr std::size_t maxPending = 4096;            // bounds memory while the database is unavailable
constexpr std::int64_t dayMs = 24LL * 60 * 60 * 1000;

std::string levelOf(const J &entry) {
    const auto status = entry.find("status");
    const bool failed =
        !str(entry, "error").empty() ||
        (status != entry.end() && status->is_number_integer() && *status >= 400) ||
        (entry.contains("ok") && entry["ok"] == false);
    return failed ? "error" : "info";
}
} // namespace

void Database::event(J j) {
    std::scoped_lock lock(mutex);
    if (!j.contains("at") || !j["at"].is_number_integer())
        j["at"] = epoch();
    const auto levelIt = j.find("level");
    if (levelIt == j.end() || !levelIt->is_string() || levelIt->get_ref<const std::string &>().empty())
        j["level"] = levelOf(j);
    PendingEvent row;
    row.at = j["at"].get<std::int64_t>();
    row.body = dump(j);
    auto take = [&](const char *key, bool *present = nullptr) {
        const auto it = j.find(key);
        if (it == j.end() || !it->is_string()) {
            if (present)
                *present = false;
            return std::string();
        }
        if (present)
            *present = true;
        return std::move(it->get_ref<std::string &>());
    };
    row.area = take("area");
    row.level = take("level");
    row.trace = take("trace");
    row.fleet = take("fleet");
    row.provider = take("provider");
    bool hasProxy = false;
    row.proxy = take("proxy", &hasProxy);
    if (!hasProxy)
        row.proxy = take("endpoint");
    if (inTransaction) {
        insertLocked(row);
        if (++inserted % pruneEvery == 0)
            pruneLocked();
        return;
    }
    const bool system = row.area == "system";
    if (pending.size() >= maxPending) {
        flushLocked(); // throws while the database is unavailable
        if (pending.size() >= maxPending)
            return;
    }
    pending.push_back(std::move(row));
    if (pending.size() >= eventBatch || system)
        flushLocked();
}

J Database::events(const J &query) {
    std::scoped_lock lock(mutex);
    if (!inTransaction)
        flushLocked();
    require(query.is_object(), "Invalid log query");
    const J filter = query.value("filter", J::object());
    require(filter.is_object(), "Invalid log filter");
    for (const auto &[key, value] : filter.items())
        require(value.is_string() &&
                    (key == "text" || std::find(filterColumns.begin(), filterColumns.end(), key) !=
                                          filterColumns.end()),
                "Invalid log filter");
    std::int64_t before = 0;
    int limit = defaultPage;
    if (query.contains("before") && !query["before"].is_null()) {
        require(query["before"].is_number_integer() && query["before"] >= 0, "Invalid log cursor");
        before = query["before"].get<std::int64_t>();
    }
    if (query.contains("limit")) {
        require(query["limit"].is_number_integer(), "Invalid log limit");
        limit = int(std::clamp<std::int64_t>(query["limit"].get<std::int64_t>(), 1, largestPage));
    }
    // Only fixed column names are concatenated; every value is bound.
    std::string sqlText = "SELECT id,body FROM events WHERE 1";
    std::vector<std::string> values;
    for (const auto *column : filterColumns)
        if (const auto value = str(filter, column); !value.empty()) {
            sqlText += std::string(" AND ") + column + "=?";
            values.push_back(value);
        }
    if (const auto text = str(filter, "text"); !text.empty()) {
        sqlText += " AND instr(lower(body),lower(?))>0";
        values.push_back(text);
    }
    if (before)
        sqlText += " AND id<?";
    sqlText += " ORDER BY id DESC LIMIT ?";
    Statement select(*this, sqlText);
    for (const auto &value : values)
        select.text(value);
    if (before)
        select.number(before);
    select.number(limit + 1);
    J rows = J::array(), next = nullptr;
    std::int64_t last = 0;
    while (select.row()) {
        if (int(rows.size()) == limit) {
            next = last;
            break;
        }
        last = select.integer(0);
        J row = parse(select.column(1));
        if (!row.is_object())
            row = J::object();
        row["id"] = last;
        rows.push_back(std::move(row));
    }
    return {{"rows", std::move(rows)}, {"next", std::move(next)}};
}

void Database::retention(int rows, int days) {
    std::scoped_lock lock(mutex);
    require(rows > 0 && days >= 0, "Invalid event retention");
    maxRows = rows;
    maxDays = days;
    if (inTransaction) {
        pruneLocked();
        return;
    }
    transaction([&] { pruneLocked(); });
}

void Database::pruneLocked() {
    Statement(*this, "DELETE FROM events WHERE id<=(SELECT coalesce(max(id),0) FROM events)-?")
        .number(maxRows)
        .row();
    if (maxDays)
        Statement(*this, "DELETE FROM events WHERE at<?").number(epoch() - maxDays * dayMs).row();
}

} // namespace anydrip
