#pragma once
#include "anydrip/core/base.hpp"
#include "anydrip/integrations/redaction.hpp"

// Client of the unmodified 9Router management API.
namespace anydrip {
struct RouterError : std::runtime_error {
    RouterError(int status_, const std::string &message) : std::runtime_error(message), status(status_) {}
    int status; // 0: not reachable
    bool unauthorized() const { return status == 401 || status == 403; }
};

struct RouterClient {
    std::string base;
    int timeoutMs = 0;
    // Throws RouterError. Response bodies are never put in messages: they may hold credentials.
    J call(const std::string &method, const std::string &path, const J &body = nullptr) const;
};

// What the reconciler needs to see, read in one pass.
struct RouterSnapshot {
    J nodes = J::array(), connections = J::array(), combos = J::array();
    J strategies = J::object(); // settings.comboStrategies
};
RouterSnapshot observe(const RouterClient &router);

// Read-only view for the console: action status|providers|combos|models.
J routerView(const RouterClient &router, const J &query);
} // namespace anydrip
