#include "arguments.hpp"
#include "anydrip/core/settings.hpp"
#include "check.hpp"

using namespace anydrip;

namespace {
Arguments parse(std::vector<std::string> args) {
    std::vector<char *> argv;
    for (auto &arg : args)
        argv.push_back(arg.data());
    return parseArguments(int(argv.size()), argv.data());
}

void setOptionsAreTyped() {
    auto a = parse({"anydrip", "--set", "system.openBrowser=false", "--set",
                    "system.routerPort=21128", "--set", "system.prefix=\"\"", "--set",
                    "system.listen=\"127.0.0.1\"", "--set", "router.apiTimeoutMs=5000"});
    CHECK(a.settings["system.openBrowser"] == false);
    CHECK(a.settings["system.routerPort"] == 21128);
    CHECK(a.settings["system.prefix"] == "");
    CHECK(a.settings["system.listen"] == "127.0.0.1");
    CHECK(a.settings["router.apiTimeoutMs"] == 5000);
    const auto s = Settings::defaults().with(a.settings);
    CHECK(!s.flag("system.openBrowser"));
    CHECK(s.integer("system.routerPort") == 21128);
    CHECK(s.integer("router.apiTimeoutMs") == 5000);
}

void routerURLNamesLoopbackPort() {
    auto a = parse({"anydrip", "--router", "http://127.0.0.1:21128"});
    CHECK(a.settings["system.routerPort"] == 21128);
    a = parse({"anydrip", "--router", "http://localhost:21129/"});
    CHECK(a.settings["system.routerPort"] == 21129);
    a = parse({"anydrip", "--router", "http://10.0.0.5:21128"});
    CHECK(!a.settings.contains("system.routerPort"));
    a = parse({"anydrip", "--router", "http://127.0.0.1:21128", "--set",
               "system.routerPort=21130"});
    CHECK(a.settings["system.routerPort"] == 21130);
}

void badSetIsRejected() {
    CHECK_THROWS(parse({"anydrip", "--set", "system.openBrowser"}));
    CHECK_THROWS(parse({"anydrip", "--set", "=true"}));
    CHECK_THROWS(parse({"anydrip", "--set", "system.openBrowser=not-json"}));
    CHECK_THROWS(parse({"anydrip", "--set", "system.openBrowser=true", "--nope", "1"}));
}

void launchOptionsUseSettings() {
    auto a = parse({"anydrip", "--router", "http://127.0.0.1:21128", "--set",
                    "system.gatewayPort=21148", "--set", "system.adminPort=21150"});
    const auto s = Settings::defaults().with(a.settings);
    const auto o = launchOptions(a, s);
    CHECK(o.port == 21148 && o.admin == 21150);
    CHECK(o.router == "http://127.0.0.1:21128");
}
} // namespace

int main() {
    setOptionsAreTyped();
    routerURLNamesLoopbackPort();
    badSetIsRejected();
    launchOptionsUseSettings();
    std::cout << "arguments ok" << std::endl;
}
