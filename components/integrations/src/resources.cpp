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
    }
    return "unknown";
}

ResourcePlan planResource(const ManagedResource &wanted, const RouterSnapshot &seen, bool refreshKey) {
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
