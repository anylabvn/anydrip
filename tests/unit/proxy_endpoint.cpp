#include "anydrip/proxy/endpoint.hpp"
#include "anydrip/proxy/state.hpp"
#include "check.hpp"

// The address rule for proxy lists: a list entry on this machine or a private network is
// thrown away, unless a trusted source is itself addressed with a literal loopback IP.
using namespace anydrip;

namespace {
void publicAddressesPass() {
    CHECK(endpoint("1.1.1.1:8080", "http", false, false) == "http://1.1.1.1:8080");
    CHECK(endpoint("socks5://8.8.8.8:1080", "http", false, false) == "socks5://8.8.8.8:1080");
    CHECK(endpoint("9.9.9.9:3128", "https", false, false) == "https://9.9.9.9:3128");
}

void localAddressesAreDropped() {
    for (const char *raw : {"127.0.0.1:80", "10.1.2.3:80", "172.16.0.1:80", "192.168.1.1:80",
                            "169.254.1.1:80", "100.64.0.1:80", "0.0.0.0:80", "224.0.0.1:80",
                            "198.18.0.1:80", "203.0.113.9:80"})
        CHECK(endpoint(raw, "http", false, false).empty());
    // A host name is never an address this module accepts.
    CHECK(endpoint("localhost:80", "http", false, false).empty());
    CHECK(endpoint("example.com:80", "http", false, false).empty());
    // IPv6 literals are not part of the list format.
    CHECK(endpoint("[::1]:80", "http", false, false).empty());
}

void badFormatIsRejected() {
    for (const char *raw : {"", "1.1.1.1", "1.1.1.1:", "1.1.1.1:0", "1.1.1.1:65536", "1.1.1.1:http",
                            "ftp://1.1.1.1:21", "1.1.1.1:8080:9"}) {
        CHECK(endpoint(raw, "http", false, false).empty());
    }
    // A listed entry that carries a path keeps only its address and port.
    CHECK(endpoint("http://1.1.1.1:8080/path", "http", false, false) == "http://1.1.1.1:8080");
}

void loopbackNeedsTrustAndALiteralSourceAddress() {
    CHECK(loopbackSourceAllowed(true, "http://127.0.0.1:9000/list.txt"));
    CHECK(loopbackSourceAllowed(true, "http://127.5.5.5/list"));
    CHECK(!loopbackSourceAllowed(false, "http://127.0.0.1:9000/list.txt")); // not trusted
    CHECK(!loopbackSourceAllowed(true, "http://localhost:9000/list"));      // a name, never an address
    CHECK(!loopbackSourceAllowed(true, "http://[::1]:9000/list"));          // IPv6 literal
    CHECK(!loopbackSourceAllowed(true, "http://10.0.0.1:9000/list"));       // private stays excluded
    CHECK(!loopbackSourceAllowed(true, "http://example.com/list"));        // host name
    CHECK(!loopbackSourceAllowed(true, ""));                              // no scheme
    CHECK(!loopbackSourceAllowed(true, "file:list.txt"));                 // not a URL with an authority
}

void allowedLoopbackEntryIsKept() {
    // Only a trusted loopback source may carry loopback entries, and only as loopback.
    CHECK(endpoint("127.0.0.1:9050", "socks5", false, true) == "socks5://127.0.0.1:9050");
    // The same entry without that permission stays dropped.
    CHECK(endpoint("127.0.0.1:9050", "socks5", false, false).empty());
    // Permission for loopback never admits a private address.
    CHECK(endpoint("192.168.1.5:1080", "socks5", false, true).empty());
}

void aManualAddMayUseLocalAddresses() {
    // A person typing an address is a different rule: `local` keeps it.
    CHECK(endpoint("127.0.0.1:8080", "http", true, false) == "http://127.0.0.1:8080");
    CHECK(endpoint("192.168.1.5:3128", "http", true, false) == "http://192.168.1.5:3128");
}

void rateLimitCooldownIsNeverShortened() {
    ProxyPolicy policy;
    policy.protocols = {"http"};
    policy.admission = Admission::AnyPassing;
    policy.freshMs = 60'000;
    policy.quarantineAfter = 3;
    ProxyRecord r;
    r.url = "http://10.0.0.4:80";
    applyCheck(r, {true, false, "", 5}, policy, 10);
    CHECK(classify(r, policy, 10).state == ProxyState::Usable);
    // A provider 429 cools the exit for the wait it was given and marks it due for the recheck
    // as soon as that wait ends.
    applyCheck(r, {false, false, "rate_limited", 5, true, 60'000}, policy, 1000);
    CHECK(classify(r, policy, 1000).state == ProxyState::Cooling);
    CHECK(r.cooldownUntil == 61'000 && r.due);
    // A live traffic failure with a shorter pause must not shorten that wait.
    applyTrafficFailure(r, 1, 500, 1001);
    CHECK(r.cooldownUntil == 61'000);
    CHECK(classify(r, policy, 60'999).state == ProxyState::Cooling);
    CHECK(classify(r, policy, 61'000).state != ProxyState::Cooling);
    // A later 429 with a longer wait extends it.
    applyCheck(r, {false, false, "rate_limited", 5, true, 120'000}, policy, 2000);
    CHECK(r.cooldownUntil == 122'000 && r.due);
    CHECK(classify(r, policy, 121'999).state == ProxyState::Cooling);
    // A 429 with no wait at all leaves normal scheduling in charge instead of spinning.
    ProxyRecord zero;
    zero.url = "http://10.0.0.5:80";
    applyCheck(zero, {false, false, "rate_limited", 5, true, 0}, policy, 1000);
    CHECK(!zero.due && classify(zero, policy, 1000).state != ProxyState::Cooling);
    // An existing longer cooldown still marks the proxy due for the recheck when it ends.
    ProxyRecord still;
    still.url = "http://10.0.0.6:80";
    still.cooldownUntil = 5000;
    applyCheck(still, {false, false, "rate_limited", 5, true, 0}, policy, 1000);
    CHECK(still.due && still.cooldownUntil == 5000);
}
} // namespace

int main() {
    publicAddressesPass();
    localAddressesAreDropped();
    badFormatIsRejected();
    loopbackNeedsTrustAndALiteralSourceAddress();
    allowedLoopbackEntryIsKept();
    aManualAddMayUseLocalAddresses();
    rateLimitCooldownIsNeverShortened();
    std::cout << "proxy_endpoint passed\n";
    return 0;
}
