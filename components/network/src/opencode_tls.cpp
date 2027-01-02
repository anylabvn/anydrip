#include "anydrip/network/opencode_tls.hpp"
#include "anydrip/network/transport.hpp"
#include <asio/ssl.hpp>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509_vfy.h>
#include <openssl/x509v3.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <random>
#include <sstream>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#endif

namespace anydrip {
namespace {
using tcp = asio::ip::tcp;
using ssl_stream = asio::ssl::stream<tcp::socket>;
constexpr std::size_t headLimit = 64 * 1024;
constexpr std::size_t proxyHeadLimit = 16 * 1024;

std::string hostOf(const std::string &url) {
    const auto scheme = url.find("://");
    if (scheme == std::string::npos)
        return "";
    const auto start = scheme + 3;
    const auto end = url.find_first_of("/:?#", start);
    return lower(url.substr(start, end == std::string::npos ? std::string::npos : end - start));
}

struct Target {
    std::string host, port, path;
    bool tls = true, valid = false;
};

Target parseTarget(const std::string &url) {
    Target t;
    const auto scheme = url.find("://");
    if (scheme == std::string::npos)
        return t;
    const auto proto = lower(url.substr(0, scheme));
    if (proto != "https" && proto != "http")
        return t;
    t.tls = proto == "https";
    const auto start = scheme + 3;
    const auto slash = url.find_first_of("/?#", start);
    const auto authority = url.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
    t.path = slash == std::string::npos ? "/" : url[slash] == '/' ? url.substr(slash) : "/" + url.substr(slash);
    if (authority.empty() || authority.find('@') != std::string::npos)
        return t;
    const auto colon = authority.rfind(':');
    if (colon != std::string::npos && authority.find(':') == colon) {
        t.host = authority.substr(0, colon);
        t.port = authority.substr(colon + 1);
    } else {
        t.host = authority;
    }
    if (t.port.empty())
        t.port = t.tls ? "443" : "80";
    t.valid = !t.host.empty();
    return t;
}

std::string base64(const std::string &text) {
    std::string out(4 * ((text.size() + 2) / 3) + 1, '\0');
    const int n = EVP_EncodeBlock(reinterpret_cast<unsigned char *>(out.data()),
                                  reinterpret_cast<const unsigned char *>(text.data()), int(text.size()));
    out.resize(n > 0 ? std::size_t(n) : 0);
    return out;
}

enum class ProxyScheme { Http, Socks5 };

struct Proxy {
    ProxyScheme scheme = ProxyScheme::Http;
    std::string host, port, user, pass, auth;
    bool valid = false;
};

Proxy parseProxy(const std::string &proxy) {
    Proxy p;
    if (proxy.empty())
        return p;
    auto rest = proxy;
    if (const auto scheme = rest.find("://"); scheme != std::string::npos) {
        const auto proto = lower(rest.substr(0, scheme));
        if (proto == "socks5" || proto == "socks5h")
            p.scheme = ProxyScheme::Socks5;
        else if (proto != "http")
            return p;
        rest = rest.substr(scheme + 3);
    }
    if (const auto slash = rest.find('/'); slash != std::string::npos)
        rest = rest.substr(0, slash);
    std::string cred;
    if (const auto at = rest.rfind('@'); at != std::string::npos) {
        cred = rest.substr(0, at);
        rest = rest.substr(at + 1);
    }
    if (!cred.empty()) {
        const auto colon = cred.find(':');
        p.user = cred.substr(0, colon);
        p.pass = colon == std::string::npos ? "" : cred.substr(colon + 1);
        p.auth = base64(cred);
    }
    if (rest.starts_with("[")) {
        const auto close = rest.find(']');
        if (close == std::string::npos)
            return p;
        p.host = rest.substr(1, close - 1);
        p.port = close + 1 < rest.size() && rest[close + 1] == ':' ? rest.substr(close + 2) : "80";
    } else {
        const auto colon = rest.rfind(':');
        if (colon == std::string::npos) {
            p.host = rest;
            p.port = "80";
        } else {
            p.host = rest.substr(0, colon);
            p.port = rest.substr(colon + 1);
        }
    }
    p.valid = !p.host.empty() && !p.port.empty();
    return p;
}

bool parseHead(const std::string &text, int &status, Headers &headers) {
    headers.clear();
    std::istringstream in(text);
    std::string line;
    if (!std::getline(in, line))
        return false;
    if (!line.empty() && line.back() == '\r')
        line.pop_back();
    if (!line.starts_with("HTTP/"))
        return false;
    std::istringstream first(line);
    std::string protocol;
    first >> protocol >> status;
    if (status < 100 || status > 999)
        return false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.empty())
            break;
        if (const auto p = line.find(':'); p != std::string::npos)
            headers.emplace_back(line.substr(0, p), trim(line.substr(p + 1)));
    }
    return true;
}

