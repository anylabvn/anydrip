#include "setting_checks.hpp"
#include <asio/ip/address.hpp>

namespace anydrip::setting_checks {
namespace {
// Fixed limit: keeps a stored map from growing without bound.
constexpr std::size_t maxMapEntries = 512;

[[noreturn]] void reject(const J &spec, const std::string &why) {
    throw SettingsError(spec.at("key").get<std::string>(),
                        spec.value("label", spec.at("key").get<std::string>()) + ": " + why);
}

void range(const J &spec, const J &v) {
    if (!v.is_number_integer())
        reject(spec, "phải là số nguyên.");
    const auto low = spec.at("min").get<std::int64_t>(), high = spec.at("max").get<std::int64_t>();
    const bool tooLarge = v.is_number_unsigned() && v.get<std::uint64_t>() > std::uint64_t(high);
    if (tooLarge || v.get<std::int64_t>() < low || v.get<std::int64_t>() > high)
        reject(spec, "phải từ " + std::to_string(low) + " đến " + std::to_string(high) + ".");
}

bool hostName(const std::string &host) {
    if (host.empty() || host.size() > 253)
        return false;
    bool digitsOnly = true;
    std::size_t length = 0;
    char previous = '.';
    for (const char c : host) {
        if (c == '.') {
            if (!length || previous == '-')
                return false;
            length = 0;
        } else {
            const bool digit = c >= '0' && c <= '9';
            const bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            if ((!digit && !letter && c != '-') || (!length && c == '-') || ++length > 63)
                return false;
            digitsOnly = digitsOnly && digit;
        }
        previous = c;
    }
    if (!length || previous == '-')
        return false;
    std::error_code error;
    if (digitsOnly)
        asio::ip::make_address_v4(host, error);
    return !error;
}

// scheme://host:port with no credentials, path, query or fragment.
bool proxyUrl(const std::string &url) {
    const auto split = url.find("://");
    if (split == std::string::npos)
        return false;
    const auto scheme = url.substr(0, split);
    if (scheme != "http" && scheme != "https" && scheme != "socks4" && scheme != "socks5")
        return false;
    const auto authority = url.substr(split + 3);
    if (authority.find_first_of("/@?#\\") != std::string::npos)
        return false;
    std::string port;
    if (authority.starts_with('[')) {
        const auto end = authority.find("]:");
        if (end == std::string::npos)
            return false;
        const auto host = authority.substr(1, end - 1);
        std::error_code error;
        const auto address = asio::ip::make_address(host, error);
        if (error || !address.is_v6() || host.find('%') != std::string::npos)
            return false;
        port = authority.substr(end + 2);
    } else {
        const auto colon = authority.find(':');
        if (colon == std::string::npos || !hostName(authority.substr(0, colon)))
            return false;
        port = authority.substr(colon + 1);
    }
    const int parsed = number(port);
    return port.size() <= 5 && parsed >= 1 && parsed <= 65535;
}

// Credentials, query and fragment are refused so a stored URL never carries a secret.
bool webUrl(const std::string &url) {
    return (url.starts_with("http://") && url.size() > 7) ||
                   (url.starts_with("https://") && url.size() > 8)
               ? url.find_first_of("@?#") == std::string::npos
               : false;
}

void text(const J &spec, const J &v) {
    if (!v.is_string())
        reject(spec, "phải là chữ.");
    const auto &s = v.get_ref<const std::string &>();
    if (s.size() > spec.value("maxLength", std::size_t(2048)) ||
        std::any_of(s.begin(), s.end(), [](unsigned char c) { return c <= 32 || c >= 127; }))
        reject(spec, "quá dài hoặc có ký tự không hợp lệ.");
    const auto format = spec.value("format", "");
    if (format == "ip") {
        std::error_code error;
        asio::ip::make_address(s, error);
        if (error)
            reject(spec, "phải là địa chỉ IP.");
    } else if (format == "path") {
        if (!s.empty() && (s.front() != '/' || s.back() == '/' || !label(s)))
            reject(spec, "phải có dạng /ten-duong-dan.");
    } else if (format == "proxy") {
        if (!s.empty() && !proxyUrl(s))
            reject(spec, "phải có dạng giao-thức://máy:cổng, không kèm tài khoản.");
    } else if (format == "web") {
        if (!s.empty() && !webUrl(s))
            reject(spec, "phải là địa chỉ http hoặc https, không kèm tài khoản, ? hay #.");
    }
}

bool option(const J &spec, const J &v) {
    const auto &options = spec.at("options");
    return std::any_of(options.begin(), options.end(),
                       [&](const J &o) { return o.at("value") == v; });
}

void map(const J &spec, const J &v) {
    if (!v.is_object() || v.size() > maxMapEntries)
        reject(spec, "phải là danh sách tên và giá trị, tối đa 512 dòng.");
    const J &entry = spec.at("entry");
    for (const auto &[name, item] : v.items()) {
        if (!label(name))
            reject(spec, "tên dòng không hợp lệ.");
        J row = entry;
        row["key"] = spec.at("key");
        if (entry.at("type") == "object") {
            if (!item.is_object())
                reject(spec, "mỗi dòng phải gồm các mức giới hạn.");
            for (const auto &[field, amount] : item.items()) {
                const auto &fields = entry.at("fields");
                const auto found = std::find_if(fields.begin(), fields.end(), [&](const J &f) {
                    return f.at("key") == field;
                });
                if (found == fields.end())
                    reject(spec, "có mục không được hỗ trợ.");
                J column = *found;
                column["key"] = spec.at("key");
                value(column, amount);
            }
        } else if (entry.at("type") == "string") {
            if (!item.is_string() || !label(item.get_ref<const std::string &>()))
                reject(spec, "giá trị không hợp lệ.");
        } else
            value(row, item);
    }
}
} // namespace

void value(const J &spec, const J &v) {
    const auto type = spec.at("type").get<std::string>();
    if (type == "integer")
        range(spec, v);
    else if (type == "boolean") {
        if (!v.is_boolean())
            reject(spec, "phải là bật hoặc tắt.");
    } else if (type == "string" || type == "url")
        text(spec, v);
    else if (type == "enum") {
        if (!option(spec, v))
            reject(spec, "không phải lựa chọn hợp lệ.");
    } else if (type == "set") {
        if (!v.is_array() || std::any_of(v.begin(), v.end(), [&](const J &item) {
                return !option(spec, item) || std::count(v.begin(), v.end(), item) != 1;
            }))
            reject(spec, "có lựa chọn không hợp lệ hoặc trùng nhau.");
    } else if (type == "map")
        map(spec, v);
    else
        reject(spec, "kiểu dữ liệu chưa được hỗ trợ.");
}

void rules(const J &list, const J &values) {
    for (const auto &rule : list) {
        const auto left = rule.at("left").get<std::string>();
        const auto op = rule.at("op").get<std::string>();
        const auto a = values.at(left).get<std::int64_t>();
        const auto b = values.at(rule.at("right").get<std::string>()).get<std::int64_t>() *
                       rule.value("scale", std::int64_t(1));
        const bool ok = op == "<=" ? a <= b : op == "<" ? a < b : op == "!=" && a != b;
        if (!ok)
            throw SettingsError(left, rule.at("message").get<std::string>());
    }
}

} // namespace anydrip::setting_checks
