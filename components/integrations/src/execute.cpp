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
    case Kind::CreateProxyPool:
        return createdId(router.call("POST", "proxy-pools", body), "proxyPool");
    case Kind::UpdateProxyPool:
        router.call("PUT", "proxy-pools/" + action.id, body);
        break;
    case Kind::DeleteProxyPool:
        router.call("DELETE", "proxy-pools/" + action.id);
        break;
    case Kind::UpdateSettings:
        router.call("PATCH", "settings", body);
        break;
    }
    return action.id;
}
} // namespace anydrip