std::string buildRequest(const Target &t, const std::string &method, const Headers &headers, const std::string &body) {
    std::string out;
    out.reserve(512 + body.size());
    out += method;
    out += ' ';
    out += t.path;
    out += " HTTP/1.1\r\nHost: ";
    out += t.host;
    if (!((t.tls && t.port == "443") || (!t.tls && t.port == "80"))) {
        out += ':';
        out += t.port;
    }
    out += "\r\n";
    for (const auto &[name, value] : headers) {
        const auto key = lower(name);
        if (key == "host" || key == "content-length" || key == "connection" || key == "transfer-encoding" ||
            key == "expect")
            continue;
        out += name;
        out += ": ";
        out += value;
        out += "\r\n";
    }
    if (!body.empty() || method == "POST" || method == "PUT" || method == "PATCH") {
        out += "Content-Length: ";
        out += std::to_string(body.size());
        out += "\r\n";
    }
    out += "Connection: close\r\n\r\n";
    out += body;
    return out;
}

// opencode.ai's free tier accepts only the Bun runtime's TLS fingerprint: its exact cipher list
// (without the renegotiation SCSV OpenSSL 3.2 and older add), groups, signature algorithms and
// extension set. OpenSSL 3.5 sends the renegotiation_info extension instead of the SCSV, so the
// cipher hash matches; the remaining extensions are enabled or disabled to match as well.
void loadTrust(SSL_CTX *h) {
    X509_STORE *store = SSL_CTX_get_cert_store(h);
    std::vector<std::string> candidates;
    for (const char *name : {"SSL_CERT_FILE", "CURL_CA_BUNDLE"})
        if (const char *value = std::getenv(name); value && *value)
            candidates.emplace_back(value);
#ifdef _WIN32
    char module[MAX_PATH]{};
    if (GetModuleFileNameA(nullptr, module, MAX_PATH) > 0) {
        std::string dir(module);
        if (const auto slash = dir.find_last_of("\\/"); slash != std::string::npos)
            dir.erase(slash + 1);
        candidates.push_back(dir + "cacert.pem");
        candidates.push_back(dir + "ca-bundle.crt");
    }
    for (const char *env : {"ProgramFiles", "ProgramFiles(x86)"}) {
        if (const char *base = std::getenv(env); base && *base) {
            candidates.emplace_back(std::string(base) + "/Git/mingw64/etc/ssl/certs/ca-bundle.crt");
            candidates.emplace_back(std::string(base) + "/Git/usr/ssl/certs/ca-bundle.crt");
        }
    }
    candidates.emplace_back("C:/msys64/etc/ssl/certs/ca-bundle.crt");
#endif
    for (const auto &path : candidates)
        if (X509_STORE_load_file(store, path.c_str()) == 1)
            return;
    SSL_CTX_set_default_verify_paths(h);
}

