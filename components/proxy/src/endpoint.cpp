#include "anydrip/proxy/endpoint.hpp"
#include <asio/ip/address_v4.hpp>

namespace anydrip {
std::string endpoint(std::string raw, std::string scheme, bool local) {
    raw = trim(lower(raw));
    auto sep = raw.find("://");
    if (sep != std::string::npos) {
        scheme = raw.substr(0, sep);
        raw.erase(0, sep + 3);
    }
    if (!std::set<std::string>{"http", "https", "socks4", "socks5"}.contains(scheme))
        return "";
    auto p = raw.rfind(':');
    if (p == std::string::npos)
        return "";
    int port = number(raw.substr(p + 1));
    if (port < 1 || port > 65535)
        return "";
    asio::error_code ec;
    auto addr = asio::ip::make_address_v4(raw.substr(0, p), ec);
    if (ec)
        return "";
    auto [a, b, c, d] = addr.to_bytes();
    (void)d;
    if (!local && (a == 0 || a == 10 || a == 127 || a >= 224 || (a == 100 && b >= 64 && b < 128) ||
                   (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31) ||
                   (a == 192 && (b == 168 || b == 0)) || (a == 198 && (b == 18 || b == 19 || b == 51)) ||
                   (a == 203 && b == 0 && c == 113)))
        return "";
    return scheme + "://" + addr.to_string() + ":" + std::to_string(port);
}

} // namespace anydrip
