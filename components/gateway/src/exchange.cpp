#include "exchange.hpp"
#include "shared.hpp"

namespace anydrip {
namespace {
std::size_t onHeader(char *data, std::size_t, std::size_t n, void *user) {
    auto &x = *static_cast<Exchange *>(user);
    const auto line = trim(std::string(data, n));
    if (line.starts_with("HTTP/")) {
        std::istringstream s(line);
        std::string protocol;
        s >> protocol >> x.code;
        x.response.clear();
        x.ready = false;
    } else if (line.empty() && x.code >= 200 && !x.ready) {
        x.onResponseHead(x.code, x.response);
    } else if (!x.ready) {
        if (const auto p = line.find(':'); p != std::string::npos)
            x.response.emplace_back(line.substr(0, p), trim(line.substr(p + 1)));
    }
    return n;
}

std::size_t onData(char *data, std::size_t, std::size_t n, void *user) {
    auto &x = *static_cast<Exchange *>(user);
    switch (x.feedData(std::string_view(data, n))) {
    case DataFlow::Ok:
        return n;
    case DataFlow::Pause:
        return CURL_WRITEFUNC_PAUSE;
    case DataFlow::Abort:
        return 0;
    }
    return 0;
}

int onRequestReady(void *user, char *, char *, int, int) {
    // After connection, proxy and origin TLS setup (also on reuse), just before the request is sent.
    static_cast<Exchange *>(user)->established = true;
    return CURL_PREREQFUNC_OK;
}
} // namespace

void Exchange::release() {
    if (easy)
        curl_easy_cleanup(std::exchange(easy, nullptr));
    curl_slist_free_all(std::exchange(fields, nullptr));
}

CURL *Exchange::prepare(const std::string &url, long timeoutMs, long connectMs, const std::string &proxy,
                        bool shielded) {
    curl_slist_free_all(std::exchange(fields, nullptr));
    response.clear();
    held.clear();
    error.clear();
    events.emplace(policy.eventLimit);
    code = 0;
    ttfb = 0;
    ready = raw = sse = plain = paused = established = attached = false;
    sentAt = now();
    if (easy)
        curl_easy_reset(easy);
    else
        easy = curl_easy_init();
    require(easy != nullptr, "Cannot create transfer");
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_PATH_AS_IS, 1L);
    curl_easy_setopt(easy, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1);
    curl_easy_setopt(easy, CURLOPT_TIMEOUT_MS, std::max(1L, timeoutMs));
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT_MS, std::max(1L, connectMs));
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_HEADERFUNCTION, onHeader);
    curl_easy_setopt(easy, CURLOPT_HEADERDATA, this);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(easy, CURLOPT_PREREQFUNCTION, onRequestReady);
    curl_easy_setopt(easy, CURLOPT_PREREQDATA, this);
    curl_easy_setopt(easy, CURLOPT_CUSTOMREQUEST, client->method.c_str());
    if (client->method == "HEAD")
        curl_easy_setopt(easy, CURLOPT_NOBODY, 1L);
    else if (!client->body.empty() || client->method == "POST" || client->method == "PUT" ||
             client->method == "PATCH") {
        curl_easy_setopt(easy, CURLOPT_POSTFIELDS, client->body.c_str());
        curl_easy_setopt(easy, CURLOPT_POSTFIELDSIZE, long(client->body.size()));
    }
    // An empty value disables environment proxies; an explicit one ignores NO_PROXY.
    curl_easy_setopt(easy, CURLOPT_PROXY, proxy.c_str());
    curl_easy_setopt(easy, CURLOPT_NOPROXY, "");
    if (shielded) {
        // The loopback relay only speaks CONNECT, including for a plain HTTP origin.
        curl_easy_setopt(easy, CURLOPT_HTTPPROXYTUNNEL, 1L);
        // Its authentication is per request: a cached connection would keep the route reserved.
        curl_easy_setopt(easy, CURLOPT_FORBID_REUSE, 1L);
    }
    curl_easy_setopt(easy, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    curl_easy_setopt(easy, CURLOPT_HEADEROPT, CURLHEADER_SEPARATE);
    return easy;
}

void Exchange::addHeader(const std::string &name, const std::string &value) {
    fields = curl_slist_append(fields, (name + (value.empty() ? std::string(";") : ": " + value)).c_str());
}

void Exchange::removeHeader(const std::string &name) {
    fields = curl_slist_append(fields, (name + ":").c_str());
}

bool Exchange::start(CurlLoop &loop, CurlLoop::Done done) {
    curl_easy_setopt(easy, CURLOPT_HTTPHEADER, fields);
    if (const auto shared = loop.share())
        curl_easy_setopt(easy, CURLOPT_SHARE, shared);
    attached = loop.add(easy, std::move(done));
    return attached;
}

