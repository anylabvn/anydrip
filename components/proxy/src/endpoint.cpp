#include "anydrip/proxy/endpoint.hpp"
#include <asio/ip/address_v4.hpp>

namespace anydrip {
namespace {
bool loopbackV4(unsigned char a) { return a == 127; }

// An address on this machine: loopback, private or reserved. Never accepted from a list.
bool localV4(unsigned char a, unsigned char b, unsigned char c) {
    return a == 0 || a == 10 || loopbackV4(a) || a >= 224 || (a == 100 && b >= 64 && b < 128) ||
           (a == 169 && b == 254) || (a == 172 && b >= 16 && b <= 31) || (a == 192 && (b == 168 || b == 0)) ||
           (a == 198 && (b == 18 || b == 19 || b == 51)) || (a == 203 && b == 0 && c == 113);
}
} // namespace

std::string endpoint(std::string raw, std::string scheme, bool local, bool loopback) {
    raw = trim(lower(raw));
    auto sep = raw.find("://");
    if (sep != std::string::npos) {
        scheme = raw.substr(0, sep);
        raw.erase(0, sep + 3);
    }
    if (!std::set<std::string>{"http", "https", "socks4", "socks5"}.contains(scheme))
        return "";
    if (const auto slash = raw.find('/'); slash != std::string::npos)
        raw.erase(slash); // a listed entry may carry a path; only the address and port matter
    auto p = raw.rfind(':');
    if (p == std::string::npos)
        return "";
    const auto host = raw.substr(0, p);
    // Exactly one colon: "1.1.1.1:80:9" is a malformed entry, not a port.
    if (host.find(':') != std::string::npos)
        return "";
    int port = number(raw.substr(p + 1));
    if (port < 1 || port > 65535)
        return "";
    asio::error_code ec;
    auto addr = asio::ip::make_address_v4(host, ec);
    if (ec)
        return "";
    auto [a, b, c, d] = addr.to_bytes();
    (void)d;
    if (!local && localV4(a, b, c) && !(loopback && loopbackV4(a)))
        return "";
    return scheme + "://" + addr.to_string() + ":" + std::to_string(port);
}

bool loopbackSourceAllowed(bool trusted, const std::string &url) {
    const auto sep = url.find("://");
    if (!trusted || sep == std::string::npos) // a host name is never a loopback address
        return false;
    const auto start = sep + 3;
    auto authority = url.substr(start, url.find('/', start) - start);
    if (authority.empty() || authority.starts_with('[')) // a name or IPv6 literal: not a loopback source
        return false;
    if (const auto at = authority.find('@'); at != std::string::npos)
        return false; // credentials are never accepted in a source address
    if (const auto colon = authority.find(':'); colon != std::string::npos)
        authority.erase(colon);
    asio::error_code ec;
    const auto address = asio::ip::make_address_v4(authority, ec);
    return !ec && address.is_loopback();
}
} // namespace anydrip