std::shared_ptr<asio::ssl::context> tlsContext() {
    static std::shared_ptr<asio::ssl::context> context = [] {
        auto c = std::make_shared<asio::ssl::context>(asio::ssl::context::tls_client);
        SSL_CTX *h = c->native_handle();
        SSL_CTX_set_min_proto_version(h, TLS1_2_VERSION);
        SSL_CTX_set_max_proto_version(h, TLS1_3_VERSION);
        SSL_CTX_set_security_level(h, 0);
        SSL_CTX_set_cipher_list(
            h,
            "ECDHE-ECDSA-AES128-GCM-SHA256:ECDHE-RSA-AES128-GCM-SHA256:ECDHE-ECDSA-AES256-GCM-SHA384:"
            "ECDHE-RSA-AES256-GCM-SHA384:ECDHE-ECDSA-CHACHA20-POLY1305:ECDHE-RSA-CHACHA20-POLY1305:"
            "ECDHE-ECDSA-AES128-SHA:ECDHE-RSA-AES128-SHA:ECDHE-ECDSA-AES256-SHA:ECDHE-RSA-AES256-SHA:"
            "AES128-GCM-SHA256:AES256-GCM-SHA384:AES128-SHA:AES256-SHA");
        SSL_CTX_set_ciphersuites(h, "TLS_AES_128_GCM_SHA256:TLS_AES_256_GCM_SHA384:TLS_CHACHA20_POLY1305_SHA256");
        SSL_CTX_set1_groups_list(h, "X25519:P-256:P-384");
        SSL_CTX_set1_sigalgs_list(
            h,
            "ecdsa_secp256r1_sha256:rsa_pss_rsae_sha256:rsa_pkcs1_sha256:ecdsa_secp384r1_sha384:"
            "rsa_pss_rsae_sha384:rsa_pkcs1_sha384:rsa_pss_rsae_sha512:rsa_pkcs1_sha512:rsa_pkcs1_sha1");
        int options = SSL_OP_NO_ENCRYPT_THEN_MAC | SSL_OP_IGNORE_UNEXPECTED_EOF;
#ifdef SSL_OP_NO_RX_CERTIFICATE_COMPRESSION
        options |= SSL_OP_NO_RX_CERTIFICATE_COMPRESSION;
#endif
        SSL_CTX_set_options(h, options);
        static const unsigned char alpn[] = {8, 'h', 't', 't', 'p', '/', '1', '.', '1'};
        SSL_CTX_set_alpn_protos(h, alpn, sizeof(alpn));
        SSL_CTX_set_tlsext_status_cb(h, +[](SSL *, void *) -> int { return 1; });
        SSL_CTX_enable_ct(h, SSL_CT_VALIDATION_PERMISSIVE);
        SSL_CTX_set_verify(h, SSL_VERIFY_PEER, nullptr);
        loadTrust(h);
        return c;
    }();
    return context;
}
} // namespace

bool opencodeHostUrl(const std::string &url) {
    const auto host = hostOf(url);
    return host == "opencode.ai" || host.ends_with(".opencode.ai");
}

struct OpencodeExchange::State : std::enable_shared_from_this<OpencodeExchange::State> {
    asio::io_context &io;
    Callbacks cb;
    asio::steady_timer deadline, connectDeadline;
    tcp::resolver resolver;
    std::shared_ptr<asio::ssl::context> ctx;
    std::unique_ptr<ssl_stream> stream;
    Target target;
    Proxy proxy;
    bool proxyGiven = false;
    std::string method, body, request;
    long timeoutMs = 0, connectMs = 0;
    int connectStatus = 0;
    bool cancelled = false, finished = false, paused = false, reading = false;
    bool established = false, headDone = false, chunked = false, hasLength = false, noBody = false;
    std::size_t contentLength = 0, bodySeen = 0;
    std::string raw, head, proxyHead;
    enum class Chunk { Size, Data, Crlf, Trailer, Done } chunk = Chunk::Size;
    std::size_t chunkRemaining = 0;
    std::array<char, 16384> buf{};

    State(asio::io_context &context, Callbacks callbacks)
        : io(context), cb(std::move(callbacks)), deadline(context), connectDeadline(context), resolver(context) {}

    void armTimers() {
        auto self = shared_from_this();
        deadline.expires_after(std::chrono::milliseconds(std::max<long>(1, timeoutMs)));
        deadline.async_wait([self](const asio::error_code &ec) {
            if (!ec && !self->finished && !self->cancelled)
                self->finish(CURLE_OPERATION_TIMEDOUT);
        });
        connectDeadline.expires_after(std::chrono::milliseconds(std::max<long>(1, connectMs)));
        connectDeadline.async_wait([self](const asio::error_code &ec) {
            if (!ec && !self->finished && !self->cancelled)
                self->finish(CURLE_OPERATION_TIMEDOUT);
        });
    }

    void closeSocket() {
        if (!stream)
            return;
        asio::error_code ec;
        stream->next_layer().shutdown(tcp::socket::shutdown_both, ec);
        stream->next_layer().close(ec);
    }

