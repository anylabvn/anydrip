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
    std::ostringstream out;
    out << std::hex << gen() << gen();
    return out.str();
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

std::string header(const Headers &h, std::string key) {
    for (auto &[k, v] : h)
        if (lower(k) == key)
            return v;
    return "";
}

std::set<std::string> hop(const Headers &h) {
    std::set<std::string> result = {"connection",
                                    "proxy-connection",
                                    "keep-alive",
                                    "transfer-encoding",
                                    "te",
                                    "trailer",
                                    "upgrade",
                                    "proxy-authenticate",
                                    "proxy-authorization",
                                    "content-length",
                                    "host",
                                    "expect"};
    for (auto &[k, v] : h)
        if (lower(k) == "connection") {
            std::istringstream in(lower(v));
            std::string s;
            while (getline(in, s, ','))
                result.insert(trim(s));
        }
    return result;
}

} // namespace anydrip
