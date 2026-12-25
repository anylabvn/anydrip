#pragma once
#include "anydrip/core/settings.hpp"

namespace anydrip {
// Process launch options. Defaults come from the system.* settings.
struct Options {
    std::string listen, router, prefix, state = "state", ui = "apps/console", probe,
                                        sources = "sources", config;
    int port = 0, admin = 0, maxConnections = 0;
    Options() : Options(Settings::defaults()) {}
    explicit Options(const Settings &settings)
        : listen(settings.text("system.listen")),
          router("http://127.0.0.1:" + std::to_string(settings.integer("system.routerPort"))),
          prefix(settings.text("system.prefix")), port(settings.integer("system.gatewayPort")),
          admin(settings.integer("system.adminPort")),
          maxConnections(settings.integer("system.connections")) {}
    // probe stays empty unless given on the command line; it then overrides proxy.checkUrl.
};

} // namespace anydrip