    void finish(CURLcode code) {
        if (finished)
            return;
        finished = true;
        asio::error_code ec;
        deadline.cancel();
        connectDeadline.cancel();
        resolver.cancel();
        closeSocket();
        auto self = shared_from_this();
        asio::post(io, [self, code] {
            if (!self->cancelled && self->cb.done)
                self->cb.done(code);
        });
    }

    void cancel() {
        if (cancelled)
            return;
        cancelled = true;
        finished = true;
        asio::error_code ec;
        deadline.cancel();
        connectDeadline.cancel();
        resolver.cancel();
        closeSocket();
    }

    void begin() {
        if (!target.valid)
            return finish(CURLE_URL_MALFORMAT);
        if (proxyGiven && !proxy.valid)
            return finish(CURLE_PROXY);
        auto self = shared_from_this();
        const bool viaProxy = proxyGiven;
        const auto host = viaProxy ? proxy.host : target.host;
        const auto port = viaProxy ? proxy.port : target.port;
        resolver.async_resolve(host, port, [self, viaProxy](const asio::error_code &ec, tcp::resolver::results_type results) {
            if (self->finished || self->cancelled)
                return;
            if (ec)
                return self->finish(viaProxy ? CURLE_COULDNT_RESOLVE_PROXY : CURLE_COULDNT_RESOLVE_HOST);
            asio::async_connect(self->stream->next_layer(), results,
                                [self, viaProxy](const asio::error_code &failed, const tcp::endpoint &) {
                                    if (self->finished || self->cancelled)
                                        return;
                                    if (failed)
                                        return self->finish(CURLE_COULDNT_CONNECT);
                                    if (viaProxy)
                                        self->proxyHandshake();
                                    else
                                        self->handshake();
                                });
        });
    }

    void readPlain(std::size_t n, std::function<void(bool, std::string)> done) {
        auto self = shared_from_this();
        auto out = std::make_shared<std::string>(n, '\0');
        asio::async_read(stream->next_layer(), asio::buffer(out->data(), n),
                         [self, out, done = std::move(done)](const asio::error_code &ec, std::size_t) {
                             if (self->finished || self->cancelled)
                                 return;
                             done(!ec, std::move(*out));
                         });
    }

    void proxyHandshake() {
        if (proxy.scheme == ProxyScheme::Socks5)
            return socks5Greeting();
        auto self = shared_from_this();
        auto req = std::make_shared<std::string>("CONNECT " + target.host + ":" + target.port + " HTTP/1.1\r\nHost: " +
                                                 target.host + ":" + target.port + "\r\n");
        if (!proxy.auth.empty())
            *req += "Proxy-Authorization: Basic " + proxy.auth + "\r\n";
        *req += "\r\n";
        asio::async_write(stream->next_layer(), asio::buffer(*req),
                          [self, req](const asio::error_code &ec, std::size_t) {
                              if (self->finished || self->cancelled)
                                  return;
                              if (ec)
                                  return self->finish(CURLE_COULDNT_CONNECT);
                              self->readProxyReply();
                          });
    }

    void readProxyReply() {
        auto self = shared_from_this();
        stream->next_layer().async_read_some(asio::buffer(buf), [self](const asio::error_code &ec, std::size_t n) {
            if (self->finished || self->cancelled)
                return;
            if (ec)
                return self->finish(CURLE_COULDNT_CONNECT);
            self->proxyHead.append(self->buf.data(), n);
            const auto end = self->proxyHead.find("\r\n\r\n");
            if (end == std::string::npos) {
                if (self->proxyHead.size() > proxyHeadLimit)
                    return self->finish(CURLE_COULDNT_CONNECT);
                return self->readProxyReply();
            }
            int status = 0;
            Headers ignored;
            if (!parseHead(self->proxyHead.substr(0, end + 4), status, ignored))
                return self->finish(CURLE_COULDNT_CONNECT);
            self->connectStatus = status;
            if (status != 200)
                return self->finish(CURLE_OK); // the proxy refused the tunnel; the relay fails over
            self->handshake();
        });
    }