void Exchange::stop(CurlLoop &loop) {
    if (easy && std::exchange(attached, false))
        loop.remove(easy);
    curl_slist_free_all(std::exchange(fields, nullptr));
}

void Exchange::resume() {
    // Resume well below the pause mark so a slow reader does not toggle the transfer per chunk.
    if (!paused)
        return;
    if (easy && client->queued < policy.backlog / 4) {
        paused = false;
        curl_easy_pause(easy, CURLPAUSE_CONT);
    }
}

void Exchange::onResponseHead(int status, const Headers &headers) {
    code = status;
    response = headers;
    ready = true;
    const auto type = lower(header(response, "content-type"));
    sse = type.starts_with("text/event-stream");
    plain = type.find("json") != std::string::npos;
    const auto encoding = lower(header(response, "content-encoding"));
    raw = policy.mode == StreamMode::Passthrough || client->method == "HEAD" || code == 204 || code == 304 ||
          (!encoding.empty() && encoding != "identity");
    if (code >= 400)
        error = "http_" + std::to_string(code);
    else if (policy.inference && !raw && code >= 200 && code < 300 && !plain && !sse)
        error = "content_type";
    if (policy.holdRefusal && !client->sent && refusalStatus(code))
        raw = false; // keep the refusal uncommitted so the relay can try the next candidate
    if (raw || (policy.mode == StreamMode::Adaptive && !sse && !plain && error.empty())) {
        if (!policy.holdHead)
            commit();
    }
}

DataFlow Exchange::feedData(std::string_view part) {
    if (client->queued > policy.backlog) {
        paused = true;
        return DataFlow::Pause;
    }
    if (!ttfb)
        ttfb = now() - sentAt;
    if (!raw && sse && error.empty()) {
        try {
            events->feed(part);
        } catch (const J::exception &) {
            events->error = "invalid_sse";
        }
        error = events->error;
        if (!error.empty())
            return DataFlow::Abort;
    }
    if (client->sent) {
        client->chunk(part);
        return DataFlow::Ok;
    }
    if (held.size() + part.size() > policy.cap) {
        error = "buffer_limit";
        return DataFlow::Abort;
    }
    held.append(part);
    if (policy.holdHead && raw && !held.empty())
        commit();
    if (error.empty() && policy.mode != StreamMode::Full) {
        if (sse && (events->meaningful || (events->valid && held.size() >= policy.initial)))
            commit();
        else if (!sse && policy.mode == StreamMode::Initial && held.size() >= policy.initial)
            commit();
    }
    return DataFlow::Ok;
}

void Exchange::commit(bool end) {
    if (client->sent)
        return;
    client->sent = true;
    const bool chunked = client->method != "HEAD" && code != 204 && code != 304;
    std::string out;
    out.reserve(256 + held.size() + 16);
    out += "HTTP/1.1 ";
    out += std::to_string(code);
    out += " Response\r\nConnection: close\r\nX-AnyDrip-Id: ";
    out += id;
    out += "\r\n";
    const auto drop = hop(response);
    for (const auto &[name, value] : response) {
        if (!drop.contains(name) && !equalsLower(name, "x-anydrip-id") &&
            !(policy.dropCookies && (equalsLower(name, "set-cookie") || equalsLower(name, "set-cookie2")))) {
            out += name;
            out += ": ";
            out += value;
            out += "\r\n";
        }
    }
    if (chunked) {
        out += "Transfer-Encoding: chunked\r\n";
    } else if (const auto length = header(response, "content-length"); !length.empty() && code != 204) {
        out += "Content-Length: ";
        out += length;
        out += "\r\n";
    }
    out += "\r\n";
    if (chunked) {
        if (!held.empty()) {
            char size[24];
            const auto result = std::to_chars(size, size + sizeof(size), held.size(), 16);
            out.append(size, result.ptr);
            out += "\r\n";
            out += held;
            out += "\r\n";
        }
        if (end)
            out += "0\r\n\r\n";
    } else if (!held.empty()) {
        out += held;
    }
    held.clear();
    client->send(std::move(out));
    // Once the answer is committed the held buffer never grows again; return the unused part of
    // the reservation so long streams do not keep a full response buffer charged to the budget.
    if (budget && budgetReserved > 0) {
        const Tick needed = Tick(client->body.size() + held.capacity());
        if (needed < budgetReserved) {
            budget->reserved -= budgetReserved - needed;
            budgetReserved = needed;
        }
    }
}
} // namespace anydrip
