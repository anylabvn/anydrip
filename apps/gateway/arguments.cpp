#include "arguments.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
namespace {
// A loopback --router URL names the 9Router port the gateway talks to.
void mapRouterPort(Arguments &a) {
    if (a.router.empty() || a.settings.contains("system.routerPort"))
        return;
    const std::string scheme = "http://";
    if (!a.router.starts_with(scheme))
        return;
    const auto rest = a.router.substr(scheme.size());
    const auto authority = rest.substr(0, rest.find('/'));
    const auto colon = authority.rfind(':');
    if (colon == std::string::npos)
        return;
    const auto host = authority.substr(0, colon);
    if (host != "127.0.0.1" && host != "localhost")
        return;
    const int port = number(authority.substr(colon + 1), -1);
    if (port > 0 && port <= 65535)
        a.settings["system.routerPort"] = port;
}
} // namespace

Arguments parseArguments(int argc, char **argv) {
    Arguments a;
    const std::map<std::string, std::string *> texts = {
        {"--router", &a.router}, {"--probe", &a.probe},     {"--state", &a.state},
        {"--ui", &a.ui},         {"--sources", &a.sources}, {"--config", &a.config}};
    const std::map<std::string, std::string> settingTexts = {{"--listen", "system.listen"},
                                                             {"--prefix", "system.prefix"}};
    const std::map<std::string, std::string> settingNumbers = {
        {"--port", "system.gatewayPort"},
        {"--admin", "system.adminPort"},
        {"--connections", "system.connections"}};
    for (int i = 1; i < argc; i++) {
        const std::string key = argv[i];
        if (key == "--help") {
            a.help = true;
            return a;
        }
        require(i + 1 < argc, "Missing value for " + tag(key, "option"));
        const std::string value = argv[++i];
        if (key == "--set") {
            const auto split = value.find('=');
            require(split != std::string::npos && split > 0, "Invalid setting " + tag(value, ""));
            const auto name = value.substr(0, split);
            const J parsed = parse(value.substr(split + 1));
            require(!parsed.is_discarded(), "Invalid value for " + tag(name, "setting"));
            a.settings[name] = parsed;
        } else if (const auto text = texts.find(key); text != texts.end())
            *text->second = value;
        else if (const auto plain = settingTexts.find(key); plain != settingTexts.end())
            a.settings[plain->second] = value;
        else if (const auto numeric = settingNumbers.find(key); numeric != settingNumbers.end())
            a.settings[numeric->second] = number(value, -1);
        else
            require(false, "Unknown option " + tag(key, ""));
    }
    mapRouterPort(a);
    return a;
}

Options launchOptions(const Arguments &a, const Settings &settings) {
    Options o(settings);
    o.state = a.state;
    o.ui = a.ui;
    o.sources = a.sources;
    o.probe = a.probe;
    if (!a.router.empty())
        o.router = a.router;
    if (o.router.ends_with('/'))
        o.router.pop_back();
    require(safeURL(o.router) && (o.probe.empty() || safeURL(o.probe)), "Invalid upstream or probe");
    for (const auto *host : {"127.0.0.1", "localhost"})
        for (const auto port : {o.port, o.admin})
            require(o.router != "http://" + std::string(host) + ":" + std::to_string(port),
                    "Proxy loop");
    return o;
}

} // namespace anydrip