    void socks5Greeting() {
        auto self = shared_from_this();
        auto greet = std::make_shared<std::string>(proxy.user.empty() ? std::string("\x05\x01\x00", 3)
                                                                      : std::string("\x05\x02\x00\x02", 4));
        asio::async_write(stream->next_layer(), asio::buffer(*greet),
                          [self, greet](const asio::error_code &ec, std::size_t) {
                              if (self->finished || self->cancelled)
                                  return;
                              if (ec)
                                  return self->finish(CURLE_PROXY);
                              self->readPlain(2, [self](bool ok, std::string reply) {
                                  if (self->finished || self->cancelled)
                                      return;
                                  if (!ok || reply.size() < 2 || reply[0] != 5)
                                      return self->finish(CURLE_PROXY);
                                  if (reply[1] == 0)
                                      return self->socks5Connect();
                                  if (reply[1] == 2 && !self->proxy.user.empty())
                                      return self->socks5Auth();
                                  self->finish(CURLE_PROXY);
                              });
                          });
    }

    void socks5Auth() {
        auto self = shared_from_this();
        if (proxy.user.size() > 255 || proxy.pass.size() > 255)
            return finish(CURLE_PROXY);
        auto auth = std::make_shared<std::string>();
        auth->push_back(1);
        auth->push_back(char(proxy.user.size()));
        *auth += proxy.user;
        auth->push_back(char(proxy.pass.size()));
        *auth += proxy.pass;
        asio::async_write(stream->next_layer(), asio::buffer(*auth),
                          [self, auth](const asio::error_code &ec, std::size_t) {
                              if (self->finished || self->cancelled)
                                  return;
                              if (ec)
                                  return self->finish(CURLE_PROXY);
                              self->readPlain(2, [self](bool ok, std::string reply) {
                                  if (self->finished || self->cancelled)
                                      return;
                                  if (!ok || reply.size() < 2 || reply[1] != 0)
                                      return self->finish(CURLE_PROXY);
                                  self->socks5Connect();
                              });
                          });
    }

    void socks5Connect() {
        auto self = shared_from_this();
        if (target.host.size() > 255)
            return finish(CURLE_PROXY);
        auto req = std::make_shared<std::string>();
        req->push_back(5);
        req->push_back(1);
        req->push_back(0);
        req->push_back(3);
        req->push_back(char(target.host.size()));
        *req += target.host;
        const auto port = std::atoi(target.port.c_str());
        req->push_back(char((port >> 8) & 0xff));
        req->push_back(char(port & 0xff));
        asio::async_write(stream->next_layer(), asio::buffer(*req),
                          [self, req](const asio::error_code &ec, std::size_t) {
                              if (self->finished || self->cancelled)
                                  return;
                              if (ec)
                                  return self->finish(CURLE_PROXY);
                              self->readPlain(4, [self](bool ok, std::string reply) {
                                  if (self->finished || self->cancelled)
                                      return;
                                  if (!ok || reply.size() < 4 || reply[0] != 5)
                                      return self->finish(CURLE_PROXY);
                                  if (reply[1] != 0)
                                      return self->finish(CURLE_PROXY);
                                  const auto skip = [self](std::size_t n) {
                                      self->readPlain(n, [self](bool ok2, std::string) {
                                          if (self->finished || self->cancelled)
                                              return;
                                          ok2 ? self->handshake() : self->finish(CURLE_PROXY);
                                      });
                                  };
                                  if (reply[3] == 1)
                                      return skip(6);
                                  if (reply[3] == 4)
                                      return skip(18);
                                  if (reply[3] == 3) {
                                      return self->readPlain(1, [self, skip](bool ok2, std::string len) {
                                          if (self->finished || self->cancelled)
                                              return;
                                          if (!ok2 || len.empty())
                                              return self->finish(CURLE_PROXY);
                                          skip(std::size_t(static_cast<unsigned char>(len[0])) + 2);
                                      });
                                  }
                                  self->finish(CURLE_PROXY);
                              });
                          });
    }

    void handshake() {
        auto self = shared_from_this();
        if (!target.tls) {
            connectDeadline.cancel();
            established = true;
            if (cb.established)
                cb.established();
            return sendRequest();
        }
        SSL_set_tlsext_host_name(stream->native_handle(), target.host.c_str());
        stream->async_handshake(asio::ssl::stream_base::client, [self](const asio::error_code &ec) {
            if (self->finished || self->cancelled)
                return;
            if (ec) {
                const auto verify = SSL_get_verify_result(self->stream->native_handle());
                return self->finish(verify != X509_V_OK ? CURLE_PEER_FAILED_VERIFICATION : CURLE_SSL_CONNECT_ERROR);
            }
            self->connectDeadline.cancel();
            self->established = true;
            if (self->cb.established)
                self->cb.established();
            self->sendRequest();
        });
    }

