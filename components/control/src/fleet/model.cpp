#include "anydrip/control/fleet/model.hpp"
#include "anydrip/core/settings.hpp"
#include "anydrip/network/transport.hpp"
#include <asio/ip/address.hpp>

namespace anydrip {
namespace {
// Fixed bounds of stored text; they protect headers and 9Router fields, not behaviour.
constexpr std::size_t maxId = 80, maxName = 160, maxText = 512, maxHeader = 100, maxKeyEnv = 160,
                      maxModels = 1000;
constexpr std::string_view idChars = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_";
constexpr std::string_view keyPrefix = "ANYDRIP_KEY_";
constexpr std::string_view indexMark = "{n}";

[[noreturn]] void invalid(const std::string &field, const std::string &message) {
    throw ApiError("invalid_fleet", message, field);
}

std::string textField(const J &body, const char *key, const std::string &fallback, const std::string &field) {
    if (!body.contains(key))
        return fallback;
    if (!body[key].is_string())
        invalid(field, "Trường này phải là chữ.");
    return body[key].get<std::string>();
}

J section(const J &body, const char *key) {
    const J value = body.value(key, J::object());
    if (!value.is_object())
        invalid(key, "Trường này phải là một đối tượng.");
    return value;
}

bool printable(const std::string &s) {
    return s.size() <= maxText && std::all_of(s.begin(), s.end(), [](unsigned char c) { return c >= 32 && c <= 126; });
}

// Identity is an application header of its own: it must not replace protocol or credential headers.
bool identityHeader(const std::string &name) {
    static const std::set<std::string> reserved = {
        "authorization", "x-api-key", "api-key", "x-auth-token", "x-access-token", "x-goog-api-key",
        "host", "connection", "content-length", "transfer-encoding", "content-encoding", "content-type",
        "accept", "cookie", "set-cookie", "user-agent", "upgrade", "te", "trailer", "keep-alive", "expect",
        "forwarded", "x-forwarded-for", "x-forwarded-host", "x-forwarded-proto", "anthropic-version",
        "anthropic-beta", "x-anydrip", "www-authenticate"};
    const auto v = lower(name);
    const bool token = !name.empty() && name.size() <= maxHeader &&
                       std::all_of(name.begin(), name.end(), [](unsigned char c) {
                           return std::isalnum(c) || std::string_view("!#$%&'*+-.^_`|~").find(char(c)) !=
                                                         std::string_view::npos;
                       });
    return token && !reserved.contains(v) && !v.starts_with("sec-") && !v.starts_with("proxy-") &&
           (!v.starts_with("x-anydrip-") || v == "x-anydrip-client-id" || v == "x-anydrip-machine-id");
}

std::vector<std::string> textList(const J &value, const std::string &field) {
    if (!value.is_array() || value.size() > maxModels)
        invalid(field, "Trường này phải là danh sách.");
    std::vector<std::string> result;
    for (const auto &item : value) {
        if (!item.is_string() || item.get<std::string>().empty() || !printable(item.get<std::string>()) ||
            std::find(result.begin(), result.end(), item.get<std::string>()) != result.end())
            invalid(field, "Danh sách có mục trống, trùng hoặc có ký tự không hợp lệ.");
        result.push_back(item.get<std::string>());
    }
    return result;
}

void parseRecovery(Fleet &fleet, const J &overrides) {
    static const std::map<std::string, std::pair<int, int>> ranges = {
        {"proxyFailures", {1, 100}},    {"proxyPauseSec", {1, 86400}},
        {"providerPauseSec", {1, 86400}}, {"rateLimitWaitSec", {1, 86400}},
        {"replaceAfterFailures", {1, 100}}, {"maxReplacementsPerHour", {0, 1000}}, {"maxProbeAttemptsPerHour", {0, 1000}},
        {"refusalStreakBeforeStop", {0, 10}}};
    for (const auto &[key, value] : overrides.items()) {
        const auto field = "recovery." + key;
        if (value.is_null())
            continue;
        if (key == "onFailure") {
            if (value != "replace" && value != "rebind-proxy" && value != "stop")
                invalid(field, "Chọn replace, rebind-proxy hoặc stop.");
        } else if (key == "onRefusal") {
            if (value != "wait" && value != "replace")
                invalid(field, "Chọn wait hoặc replace.");
        } else if (key == "proveBeforeServing") {
            if (!value.is_boolean())
                invalid(field, "Giá trị phải là đúng hoặc sai.");
        } else {
            const auto range = ranges.find(key);
            if (range == ranges.end())
                invalid(field, "Không có tùy chọn phục hồi này.");
            if (!value.is_number_integer() || value.get<long long>() < range->second.first ||
                value.get<long long>() > range->second.second)
                invalid(field, "Giá trị phải nằm trong khoảng " + std::to_string(range->second.first) + " đến " +
                                   std::to_string(range->second.second) + ".");
        }
        fleet.recoveryOverrides[key] = value;
    }
}
} // namespace

FleetDefaults FleetDefaults::from(const Settings &settings) {
    FleetDefaults d;
    d.recovery = {settings.integer("fleet.proxyFailures"),       settings.integer("fleet.proxyPauseSec"),
                  settings.integer("fleet.providerPauseSec"),    settings.integer("fleet.rateLimitWaitSec"),
                  settings.text("fleet.onFailure"),              settings.text("fleet.onRefusal"),
                  settings.integer("fleet.replaceAfterFailures"),
                  settings.integer("fleet.maxReplacementsPerHour"),
                  settings.integer("fleet.maxProbeAttemptsPerHour"),
                  settings.integer("fleet.refusalStreakBeforeStop"),
                  settings.flag("fleet.proveBeforeServing")};
    d.maxMembers = settings.integer("fleet.maxMembers");
    d.subnetCap = settings.integer("proxy.subnetCap");
    return d;
}

Recovery Fleet::recovery(const FleetDefaults &defaults) const {
    Recovery r = defaults.recovery;
    const auto &o = recoveryOverrides;
    r.proxyFailures = o.value("proxyFailures", r.proxyFailures);
    r.proxyPauseSec = o.value("proxyPauseSec", r.proxyPauseSec);
    r.providerPauseSec = o.value("providerPauseSec", r.providerPauseSec);
    r.rateLimitWaitSec = o.value("rateLimitWaitSec", r.rateLimitWaitSec);
    r.onFailure = o.value("onFailure", r.onFailure);
    r.onRefusal = o.value("onRefusal", r.onRefusal);
    r.replaceAfterFailures = o.value("replaceAfterFailures", r.replaceAfterFailures);
    r.maxReplacementsPerHour = o.value("maxReplacementsPerHour", r.maxReplacementsPerHour);
    r.maxProbeAttemptsPerHour = o.value("maxProbeAttemptsPerHour", r.maxProbeAttemptsPerHour);
    r.refusalStreakBeforeStop = o.value("refusalStreakBeforeStop", r.refusalStreakBeforeStop);
    r.proveBeforeServing = o.value("proveBeforeServing", r.proveBeforeServing);
    return r;
}

J Fleet::json() const {
    return {{"id", id},
            {"name", name},
            {"enabled", enabled},
            {"count", count},
            {"upstream", {{"kind", kind}, {"apiType", apiType}, {"baseUrl", baseUrl}, {"keyEnv", keyEnv},
                          {"models", models}}},
            {"proxy", {{"mode", proxyMode}, {"protocols", protocols}}},
            {"identity", {{"clientHeader", clientHeader}, {"machineHeader", machineHeader},
                          {"userAgent", userAgent}}},
            {"recovery", recoveryOverrides}};
}

std::string upstreamAuthority(const std::string &base) {
    const auto scheme = base.find("://");
    if (scheme == std::string::npos)
        return "";
    const auto start = scheme + 3;
    const auto authority = lower(base.substr(start, base.find('/', start) - start));
    std::string host, port;
    bool explicitPort = false;
    if (authority.starts_with('[')) {
        const auto end = authority.find(']');
        if (end == std::string::npos || (end + 1 < authority.size() && authority[end + 1] != ':'))
            return "";
        asio::error_code ec;
        const auto address = asio::ip::make_address(authority.substr(1, end - 1), ec);
        if (ec || !address.is_v6())
            return "";
        host = "[" + address.to_string() + "]";
        explicitPort = end + 1 < authority.size();
        if (explicitPort)
            port = authority.substr(end + 2);
    } else {
        const auto colon = authority.find(':');
        host = authority.substr(0, colon);
        explicitPort = colon != std::string::npos;
        if (explicitPort)
            port = authority.substr(colon + 1);
        if (host.empty() || host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-.") != std::string::npos)
            return "";
        asio::error_code ec;
        const auto address = asio::ip::make_address(host, ec);
        if (!ec)
            host = address.to_string();
    }
    if (!explicitPort)
        port = base.starts_with("https://") ? "443" : "80";
    if (port.empty() || port.find_first_not_of("0123456789") != std::string::npos)
        return "";
    const int value = number(port);
    constexpr int maxPort = 65535;
    return value > 0 && value <= maxPort ? host + ":" + std::to_string(value) : "";
}

std::string memberKeyEnv(const Fleet &fleet, int index) {
    if (fleet.keyEnv.empty())
        return "";
    std::string key = fleet.keyEnv;
    const auto value = std::to_string(index);
    for (auto at = key.find(indexMark); at != std::string::npos; at = key.find(indexMark, at + value.size()))
        key.replace(at, indexMark.size(), value);
    return key;
}

Fleet parseFleet(const J &body, const FleetDefaults &defaults) {
    if (!body.is_object())
        invalid("fleet", "Nhóm provider phải là một đối tượng.");
    Fleet f;
    f.id = textField(body, "id", "", "id");
    if (f.id.empty())
        f.id = uid();
    if (f.id.size() > maxId || f.id.find_first_not_of(idChars) != std::string::npos)
        invalid("id", "Mã nhóm provider không hợp lệ.");
    f.name = trim(textField(body, "name", "", "name"));
    if (f.name.empty() || f.name.size() > maxName ||
        f.name.find_first_not_of(std::string(idChars) + ".") != std::string::npos)
        invalid("name", "Tên nhóm provider chỉ gồm chữ, số, dấu gạch, dấu chấm; tối đa 160 ký tự.");
    if (body.contains("enabled") && !body["enabled"].is_boolean())
        invalid("enabled", "Phải là đúng hoặc sai.");
    f.enabled = body.value("enabled", true);
    if (!body.contains("count") || !body["count"].is_number_integer() || body["count"].get<long long>() < 1 ||
        body["count"].get<long long>() > defaults.maxMembers)
        invalid("count", "Số provider phải từ 1 đến " + std::to_string(defaults.maxMembers) + ".");
    f.count = body["count"].get<int>();

    const J upstream = section(body, "upstream");
    f.kind = textField(upstream, "kind", "openai-compatible", "upstream.kind");
    if (f.kind != "openai-compatible" && f.kind != "anthropic-compatible")
        invalid("upstream.kind", "Loại dịch vụ AI không được hỗ trợ.");
    f.apiType = textField(upstream, "apiType", "chat", "upstream.apiType");
    if ((f.apiType != "chat" && f.apiType != "responses") ||
        (f.kind == "anthropic-compatible" && f.apiType != "chat"))
        invalid("upstream.apiType", "Kiểu API không hợp với loại dịch vụ AI.");
    f.baseUrl = textField(upstream, "baseUrl", "", "upstream.baseUrl");
    while (f.baseUrl.ends_with('/'))
        f.baseUrl.pop_back();
    if (!safeURL(f.baseUrl) || f.baseUrl.find_first_of("%\\") != std::string::npos ||
        f.baseUrl.find("/../") != std::string::npos || upstreamAuthority(f.baseUrl).empty())
        invalid("upstream.baseUrl", "Địa chỉ API phải là http(s), không chứa mật khẩu hay tham số.");
    // An empty name means the AI service needs no credential (for example opencode.ai free models).
    f.keyEnv = textField(upstream, "keyEnv", "", "upstream.keyEnv");
    if (!f.keyEnv.empty()) {
        const auto expanded = memberKeyEnv(f, 1);
        if (!expanded.starts_with(keyPrefix) || expanded.size() <= keyPrefix.size() || expanded.size() > maxKeyEnv ||
            expanded.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_") != std::string::npos)
            invalid("upstream.keyEnv", "Ghi tên biến môi trường dạng ANYDRIP_KEY_TEN hoặc ANYDRIP_KEY_TEN_{n}.");
    }
    f.models = textList(upstream.value("models", J::array()), "upstream.models");

    const J proxy = section(body, "proxy");
    f.proxyMode = textField(proxy, "mode", "exclusive", "proxy.mode");
    static const std::set<std::string> modes = {"exclusive", "sticky", "round-robin", "random", "direct"};
    if (!modes.contains(f.proxyMode))
        invalid("proxy.mode", "Cách gắn proxy không được hỗ trợ.");
    f.protocols = textList(proxy.value("protocols", J::array()), "proxy.protocols");
    for (const auto &protocol : f.protocols)
        if (protocol != "http" && protocol != "https" && protocol != "socks4" && protocol != "socks5")
            invalid("proxy.protocols", "Giao thức proxy không được hỗ trợ.");

    const J identity = section(body, "identity");
    f.clientHeader = textField(identity, "clientHeader", "X-AnyDrip-Client-Id", "identity.clientHeader");
    f.machineHeader = textField(identity, "machineHeader", "X-AnyDrip-Machine-Id", "identity.machineHeader");
    if (!identityHeader(f.clientHeader))
        invalid("identity.clientHeader", "Tên header này không dùng được cho danh tính.");
    if (!identityHeader(f.machineHeader) || lower(f.clientHeader) == lower(f.machineHeader))
        invalid("identity.machineHeader", "Tên header này không dùng được cho danh tính.");
    f.userAgent = textField(identity, "userAgent", "", "identity.userAgent");
    if (!printable(f.userAgent))
        invalid("identity.userAgent", "User-Agent có ký tự không hợp lệ.");
    parseRecovery(f, section(body, "recovery"));
    return f;
}

namespace {
std::string loopAuthority(const std::string &url) {
    auto authority = upstreamAuthority(url);
    if (authority.starts_with("localhost:"))
        authority.replace(0, 9, "127.0.0.1");
    else if (authority.starts_with("[::1]:"))
        authority.replace(0, 5, "127.0.0.1");
    return authority;
}
} // namespace

void checkUpstream(const Fleet &fleet, const std::string &routerUrl, const std::string &bridgeBase,
                   const std::string &inputUrl) {
    const auto target = loopAuthority(fleet.baseUrl);
    if (!routerUrl.empty() && target == loopAuthority(routerUrl))
        invalid("upstream.baseUrl",
                "Địa chỉ API đang trỏ về 9Router của AnyDrip. Nhập địa chỉ gốc của dịch vụ AI, ví dụ https://opencode.ai/zen/v1.");
    if (!bridgeBase.empty() && target == loopAuthority(bridgeBase))
        invalid("upstream.baseUrl",
                "Địa chỉ API đang trỏ về bridge của AnyDrip. Nhập địa chỉ gốc của dịch vụ AI, ví dụ https://opencode.ai/zen/v1.");
    if (!inputUrl.empty() && target == loopAuthority(inputUrl))
        invalid("upstream.baseUrl",
                "Địa chỉ API đang trỏ về relay đầu vào của AnyDrip. Nhập địa chỉ gốc của dịch vụ AI, ví dụ https://opencode.ai/zen/v1.");
}

void checkAgainst(const Fleet &fleet, const std::vector<const Fleet *> &others) {
    for (const auto *other : others) {
        if (other->id == fleet.id)
            continue;
        if (other->name == fleet.name)
            invalid("name", "Đã có nhóm provider khác trùng tên.");
    }
}
} // namespace anydrip
