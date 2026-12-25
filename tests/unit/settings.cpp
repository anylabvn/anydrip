#include "anydrip/core/options.hpp"
#include "check.hpp"

using namespace anydrip;

namespace {
std::string rejectedKey(const Settings &settings, const J &patch) {
    try {
        static_cast<void>(settings.with(patch));
    } catch (const SettingsError &error) {
        return error.key;
    }
    return "<accepted>";
}

void defaultsAreValidAndTyped() {
    const auto s = Settings::defaults();
    CHECK(s.integer("input.maxActive") == 8);
    CHECK(s.flag("system.startRouter"));
    CHECK(s.text("fleet.onFailure") == "replace");
    CHECK(s.text("proxy.admission") == "trusted-sources");
    CHECK(s.json("proxy.protocols").size() == 4);
    CHECK(s.overrides().empty());
    CHECK(s.values().size() == Settings::schema().at("settings").size());
    CHECK_THROWS(s.integer("input.unknown"));
    CHECK_THROWS(s.flag("input.maxActive"));
}

void everyEntryIsDescribed() {
    std::set<std::string> groups;
    for (const auto &group : Settings::schema().at("groups"))
        groups.insert(group.at("id").get<std::string>());
    for (const auto &spec : Settings::schema().at("settings")) {
        CHECK(groups.contains(spec.at("group").get<std::string>()));
        CHECK(!spec.at("label").get<std::string>().empty());
        CHECK(!spec.at("description").get<std::string>().empty());
        if (spec.at("type") == "integer" && spec.at("min") == 0)
            CHECK(spec.contains("zero"));
    }
}

void updatesAreStrictAndImmutable() {
    const auto base = Settings::defaults();
    const auto next = base.with({{"input.maxActive", 16}});
    CHECK(next.integer("input.maxActive") == 16);
    CHECK(base.integer("input.maxActive") == 8);
    CHECK(next.overrides() == J({{"input.maxActive", 16}}));
    CHECK(next.with({{"input.maxActive", nullptr}}).overrides().empty());

    CHECK(rejectedKey(base, {{"input.nope", 1}}) == "input.nope");
    CHECK(rejectedKey(base, {{"input.maxActive", 0}}) == "input.maxActive");
    CHECK(rejectedKey(base, {{"input.maxActive", 129}}) == "input.maxActive");
    CHECK(rejectedKey(base, {{"input.maxActive", 1.5}}) == "input.maxActive");
    CHECK(rejectedKey(base, {{"input.maxActive", "8"}}) == "input.maxActive");
    CHECK(rejectedKey(base, {{"input.maxActive", 18446744073709551615ULL}}) == "input.maxActive");
    CHECK(rejectedKey(base, {{"proxy.admission", "all"}}) == "proxy.admission");
    CHECK(rejectedKey(base, {{"proxy.protocols", {"http", "http"}}}) == "proxy.protocols");
    CHECK(rejectedKey(base, {{"proxy.protocols", {"ftp"}}}) == "proxy.protocols");
    CHECK(rejectedKey(base, {{"system.listen", "example"}}) == "system.listen");
    CHECK(rejectedKey(base, {{"system.prefix", "ai/"}}) == "system.prefix");
    CHECK_THROWS(base.with(J::array()));
}

void urlsNeverCarrySecrets() {
    const auto base = Settings::defaults();
    for (const auto *good : {"", "http://10.0.0.2:8080", "socks5://proxy.local:1080",
                             "https://[::1]:443"})
        CHECK(rejectedKey(base, {{"router.viaProxy", good}}) == "<accepted>");
    for (const auto *bad : {"http://user:pw@host:1", "http://host", "ftp://host:21",
                            "http://host:0", "http://host:65536", "http://300.1.1.1:80",
                            "http://-a.com:80", "http://host:80/path"})
        CHECK(rejectedKey(base, {{"router.viaProxy", bad}}) == "router.viaProxy");
    CHECK(rejectedKey(base, {{"proxy.checkUrl", "http://check.local/ok"}}) == "<accepted>");
    for (const auto *bad : {"check.local", "http://a@b/", "http://b/?token=1"})
        CHECK(rejectedKey(base, {{"proxy.checkUrl", bad}}) == "proxy.checkUrl");
}

void mapsAreValidated() {
    const auto base = Settings::defaults();
    CHECK(rejectedKey(base, {{"input.rules", {{"provider:x", {{"rps", 2}}}}}}) == "<accepted>");
    CHECK(rejectedKey(base, {{"input.rules", {{"provider:x", {{"rps", -1}}}}}}) == "input.rules");
    CHECK(rejectedKey(base, {{"input.rules", {{"provider:x", {{"other", 1}}}}}}) == "input.rules");
    CHECK(rejectedKey(base, {{"input.clientPriority", {{"cli", 10}}}}) == "input.clientPriority");
    CHECK(rejectedKey(base, {{"input.providerAliases", {{"a", ""}}}}) == "input.providerAliases");
}

void crossRulesHold() {
    const auto base = Settings::defaults();
    CHECK(rejectedKey(base, {{"input.initialBufferKiB", 1024},
                             {"input.responseBufferKiB", 512}}) == "input.initialBufferKiB");
    CHECK(rejectedKey(base, {{"output.standbyMin", 4}, {"output.standbyMax", 2}}) ==
          "output.standbyMin");
    CHECK(rejectedKey(base, {{"system.adminPort", 20128}}) == "system.gatewayPort");
    CHECK(rejectedKey(base, {{"input.memoryMiB", 1}}) == "input.responseBufferKiB");
}

void legacyKeysMigrate() {
    const J old = {{"active", 12},  {"rps", 0},         {"proxyRelayWarm", 2},
                   {"target", 3},   {"autoTune", true}, {"mode", "full"},
                   {"logRows", 500}};
    const auto s = Settings::from(old);
    CHECK(s.integer("input.maxActive") == 12);
    CHECK(s.integer("input.maxPerSecond") == 0);
    CHECK(s.integer("output.standbyMin") == 2);
    CHECK(s.integer("system.eventMaxRows") == 500);
    CHECK(s.text("input.streamMode") == "full");
    // A current key wins over its old name.
    CHECK(Settings::from({{"active", 2}, {"input.maxActive", 3}}).integer("input.maxActive") == 3);
    CHECK(Settings::from({{"rotateProxy", false}}).text("fleet.onFailure") == "stop");
    CHECK(Settings::from({{"rotateProxy", true}}).text("fleet.onFailure") == "replace");
    CHECK(Settings::migrate({{"target", 3}}).empty());
    // Old defaults give way to the new ones; chosen values survive.
    CHECK(Settings::migrate({{"healthSec", 0}, {"reserve", 15}}).empty());
    CHECK(Settings::from({{"healthSec", 90}}).integer("proxy.recheckSec") == 90);
    CHECK(Settings::from(nullptr).overrides().empty());
}

void optionsFollowSettings() {
    const Options o(Settings::defaults().with({{"system.routerPort", 31000}}));
    CHECK(o.port == 20128 && o.admin == 20130 && o.maxConnections == 192);
    CHECK(o.router == "http://127.0.0.1:31000");
    CHECK(o.probe.empty());
}
} // namespace

int main() {
    defaultsAreValidAndTyped();
    everyEntryIsDescribed();
    updatesAreStrictAndImmutable();
    urlsNeverCarrySecrets();
    mapsAreValidated();
    crossRulesHold();
    legacyKeysMigrate();
    optionsFollowSettings();
    std::cout << "settings ok" << std::endl;
}
