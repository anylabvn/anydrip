#pragma once
#include "anydrip/core/options.hpp"

namespace anydrip {
struct Arguments {
    J settings = J::object(); // command line values of system.* settings
    std::string router, probe, state = "state", ui = "apps/console", sources = "sources", config;
    bool help = false;
};

Arguments parseArguments(int argc, char **argv);
// Launch options for these arguments; settings must already include arguments.settings.
Options launchOptions(const Arguments &arguments, const Settings &settings);

} // namespace anydrip
