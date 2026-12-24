#include "anydrip/network/transport.hpp"

namespace anydrip {
std::atomic_bool stopping = false;
namespace {
std::mutex sessionLock;
std::string dashboardSession;
} // namespace
void setDashboardSession(std::string cookie) {
    std::lock_guard guard(sessionLock);
    dashboardSession = std::move(cookie);
}
std::size_t Result::write(char *p, std::size_t, std::size_t n, void *ptr) {
    auto &r = *(Result *)ptr;
    if (r.data.size() + n > r.cap) {
        r.error = "limit";
        return 0;
    }
    r.data.append(p, n);
    return n;
}

Result fetch(std::string url, int timeout, std::string proxy, std::string verb, std::string body,
             bool admin) {
    Result r;
    r.cap = proxy.empty() ? 4194304 : 16384;
    auto h = curl_easy_init();
    curl_slist *hs = nullptr;
    auto add = [&](std::string s) { hs = curl_slist_append(hs, s.c_str()); };
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "https,http");
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, long(timeout));
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_PROXY, proxy.c_str());
    curl_easy_setopt(h, CURLOPT_NOPROXY, "");
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, verb.c_str());
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, Result::write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &r);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(
        h, CURLOPT_XFERINFOFUNCTION,
        +[](void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int { return stopping ? 1 : 0; });
    if (admin) {
        std::lock_guard guard(sessionLock);
        if (!dashboardSession.empty())
            add("Cookie: " + dashboardSession);
        else if (!env("ANYDRIP_ROUTER_COOKIE").empty())
            add("Cookie: " + env("ANYDRIP_ROUTER_COOKIE"));
        if (!env("ANYDRIP_ROUTER_TOKEN").empty())
            add("x-9r-cli-token: " + env("ANYDRIP_ROUTER_TOKEN"));
    }
    if (!body.empty()) {
        add("Content-Type: application/json");
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.c_str());
    }
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hs);
    Tick t = now();
    auto code = curl_easy_perform(h);
    r.ms = now() - t;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &r.status);
    if (r.error.empty())
        r.error = netError(code);
    if (r.error.empty() && (r.status < 200 || r.status >= 300))
        r.error = "http_" + std::to_string(r.status);
    curl_slist_free_all(hs);
    curl_easy_cleanup(h);
    return r;
}

bool safeURL(std::string url) {
    if (!url.starts_with("https://") && !url.starts_with("http://"))
        return false;
    return url.size() < 2048 && url.find_first_of("@?#\r\n\t ") == std::string::npos;
}

} // namespace anydrip
