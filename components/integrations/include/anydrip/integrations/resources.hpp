#pragma once
#include "anydrip/integrations/router.hpp"

// 9Router resources owned by the app: one provider node and one connection per fleet, or for a
// built-in provider one proxy pool pointing at the fleet's CONNECT relay and its strategy.
namespace anydrip {
struct RouterAction {
    enum class Kind { CreateNode, UpdateNode, CreateConnection, UpdateConnection, DeleteConnection, DeleteNode,
                      CreateProxyPool, UpdateProxyPool, DeleteProxyPool, UpdateSettings };
    Kind kind;
    std::string owner; // fleet id
    std::string id;    // remote id, when it exists
    J body = J::object();
};
const char *actionName(RouterAction::Kind kind);

struct ManagedResource {
    std::string owner, name, prefix; // name and prefix identify ownership, also after a crash
    std::string kind, apiType, baseUrl;
    std::string nodeId, connectionId; // last seen
    bool active = true;
    // A built-in provider (9Router's own opencode) is reached through a proxy pool that points at
    // this app's CONNECT relay; no provider node or connection is created for it.
    bool native = false;
    std::string provider;    // built-in provider id in 9Router
    std::string proxyUrl;    // proxy pool URL, carries the fleet relay credential
    std::string proxyPoolId; // last seen
};

struct ResourcePlan {
    std::vector<RouterAction> actions; // only those executable right now
    std::string nodeId, connectionId;  // observed
    std::string proxyPoolId;           // observed for a native provider
    bool native = false;
    bool inSync() const {
        return actions.empty() && (native ? !proxyPoolId.empty() : !nodeId.empty() && !connectionId.empty());
    }
    bool foreignBinding = false; // a node is kept because someone else uses it
};

// refreshKey: the credential must be written again (9Router never returns it for comparison).
ResourcePlan planResource(const ManagedResource &wanted, const RouterSnapshot &seen, bool refreshKey);

struct RemovalPlan {
    std::vector<RouterAction> actions;
    bool foreignBinding = false; // someone else's connection keeps the node alive
    bool gone() const { return actions.empty() && !foreignBinding; }
};
RemovalPlan planRemoval(const ManagedResource &owned, const RouterSnapshot &seen);

// Performs one action. credential is added to connection writes only. Returns the remote id.
std::string execute(const RouterClient &router, const RouterAction &action, const std::string &credential);
} // namespace anydrip
