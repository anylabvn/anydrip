#pragma once
#include "anydrip/network/transport.hpp"
#include "anydrip/integrations/redaction.hpp"

namespace anydrip {
struct Router {
    std::string base;
    J request(std::string path, std::string method = "GET", J input = nullptr);
    J manage(J cmd);
    J sync(J desired, bool apply);
};

} // namespace anydrip
