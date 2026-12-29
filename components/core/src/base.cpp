#include "anydrip/core/base.hpp"

namespace anydrip {
Tick now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

Tick epoch() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string env(const char *key) {
    auto v = getenv(key);
    return v ? v : "";
}

std::string lower(std::string s) {
    for (char &c : s)
        c = char(tolower((unsigned char)c));
    return s;
}

std::string trim(std::string s) {
    auto a = s.find_first_not_of(" \r\n\t");
    return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \r\n\t") - a + 1);
}

std::string uid() {
    thread_local std::mt19937_64 gen(std::random_device{}());
    char buffer[32];
    auto write = [&](char *out, std::uint64_t value) {
        return std::to_chars(out, out + 16, value, 16).ptr;
    };
    char *end = write(buffer, gen());
    end = write(end, gen());
    return std::string(buffer, std::size_t(end - buffer));
}

std::string str(const J &j, std::string k, std::string def) {
    return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : def;
}

J parse(const std::string &s) {
    return J::parse(s, nullptr, false);
}

std::string dump(const J &j) {
    return j.dump(-1, ' ', false, J::error_handler_t::replace);
}

void require(bool ok, const std::string &why) {
    if (!ok)
        throw std::invalid_argument(why);
}

int number(std::string s, int def) {
    int n = 0;
    auto [p, e] = std::from_chars(s.data(), s.data() + s.size(), n);
    return e == std::errc{} && p == s.data() + s.size() ? n : def;
}

bool label(std::string_view s) {
    return !s.empty() && s.size() <= 128 && s != "." && s != ".." &&
           s.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_./: ") ==
               std::string::npos;
}

std::string tag(std::string s, std::string def) {
    return label(s) ? s : def;
}

namespace {
constexpr std::string_view hopNames[] = {
    "connection",        "proxy-connection", "keep-alive",          "transfer-encoding",
    "te",                "trailer",          "upgrade",             "proxy-authenticate",
    "proxy-authorization", "content-length", "host",                "expect"};
} // namespace

bool equalsLower(std::string_view text, std::string_view lowerName) {
    return text.size() == lowerName.size() &&
           std::equal(text.begin(), text.end(), lowerName.begin(), [](unsigned char a, unsigned char b) {
               return std::tolower(a) == b;
           });
}

bool startsWithLower(std::string_view text, std::string_view lowerPrefix) {
    return text.size() >= lowerPrefix.size() &&
           std::equal(lowerPrefix.begin(), lowerPrefix.end(), text.begin(), [](unsigned char a, unsigned char b) {
               return std::tolower(b) == a;
           });
}

std::string header(const Headers &h, std::string_view key) {
    for (const auto &[k, v] : h)
        if (equalsLower(k, key))
            return v;
    return "";
}

bool HopHeaders::contains(std::string_view name) const {
    for (const auto fixed : hopNames)
        if (equalsLower(name, fixed))
            return true;
    for (const auto &token : extra)
        if (equalsLower(name, token))
            return true;
    return false;
}

void HopHeaders::insert(std::string name) { extra.push_back(std::move(name)); }

HopHeaders hop(const Headers &h) {
    HopHeaders result;
    for (auto &[k, v] : h)
        if (equalsLower(k, "connection")) {
            std::istringstream in(lower(v));
            std::string s;
            while (getline(in, s, ',')) {
                auto token = trim(s);
                if (!token.empty())
                    result.extra.push_back(std::move(token));
            }
        }
    return result;
}

} // namespace anydrip