    void sendRequest() {
        auto self = shared_from_this();
        auto done = [self](const asio::error_code &ec, std::size_t) {
            if (self->finished || self->cancelled)
                return;
            if (ec)
                return self->finish(CURLE_SEND_ERROR);
            self->readSome();
        };
        if (target.tls)
            asio::async_write(*stream, asio::buffer(request), std::move(done));
        else
            asio::async_write(stream->next_layer(), asio::buffer(request), std::move(done));
    }

    void readSome() {
        if (finished || cancelled || paused || reading)
            return;
        reading = true;
        auto self = shared_from_this();
        auto done = [self](const asio::error_code &ec, std::size_t n) {
            self->reading = false;
            if (self->finished || self->cancelled)
                return;
            if (ec) {
                if (ec == asio::error::eof || ec == asio::ssl::error::stream_truncated) {
                    if (!self->headDone)
                        return self->finish(CURLE_GOT_NOTHING);
                    if (self->chunked)
                        return self->finish(CURLE_PARTIAL_FILE);
                    if (self->hasLength && self->bodySeen < self->contentLength)
                        return self->finish(CURLE_PARTIAL_FILE);
                    return self->finish(CURLE_OK);
                }
                if (ec == asio::error::operation_aborted)
                    return;
                return self->finish(CURLE_RECV_ERROR);
            }
            self->raw.append(self->buf.data(), n);
            self->process();
            if (!self->finished && !self->cancelled && !self->paused)
                self->readSome();
        };
        if (target.tls)
            stream->async_read_some(asio::buffer(buf), std::move(done));
        else
            stream->next_layer().async_read_some(asio::buffer(buf), std::move(done));
    }

    void process() {
        if (finished || cancelled)
            return;
        if (!headDone) {
            head.append(raw);
            raw.clear();
            for (;;) {
                const auto end = head.find("\r\n\r\n");
                if (end == std::string::npos) {
                    if (head.size() > headLimit)
                        return finish(CURLE_RECV_ERROR);
                    return;
                }
                int status = 0;
                Headers hs;
                if (!parseHead(head.substr(0, end + 4), status, hs))
                    return finish(CURLE_RECV_ERROR);
                const auto rest = head.substr(end + 4);
                if (status >= 100 && status < 200 && status != 101) {
                    head = rest;
                    continue;
                }
                head.clear();
                headDone = true;
                raw = rest;
                chunked = lower(header(hs, "transfer-encoding")).find("chunked") != std::string::npos;
                const auto length = header(hs, "content-length");
                hasLength = !chunked && !length.empty();
                if (hasLength) {
                    char *endp = nullptr;
                    const auto parsed = std::strtoull(length.c_str(), &endp, 10);
                    if (!endp || *endp != '\0' || length.empty() || length[0] == '-')
                        return finish(CURLE_RECV_ERROR);
                    contentLength = std::size_t(parsed);
                }
                noBody = method == "HEAD" || status == 204 || status == 304;
                if (cb.head)
                    cb.head(status, hs);
                if (finished || cancelled)
                    return;
                if (noBody)
                    return finish(CURLE_OK);
                break;
            }
        }
        processBody();
    }

    void processBody() {
        if (chunked)
            return processChunked();
        while (!raw.empty() && !paused && !finished && !cancelled) {
            if (hasLength && bodySeen >= contentLength)
                return finish(CURLE_OK);
            std::size_t n = raw.size();
            if (hasLength)
                n = std::min(n, contentLength - bodySeen);
            const auto flow = cb.data ? cb.data(std::string_view(raw).substr(0, n)) : DataFlow::Ok;
            if (flow == DataFlow::Abort)
                return finish(CURLE_WRITE_ERROR);
            if (flow == DataFlow::Pause) {
                paused = true;
                return;
            }
            raw.erase(0, n);
            bodySeen += n;
        }
        if (hasLength && bodySeen >= contentLength)
            return finish(CURLE_OK);
    }

