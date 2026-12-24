#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
struct Options {
    std::string listen, router, prefix, state = "state", ui = "apps/console", probe, sources = "sources",
                                        config;
    int port, admin, maxConnections;
    Options();
};
const J &defaults();
J validated(J patch, J base = defaults());

} // namespace anydrip
