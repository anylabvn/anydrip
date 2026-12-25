#include "anydrip/storage/settings_store.hpp"
#include "check.hpp"
#include <sqlite3.h>

using namespace anydrip;

namespace {
// A fresh directory per case, removed afterwards.
struct State {
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("anydrip-storage-" + uid());
    ~State() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
    std::string dir() const { return path.string(); }
};

void keyValuesAndTransactions() {
    State state;
    Database db(state.dir());
    db.put("source:a", {{"n", 1}});
    db.put("source:b", {{"n", 2}});
    CHECK(db.all("source:").size() == 2);
    CHECK(db.get("source:a").at("n") == 1);
    CHECK_THROWS(db.transaction([&] {
        db.erase("source:a");
        throw std::runtime_error("abort");
    }));
    CHECK(db.get("source:a").at("n") == 1);
    db.erase("source:a");
    CHECK(db.get("source:a", nullptr).is_null());
}

void eventsFilterPageAndExpire() {
    State state;
    Database db(state.dir());
    for (int i = 0; i < 5; ++i)
        db.event({{"area", "input"}, {"trace", "t1"}, {"seq", i}});
    db.event({{"area", "output"}, {"error", "timeout"}, {"endpoint", "http://1.2.3.4:80"},
              {"fleet", "f1"}, {"provider", "p1"}});
    db.event({{"area", "system"}, {"at", 1}, {"event", "Old Entry"}});

    CHECK(db.events(J::object()).at("rows").size() == 7);
    const auto failed = db.events({{"filter", {{"level", "error"}}}}).at("rows");
    CHECK(failed.size() == 1 && failed[0].at("area") == "output");
    const J single = {{"fleet", "f1"},
                      {"provider", "p1"},
                      {"proxy", "http://1.2.3.4:80"},
                      {"area", "output"},
                      {"text", "TIMEOUT"}};
    for (const auto &[key, value] : single.items())
        CHECK(db.events({{"filter", {{key, value}}}}).at("rows").size() == 1);

    const auto first = db.events({{"filter", {{"trace", "t1"}}}, {"limit", 3}});
    CHECK(first.at("rows").size() == 3 && first.at("rows")[0].at("seq") == 4);
    const auto rest = db.events(
        {{"filter", {{"trace", "t1"}}}, {"limit", 3}, {"before", first.at("next")}});
    CHECK(rest.at("rows").size() == 2 && rest.at("next").is_null());

    CHECK_THROWS(db.events({{"filter", {{"body", "x"}}}}));
    CHECK_THROWS(db.events({{"before", "1"}}));
    CHECK(db.events({{"filter", {{"text", "' OR 1=1 --"}}}}).at("rows").empty());

    db.retention(100, 1);
    CHECK(db.events({{"filter", {{"text", "old entry"}}}}).at("rows").empty());
    db.retention(2, 0);
    CHECK(db.events(J::object()).at("rows").size() <= 2);
    for (int i = 0; i < 200; ++i)
        db.event({{"area", "input"}});
    CHECK(db.events({{"limit", 1000}}).at("rows").size() < 2 + 64);
}

void firstSchemaIsUpgraded() {
    State state;
    std::filesystem::create_directories(state.path);
    sqlite3 *raw = nullptr;
    CHECK(sqlite3_open((state.dir() + "/gateway.sqlite").c_str(), &raw) == SQLITE_OK);
    CHECK(sqlite3_exec(raw,
                       "CREATE TABLE data(k TEXT PRIMARY KEY,v TEXT NOT NULL);"
                       "CREATE TABLE events(id INTEGER PRIMARY KEY,at INTEGER,area TEXT,body TEXT);"
                       "INSERT INTO events(at,area,body) VALUES(1,'proxy',"
                       "'{\"endpoint\":\"e1\",\"error\":\"dns\"}');",
                       nullptr, nullptr, nullptr) == SQLITE_OK);
    sqlite3_close(raw);
    {
        Database db(state.dir());
        CHECK(db.events({{"filter", {{"proxy", "e1"}, {"level", "error"}}}}).at("rows").size() == 1);
    }
    Database reopened(state.dir());
    CHECK(reopened.events(J::object()).at("rows").size() == 1);
}

void legacySettingsMigrateWithoutLoss() {
    State state;
    Database db(state.dir());
    const J old = {{"active", 12}, {"queue", 999999}, {"target", 3}, {"reserve", 15}};
    db.put("config", old);
    db.put("preset:night", {{"rps", 1}, {"reserve", 15}});
    auto settings = loadSettings(db);
    CHECK(settings.integer("input.maxActive") == 12);
    CHECK(settings.integer("input.queueSize") == 100); // out of range: dropped alone
    CHECK(db.get("config") == old);
    CHECK(db.get("preset:night") == J({{"input.maxPerSecond", 1}}));
    CHECK((db.get("legacy:preset:night") == J({{"rps", 1}, {"reserve", 15}})));
    CHECK(db.get("settings") == J({{"input.maxActive", 12}}));

    const auto logged = db.events({{"filter", {{"text", "settings_migrated"}}}}).at("rows");
    CHECK(logged.size() == 1);
    std::map<std::string, std::pair<J, J>> changed;
    for (const auto &row : logged[0].at("changed"))
        changed[row.value("preset", "") + row.at("key").get<std::string>()] = {row.at("old"), row.at("new")};
    CHECK((changed.at("proxy.reserve") == std::pair<J, J>(15, 3)));
    CHECK((changed.at("input.queueSize") == std::pair<J, J>(999999, 100)));
    CHECK(!changed.contains("input.maxActive"));
    CHECK((changed.at("nightproxy.reserve") == std::pair<J, J>(15, 3)));

    saveSettings(db, settings.with({{"input.maxActive", 20}}));
    CHECK(loadSettings(db).integer("input.maxActive") == 20);
}
} // namespace

int main() {
    keyValuesAndTransactions();
    eventsFilterPageAndExpire();
    firstSchemaIsUpgraded();
    legacySettingsMigrateWithoutLoss();
    std::cout << "storage ok" << std::endl;
}