    void processChunked() {
        while (!finished && !cancelled && !paused) {
            if (chunk == Chunk::Size) {
                const auto pos = raw.find("\r\n");
                if (pos == std::string::npos) {
                    if (raw.size() > 4096)
                        return finish(CURLE_RECV_ERROR);
                    return;
                }
                auto line = raw.substr(0, pos);
                raw.erase(0, pos + 2);
                if (const auto semi = line.find(';'); semi != std::string::npos)
                    line = line.substr(0, semi);
                line = trim(line);
                if (line.empty() || line[0] == '-')
                    return finish(CURLE_RECV_ERROR);
                char *end = nullptr;
                const auto size = std::strtoull(line.c_str(), &end, 16);
                if (!end || *end != '\0')
                    return finish(CURLE_RECV_ERROR);
                if (size == 0) {
                    chunk = Chunk::Trailer;
                    continue;
                }
                chunkRemaining = std::size_t(size);
                chunk = Chunk::Data;
            } else if (chunk == Chunk::Data) {
                if (raw.empty())
                    return;
                const std::size_t n = std::min(chunkRemaining, raw.size());
                const auto flow = cb.data ? cb.data(std::string_view(raw).substr(0, n)) : DataFlow::Ok;
                if (flow == DataFlow::Abort)
                    return finish(CURLE_WRITE_ERROR);
                if (flow == DataFlow::Pause) {
                    paused = true;
                    return;
                }
                raw.erase(0, n);
                chunkRemaining -= n;
                if (chunkRemaining == 0)
                    chunk = Chunk::Crlf;
            } else if (chunk == Chunk::Crlf) {
                if (raw.size() < 2)
                    return;
                if (raw[0] != '\r' || raw[1] != '\n')
                    return finish(CURLE_RECV_ERROR);
                raw.erase(0, 2);
                chunk = Chunk::Size;
            } else if (chunk == Chunk::Trailer) {
                const auto pos = raw.find("\r\n");
                if (pos == std::string::npos) {
                    if (raw.size() > headLimit)
                        return finish(CURLE_RECV_ERROR);
                    return;
                }
                const auto line = raw.substr(0, pos);
                raw.erase(0, pos + 2);
                if (line.empty()) {
                    chunk = Chunk::Done;
                    return finish(CURLE_OK);
                }
            } else {
                return finish(CURLE_OK);
            }
        }
    }

    void resume() {
        if (!paused || finished || cancelled)
            return;
        paused = false;
        process();
        if (!finished && !cancelled && !paused)
            readSome();
    }
};

OpencodeExchange::OpencodeExchange(asio::io_context &io, Callbacks callbacks)
    : state(std::make_shared<State>(io, std::move(callbacks))) {}

OpencodeExchange::~OpencodeExchange() {
    if (state && !state->finished)
        state->cancel();
}

void OpencodeExchange::start(const std::string &url, const std::string &method, const Headers &headers,
                             const std::string &body, const std::string &proxy, long timeoutMs, long connectMs) {
    auto s = state;
    s->target = parseTarget(url);
    s->method = method;
    s->body = body;
    s->timeoutMs = timeoutMs;
    s->connectMs = connectMs;
    s->proxy = parseProxy(proxy);
    s->proxyGiven = !proxy.empty();
    s->request = buildRequest(s->target, method, headers, body);
    s->ctx = tlsContext();
    s->stream = std::make_unique<ssl_stream>(s->io, *s->ctx);
    s->armTimers();
    s->begin();
}

void OpencodeExchange::pause() {
    if (state)
        state->paused = true;
}

void OpencodeExchange::resume() {
    if (state)
        state->resume();
}

void OpencodeExchange::cancel() {
    if (state)
        state->cancel();
}

int OpencodeExchange::connectCode() const { return state ? state->connectStatus : 0; }

