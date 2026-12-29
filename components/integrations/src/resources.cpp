#include "anydrip/integrations/resources.hpp"

namespace anydrip {
namespace {
using Kind = RouterAction::Kind;

J nodeBody(const ManagedResource &wanted) {
    J body = {{"name", wanted.name}, {"prefix", wanted.prefix}, {"type", wanted.kind}, {"baseUrl", wanted.baseUrl}};
    if (wanted.kind == "openai-compatible")
        body["apiType"] = wanted.apiType;
    return body;
}

J connectionBody(const ManagedResource &wanted, const std::string &nodeId) {
    J data = {{"prefix", wanted.prefix}, {"baseUrl", wanted.baseUrl}, {"nodeName", wanted.name}};
    if (wanted.kind == "openai-compatible")
        data["apiType"] = wanted.apiType;
    // 9Router must reach the bridge directly: the proxy is chosen by the app, not by 9Router.
    return {{"provider", nodeId},          {"name", wanted.name},         {"priority", 1},
            {"isActive", wanted.active},   {"proxyPoolId", nullptr},      {"connectionProxyEnabled", false},
            {"connectionProxyUrl", ""},    {"connectionNoProxy", "*"},    {"providerSpecificData", data}};
}

J proxyPoolBody(const ManagedResource &wanted) {
    return {{"name", wanted.name}, {"proxyUrl", wanted.proxyUrl}, {"type", "http"},
            {"isActive", wanted.active}, {"strictProxy", true}};
}

J strategySettings(const J &settings, const std::string &provider, const std::string &poolId) {
    J strategies = settings.value("providerStrategies", J::object());
    if (!strategies.is_object())
        strategies = J::object();
    J entry = strategies.value(provider, J::object());
    if (!entry.is_object())
        entry = J::object();
    if (poolId.empty())
        entry.erase("proxyPoolId");
    else
        entry["proxyPoolId"] = poolId;
    if (entry.empty())
        strategies.erase(provider);
    else
        strategies[provider] = std::move(entry);
    return {{"providerStrategies", std::move(strategies)}};
}

// 9Router may answer a flag as true/false, 1/0 or "true". A value of another kind cannot be
// compared; rewriting on it would loop on a field 9Router formats its own way, so it counts
// as a match. Whatever comes in, nothing here throws.
bool flagReadable(const J &field) {
    return field.is_boolean() || field.is_number() ||
           (field.is_string() && std::set<std::string>{"true", "false", "1", "0"}.contains(lower(field.get<std::string>())));
}

bool flagMatches(const J &field, bool wanted) {
    if (!flagReadable(field))
        return true; // unknown, not a mismatch
    if (field.is_boolean())
        return field.get<bool>() == wanted;
    if (field.is_number())
        return (field.get<double>() != 0.0) == wanted;
    const auto text = lower(field.get<std::string>());
    return (text == "true" || text == "1") == wanted;
}

bool nodeMatches(const J &node, const J &body) {
    return std::all_of(body.items().begin(), body.items().end(), [&](const auto &field) {
        return node.contains(field.key()) && node[field.key()] == field.value();
    });
}

bool connectionMatches(const J &connection, const J &body) {
    const J data = connection.value("providerSpecificData", J::object());
    const J &wanted = body["providerSpecificData"];
    return str(connection, "name") == str(body, "name") && str(connection, "provider") == str(body, "provider") &&
           flagMatches(connection.value("isActive", J()), body["isActive"].get<bool>()) &&
           str(data, "prefix") == str(wanted, "prefix") && str(data, "baseUrl") == str(wanted, "baseUrl") &&
           str(data, "apiType") == str(wanted, "apiType") && !data.value("connectionProxyEnabled", false);
}

bool proxyPoolMatches(const J &pool, const J &body) {
    return str(pool, "name") == str(body, "name") && str(pool, "proxyUrl") == str(body, "proxyUrl") &&
           str(pool, "type") == str(body, "type") &&
           flagMatches(pool.value("isActive", J()), body["isActive"].get<bool>()) &&
           flagMatches(pool.value("strictProxy", J()), true);
}

std::string strategyPool(const J &settings, const std::string &provider) {
    const J strategies = settings.value("providerStrategies", J::object());
    if (!strategies.is_object())
        return "";
    const J entry = strategies.value(provider, J::object());
    return entry.is_object() ? str(entry, "proxyPoolId") : "";
}

// The recorded id wins; otherwise the reserved name identifies what a crash left behind.
const J *ownRow(const J &rows, const std::string &id, const std::string &name) {
    const J *byName = nullptr;
    for (const auto &row : rows) {
        if (!id.empty() && str(row, "id") == id && str(row, "name") == name)
            return &row;
        if (!byName && str(row, "name") == name)
            byName = &row;
    }
    return byName;
}
} // namespace

const char *actionName(Kind kind) {
    switch (kind) {
    case Kind::CreateNode: return "create_node";
    case Kind::UpdateNode: return "update_node";
    case Kind::CreateConnection: return "create_connection";
    case Kind::UpdateConnection: return "update_connection";
    case Kind::DeleteConnection: return "delete_connection";
    case Kind::DeleteNode: return "delete_node";
    case Kind::CreateProxyPool: return "create_proxy_pool";
    case Kind::UpdateProxyPool: return "update_proxy_pool";
    case Kind::DeleteProxyPool: return "delete_proxy_pool";
    case Kind::UpdateSettings: return "update_settings";
    }
    return "unknown";
}

namespace {
ResourcePlan planNative(const ManagedResource &wanted, const RouterSnapshot &seen, bool refreshKey) {
    ResourcePlan plan;
    plan.native = true;
    const J body = proxyPoolBody(wanted);
    const J *own = ownRow(seen.proxyPools, wanted.proxyPoolId, wanted.name);
    // A second pool under the reserved name is a leftover of an interrupted write.
    for (const auto &row : seen.proxyPools)
        if (own && &row != own && str(row, "name") == wanted.name)
            plan.actions.push_back({Kind::DeleteProxyPool, wanted.owner, str(row, "id"), {}});
    if (!own) {
        plan.actions.push_back({Kind::CreateProxyPool, wanted.owner, "", body});
        return plan;
    }
    plan.proxyPoolId = str(*own, "id");
    if (refreshKey || !proxyPoolMatches(*own, body))
        plan.actions.push_back({Kind::UpdateProxyPool, wanted.owner, plan.proxyPoolId, body});
    // The built-in provider must point at this pool; every other strategy stays untouched.
    if (strategyPool(seen.settings, wanted.provider) != plan.proxyPoolId)
        plan.actions.push_back(
            {Kind::UpdateSettings, wanted.owner, "", strategySettings(seen.settings, wanted.provider, plan.proxyPoolId)});
    return plan;
}
} // namespace

ResourcePlan planResource(const ManagedResource &wanted, const RouterSnapshot &seen, bool refreshKey) {
    if (wanted.native)
        return planNative(wanted, seen, refreshKey);
    ResourcePlan plan;
    const J node = nodeBody(wanted);
    const J *own = ownRow(seen.nodes, wanted.nodeId, wanted.name);
    // Deleting a node deletes its connections, so one that is not ours keeps the node.
    const auto foreign = [&](const std::string &nodeId) {
        const bool used = std::any_of(seen.connections.begin(), seen.connections.end(), [&](const J &row) {
            return str(row, "provider") == nodeId && str(row, "name") != wanted.name;
        });
        plan.foreignBinding |= used;
        return used;
    };
    // A second node under the reserved name is a leftover of an interrupted write.
    for (const auto &row : seen.nodes)
        if (own && &row != own && str(row, "name") == wanted.name && !foreign(str(row, "id")))
            plan.actions.push_back({Kind::DeleteNode, wanted.owner, str(row, "id"), {}});
    if (!own) {
        plan.actions.push_back({Kind::CreateNode, wanted.owner, "", node});
        return plan;
    }
    plan.nodeId = str(*own, "id");
    if (str(*own, "type") != wanted.kind) { // the protocol of a node cannot be edited
        if (!foreign(plan.nodeId))
            plan.actions.push_back({Kind::DeleteNode, wanted.owner, plan.nodeId, {}});
        plan.nodeId.clear();
        return plan;
    }
    if (!nodeMatches(*own, node))
        plan.actions.push_back({Kind::UpdateNode, wanted.owner, plan.nodeId, node});

    J mine = J::array();
    for (const auto &row : seen.connections)
        if (str(row, "name") == wanted.name)
            mine.push_back(row);
    const J *connection = nullptr;
    for (const auto &row : mine)
        if (str(row, "provider") == plan.nodeId && (!connection || str(row, "id") == wanted.connectionId))
            connection = &row;
    for (const auto &row : mine)
        if (&row != connection)
            plan.actions.push_back({Kind::DeleteConnection, wanted.owner, str(row, "id"), {}});
    const J body = connectionBody(wanted, plan.nodeId);
    if (!connection) {
        plan.actions.push_back({Kind::CreateConnection, wanted.owner, "", body});
        return plan;
    }
    plan.connectionId = str(*connection, "id");
    if (refreshKey || !connectionMatches(*connection, body))
        plan.actions.push_back({Kind::UpdateConnection, wanted.owner, plan.connectionId, body});
    return plan;
}

RemovalPlan planRemoval(const ManagedResource &owned, const RouterSnapshot &seen) {
    RemovalPlan plan;
    if (owned.native) {
        std::set<std::string> pools;
        for (const auto &row : seen.proxyPools)
            if (str(row, "name") == owned.name || (!owned.proxyPoolId.empty() && str(row, "id") == owned.proxyPoolId))
                pools.insert(str(row, "id"));
        // A connection bound to the pool keeps it alive; deleting it would break that provider.
        for (const auto &row : seen.connections)
            if (pools.contains(str(row, "proxyPoolId")))
                plan.foreignBinding = true;
        if (!plan.foreignBinding)
            for (const auto &id : pools)
                plan.actions.push_back({Kind::DeleteProxyPool, owned.owner, id, {}});
        // Stop pointing the built-in provider at a pool that is going away.
        const auto current = strategyPool(seen.settings, owned.provider);
        if (!current.empty() && (pools.contains(current) || current == owned.proxyPoolId))
            plan.actions.push_back(
                {Kind::UpdateSettings, owned.owner, "", strategySettings(seen.settings, owned.provider, "")});
        return plan;
    }
    std::set<std::string> nodes;
    for (const auto &row : seen.nodes)
        if (str(row, "name") == owned.name)
            nodes.insert(str(row, "id"));
    for (const auto &row : seen.connections)
        if (str(row, "name") == owned.name)
            plan.actions.push_back({Kind::DeleteConnection, owned.owner, str(row, "id"), {}});
        else if (nodes.contains(str(row, "provider")))
            plan.foreignBinding = true;
    // Deleting a node also deletes its connections, so a foreign one keeps the node.
    if (!plan.foreignBinding)
        for (const auto &id : nodes)
            plan.actions.push_back({Kind::DeleteNode, owned.owner, id, {}});
    return plan;
}
} // namespace anydrip
