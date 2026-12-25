#include "address.hpp"
#include <asio/ip/address.hpp>

namespace anydrip::tunnel {
namespace {
// Protocol limits: DNS names are at most 253 octets; an authority adds brackets and a port.
constexpr std::size_t authorityLimit = 512, hostLimit = 253;
constexpr unsigned portLimit = 65535;
} // namespace

std::optional<std::string> parseAuthority(const std::string &value, unsigned short localPort) {
    if (value.empty() || value.size() > authorityLimit ||
        value.find_first_of("/@?#\\ \t\r\n") != std::string::npos)
        return {};
    std::string host, port;
    if (value.front() == '[') {
        const auto end = value.find(']');
        if (end == std::string::npos || end + 1 >= value.size() || value[end + 1] != ':')
            return {};
        host = value.substr(1, end - 1);
        port = value.substr(end + 2);
        asio::error_code ec;
        const auto ip = asio::ip::make_address(host, ec);
        if (ec || !ip.is_v6())
            return {};
        host = "[" + ip.to_string() + "]";
    } else {
        const auto colon = value.find(':');
        if (colon == std::string::npos || value.find(':', colon + 1) != std::string::npos)
            return {};
        host = lower(value.substr(0, colon));
        port = value.substr(colon + 1);
        if (host.empty() || host.size() > hostLimit || host.front() == '.' || host.back() == '.' ||
            host.front() == '-' || host.back() == '-' || host.find("..") != std::string::npos)
            return {};
        for (const unsigned char ch : host)
            if (!((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '.'))
                return {};
    }
    unsigned n = 0;
    const auto parsed = std::from_chars(port.data(), port.data() + port.size(), n);
    if (port.empty() || parsed.ec != std::errc() || parsed.ptr != port.data() + port.size() || !n ||
        n > portLimit)
        return {};
    asio::error_code ec;
    const auto ip = asio::ip::make_address(host.front() == '[' ? host.substr(1, host.size() - 2) : host, ec);
    // Reject alternate numeric spellings instead of resolving them as DNS names.
    if (ec && (host.starts_with("0x") || std::all_of(host.begin(), host.end(), [](unsigned char ch) {
                   return (ch >= '0' && ch <= '9') || ch == '.';
               })))
        return {};
    bool local = host == "localhost" || host.ends_with(".localhost") ||
                 (!ec && (ip.is_loopback() || ip.is_unspecified()));
    if (!ec && ip.is_v6() && ip.to_v6().is_v4_mapped()) {
        const auto bytes = ip.to_v6().to_bytes();
        local |= bytes[12] == 127 || (bytes[12] == 0 && bytes[13] == 0 && bytes[14] == 0 && bytes[15] == 0);
    }
    if (local && n == localPort)
        return {};
    return host + ":" + std::to_string(n);
}

std::string safeProxy(const std::string &proxy) {
    const auto scheme = proxy.find("://");
    if (scheme == std::string::npos)
        return {};
    const auto protocol = lower(proxy.substr(0, scheme));
    static const std::set<std::string> supported = {"http", "https", "socks4", "socks4a", "socks5", "socks5h"};
    if (!supported.contains(protocol))
        return {};
    const auto end = proxy.find_first_of("/?#", scheme + 3);
    auto host = proxy.substr(scheme + 3, end == std::string::npos ? std::string::npos : end - scheme - 3);
    if (const auto at = host.rfind('@'); at != std::string::npos)
        host.erase(0, at + 1);
    if (host.empty() || host.find_first_of("\r\n\t ") != std::string::npos)
        return {};
    return protocol + "://" + host;
}
} // namespace anydrip::tunnel