// The free tier refuses a session id that is not built the way the OpenCode client builds it
// (a 12-hex complemented-millisecond prefix and a 14-character base62 tail), so this mirrors that
// generator: the prefix is ~(timestamp_ms * 4096 + counter) in its low 48 bits, the counter is
// 12 bits and rolls the timestamp over instead of spilling into it, and the tail is random.
std::string opencodeSessionId() {
    static constexpr char hex[] = "0123456789abcdef";
    static constexpr char b62[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    static std::mutex lock;
    static std::uint64_t lastTime = 0, counter = 0;
    const std::uint64_t stamp = std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                  std::chrono::system_clock::now().time_since_epoch())
                                                  .count());
    std::uint64_t value = 0;
    {
        std::lock_guard guard(lock);
        if (stamp > lastTime) {
            lastTime = stamp;
            counter = 0;
        }
        if (counter == 0xfff) {
            ++lastTime;
            counter = 0;
        }
        ++counter;
        value = ~(lastTime * 0x1000ull + counter) & ((1ull << 48) - 1);
    }
    std::string out = "ses_";
    for (int i = 11; i >= 0; --i)
        out.push_back(hex[(value >> (4 * i)) & 0xf]);
    thread_local std::mt19937_64 gen([] {
        static std::atomic<std::uint64_t> seeds{0};
        std::random_device rd;
        return (std::uint64_t(rd()) << 32) ^ rd() ^
               std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count()) ^
               (seeds.fetch_add(1, std::memory_order_relaxed) * 0x9e3779b97f4a7c15ull);
    }());
    std::uniform_int_distribution<int> pick(0, 61);
    for (int i = 0; i < 14; ++i)
        out.push_back(b62[pick(gen)]);
    return out;
}

Headers opencodeHeaders(const std::string &session, const std::string &userAgent) {
    return {{"Authorization", "Bearer public"},
            {"x-opencode-client", "cli"},
            {"x-opencode-project", "global"},
            {"x-opencode-session", session},
            {"x-opencode-session-id", session},
            {"x-session-affinity", session},
            {"x-session-id", session},
            {"Accept", "text/event-stream"},
            {"User-Agent", userAgent}};
}

bool opencodeFreshSession(Headers &headers) {
    const auto session = opencodeSessionId();
    bool replaced = false;
    for (auto &[name, value] : headers) {
        if (equalsLower(name, "x-opencode-session") || equalsLower(name, "x-opencode-session-id") ||
            equalsLower(name, "x-session-affinity") || equalsLower(name, "x-session-id")) {
            value = session;
            replaced = true;
        }
    }
    return replaced;
}

Result opencodeProbe(const std::string &userAgent, const std::function<Result(const Headers &)> &send) {
    auto attempt = [&] { return send(opencodeHeaders(opencodeSessionId(), userAgent)); };
    Result result = attempt();
    if (result.status == 429) {
        const Tick firstRetryAfter = result.retryAfterMs;
        result = attempt();
        if (result.status == 429)
            result.retryAfterMs = std::max(firstRetryAfter, result.retryAfterMs);
    }
    return result;
}

Result opencodeFetch(const std::string &url, int timeoutMs, const std::string &proxy, const std::string &verb,
                     const std::string &body, const std::vector<std::pair<std::string, std::string>> &headers) {
    Result r;
    r.cap = 16 * 1024;
    asio::io_context io;
    const Tick t = now();
    auto ex = std::make_shared<OpencodeExchange>(
        io, OpencodeExchange::Callbacks{
                .head =
                    [&r](int status, const Headers &hs) {
                        r.status = status;
                        for (const auto &[name, value] : hs) {
                            auto line = name + ": " + value + "\r\n";
                            Result::header(line.data(), 1, line.size(), &r);
                        }
                    },
                .data =
                    [&r](std::string_view part) -> DataFlow {
                        if (r.data.size() + part.size() > r.cap) {
                            r.error = "limit";
                            return DataFlow::Abort;
                        }
                        r.data.append(part);
                        return DataFlow::Ok;
                    },
                .done =
                    [&r](CURLcode code) {
                        if (r.error.empty())
                            r.error = netError(code);
                        if (r.error.empty() && (r.status < 200 || r.status >= 300))
                            r.error = "http_" + std::to_string(r.status);
                    },
                .established = {},
            });
    auto all = headers;
    if (!body.empty() && std::none_of(all.begin(), all.end(), [](const auto &h) { return lower(h.first) == "content-type"; }))
        all.emplace_back("Content-Type", "application/json");
    ex->start(url, verb, all, body, proxy, timeoutMs, timeoutMs);
    io.run();
    if (r.status == 0 && ex->connectCode() > 0) {
        r.status = ex->connectCode();
        if (r.error == "http_0")
            r.error = "http_" + std::to_string(r.status);
    }
    r.ms = now() - t;
    return r;
}
} // namespace anydrip
