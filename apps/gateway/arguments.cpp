#include "arguments.hpp"
#include "anydrip/network/transport.hpp"

namespace anydrip {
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
        if (const auto text = texts.find(key); text != texts.end())
            *text->second = value;
        else if (const auto plain = settingTexts.find(key); plain != settingTexts.end())
            a.settings[plain->second] = value;
        else if (const auto numeric = settingNumbers.find(key); numeric != settingNumbers.end())
            a.settings[numeric->second] = number(value, -1);
        else
            require(false, "Unknown option " + tag(key, ""));
    }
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
