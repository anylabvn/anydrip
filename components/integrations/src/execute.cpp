#include "anydrip/integrations/resources.hpp"

namespace anydrip {
namespace {
using Kind = RouterAction::Kind;

std::string createdId(const J &response, const char *field) {
    const J &row = field ? response.value(field, J::object()) : response;
    const auto id = str(row, "id");
    if (id.empty())
        throw RouterError(200, "9Router không trả mã tài nguyên vừa ghi.");
    return id;
}

// Merges the one owned field into a fresh snapshot so other combos and options survive.
void setStrategy(const RouterClient &router, const RouterAction &action) {
    J all = router.call("GET", "settings").value("comboStrategies", J::object());
    const auto name = action.owner;
    if (action.body.contains("value")) {
        if (!all.contains(name) || !all[name].is_object())
            all[name] = J::object();
        all[name]["fallbackStrategy"] = action.body["value"];
    } else if (all.contains(name) && all[name].is_object()) {
        all[name].erase("fallbackStrategy");
        if (all[name].empty() && action.body.value("dropEntry", false))
            all.erase(name);
    }
    router.call("PATCH", "settings", {{"comboStrategies", all}});
}
} // namespace

std::string execute(const RouterClient &router, const RouterAction &action, const std::string &credential) {
    J body = action.body;
    switch (action.kind) {
    case Kind::CreateNode:
        return createdId(router.call("POST", "provider-nodes", body), "node");
    case Kind::UpdateNode:
        router.call("PUT", "provider-nodes/" + action.id, body);
        break;
    case Kind::CreateConnection:
        body["apiKey"] = credential;
        return createdId(router.call("POST", "providers", body), "connection");
    case Kind::UpdateConnection:
        body["apiKey"] = credential;
        router.call("PUT", "providers/" + action.id, body);
        break;
    case Kind::DeleteConnection:
        router.call("DELETE", "providers/" + action.id);
        break;
    case Kind::DeleteNode:
        router.call("DELETE", "provider-nodes/" + action.id);
        break;
    case Kind::CreateCombo:
        return createdId(router.call("POST", "combos", body), nullptr);
    case Kind::UpdateCombo:
        router.call("PUT", "combos/" + action.id, body);
        break;
    case Kind::DeleteCombo:
        router.call("DELETE", "combos/" + action.id);
        break;
    case Kind::SetStrategy:
        setStrategy(router, action);
        break;
    }
    return action.id;
}
} // namespace anydrip
