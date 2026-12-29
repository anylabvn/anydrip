#include "anydrip/network/transport.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
std::atomic_bool stopping = false;
namespace {
// Fixed facts, not tunables: a probe or CONNECT reply is tiny, and 9Router management
// answers must not shrink when the operator lowers the source download ceiling.
constexpr std::size_t proxiedReplyBytes = 16 * 1024;
constexpr std::size_t routerReplyBytes = 4 * 1024 * 1024;

std::mutex sessionLock;
std::string dashboardSession;
std::atomic<std::size_t> sourceBytes{0};

// 9Router management calls come from a few long-lived worker threads. One easy handle per
// thread keeps its connection cache, so consecutive calls reuse the loopback connection.
CURL *adminHandle() {
    struct Cached {
        CURL *handle = curl_easy_init();
        ~Cached() {
            if (handle)
                curl_easy_cleanup(handle);
        }
    };
    thread_local Cached cached;
    return cached.handle;
}
} // namespace

TransportConfig TransportConfig::from(const Settings &settings) {
    return {std::size_t(settings.integer("proxy.sourceMaxKiB")) * 1024};
}

void configureTransport(const TransportConfig &config) { sourceBytes = config.sourceBytes; }

void setDashboardSession(std::string cookie) {
    std::lock_guard guard(sessionLock);
    dashboardSession = std::move(cookie);
}

std::size_t Result::write(char *p, std::size_t, std::size_t n, void *ptr) {
    auto &r = *static_cast<Result *>(ptr);
    if (r.data.size() + n > r.cap) {
        r.error = "limit";
        return 0;
    }
    r.data.append(p, n);
    return n;
}

std::size_t Result::header(char *p, std::size_t, std::size_t n, void *ptr) {
    auto &r = *static_cast<Result *>(ptr);
    const std::string_view line(p, n);
    const auto colon = line.find(':');
    if (colon == std::string_view::npos || lower(std::string(line.substr(0, colon))) != "retry-after")
        return n;
    const auto value = trim(std::string(line.substr(colon + 1)));
    if (value.empty())
        return n;
    char *end = nullptr;
    const long seconds = std::strtol(value.c_str(), &end, 10);
    if (end && *end == '\0' && seconds >= 0) {
        r.retryAfterMs = Tick(seconds) * 1000;
        return n;
    }
    const time_t at = curl_getdate(value.c_str(), nullptr);
    if (at > 0) {
        const Tick wait = Tick(at) * 1000 - epoch();
        r.retryAfterMs = wait > 0 ? wait : 0;
    }
    return n;
}

Result fetch(std::string url, int timeoutMs, std::string proxy, std::string verb, std::string body,
             bool admin, const std::vector<std::pair<std::string, std::string>> &headers) {
    if (!admin && opencodeHostUrl(url))
        return opencodeFetch(url, timeoutMs, proxy, verb, body, headers);
    Result r;
    const auto configured = sourceBytes.load();
    require(admin || !proxy.empty() || configured > 0, "Transport is not configured");
    r.cap = !proxy.empty() ? proxiedReplyBytes : admin ? routerReplyBytes : configured;
    CURL *h = admin ? adminHandle() : curl_easy_init();
    if (!h) {
        r.error = "transport";
        return r;
    }
    if (admin)
        curl_easy_reset(h);
    curl_slist *hs = nullptr;
    auto add = [&](const std::string &s) { hs = curl_slist_append(hs, s.c_str()); };
    curl_easy_setopt(h, CURLOPT_URL, url.c_str());
    curl_easy_setopt(h, CURLOPT_PROTOCOLS_STR, "https,http");
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, long(timeoutMs));
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(h, CURLOPT_PROXY, proxy.c_str());
    curl_easy_setopt(h, CURLOPT_NOPROXY, "");
    curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, verb.c_str());
    curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, Result::write);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, &r);
    curl_easy_setopt(h, CURLOPT_HEADERFUNCTION, Result::header);
    curl_easy_setopt(h, CURLOPT_HEADERDATA, &r);
    curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION,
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
    for (const auto &[name, value] : headers)
        add(name + ": " + value);
    if (!body.empty()) {
        add("Content-Type: application/json");
        curl_easy_setopt(h, CURLOPT_POSTFIELDS, body.c_str());
    }
    curl_easy_setopt(h, CURLOPT_HTTPHEADER, hs);
    const Tick t = now();
    const auto code = curl_easy_perform(h);
    r.ms = now() - t;
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &r.status);
    if (r.error.empty())
        r.error = netError(code);
    if (r.error.empty() && (r.status < 200 || r.status >= 300))
        r.error = "http_" + std::to_string(r.status);
    curl_slist_free_all(hs);
    if (!admin)
        curl_easy_cleanup(h);
    return r;
}

bool safeURL(std::string url) {
    if (!url.starts_with("https://") && !url.starts_with("http://"))
        return false;
    return url.size() < 2048 && url.find_first_of("@?#\r\n\t ") == std::string::npos;
}
} // namespace anydrip
