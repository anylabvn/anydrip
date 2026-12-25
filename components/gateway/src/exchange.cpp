#include "exchange.hpp"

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
        x.ready = true;
        const auto type = lower(header(x.response, "content-type"));
        x.sse = type.starts_with("text/event-stream");
        x.plain = type.find("json") != std::string::npos;
        const auto encoding = lower(header(x.response, "content-encoding"));
        x.raw = x.policy.mode == StreamMode::Passthrough || x.client->method == "HEAD" || x.code == 204 ||
                x.code == 304 || (!encoding.empty() && encoding != "identity");
        if (x.code >= 400)
            x.error = "http_" + std::to_string(x.code);
        else if (x.policy.inference && !x.raw && x.code >= 200 && x.code < 300 && !x.plain && !x.sse)
            x.error = "content_type";
        if (x.raw || (x.policy.mode == StreamMode::Adaptive && !x.sse && !x.plain && x.error.empty()))
            x.commit();
    } else if (!x.ready) {
        if (const auto p = line.find(':'); p != std::string::npos)
            x.response.emplace_back(line.substr(0, p), trim(line.substr(p + 1)));
    }
    return n;
}

std::size_t onData(char *data, std::size_t, std::size_t n, void *user) {
    auto &x = *static_cast<Exchange *>(user);
    if (x.client->queued > x.policy.backlog) {
        x.paused = true;
        return CURL_WRITEFUNC_PAUSE;
    }
    if (!x.ttfb)
        x.ttfb = now() - x.sentAt;
    const std::string_view part(data, n);
    if (!x.raw && x.sse && x.error.empty()) {
        try {
            x.events->feed(part);
        } catch (const J::exception &) {
            x.events->error = "invalid_sse";
        }
        x.error = x.events->error;
        if (!x.error.empty())
            return 0;
    }
    if (x.client->sent) {
        x.client->chunk(part);
        return n;
    }
    if (x.held.size() + n > x.policy.cap) {
        x.error = "buffer_limit";
        return 0;
    }
    x.held += part;
    if (x.error.empty() && x.policy.mode != StreamMode::Full) {
        if (x.sse && (x.events->meaningful || (x.events->valid && x.held.size() >= x.policy.initial)))
            x.commit();
        else if (!x.sse && x.policy.mode == StreamMode::Initial && x.held.size() >= x.policy.initial)
            x.commit();
    }
    return n;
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

CURL *Exchange::prepare(const std::string &url, long timeoutMs, long connectMs) {
    release();
    response.clear();
    held.clear();
    error.clear();
    events.emplace(policy.eventLimit);
    code = 0;
    ttfb = 0;
    ready = raw = sse = plain = paused = established = false;
    sentAt = now();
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
    return loop.add(easy, std::move(done));
}

void Exchange::stop(CurlLoop &loop) {
    if (easy)
        loop.remove(easy);
    release();
}

void Exchange::resume() {
    // Resume well below the pause mark so a slow reader does not toggle the transfer per chunk.
    if (paused && easy && client->queued < policy.backlog / 4) {
        paused = false;
        curl_easy_pause(easy, CURLPAUSE_CONT);
    }
}

void Exchange::commit() {
    if (client->sent)
        return;
    client->sent = true;
    std::string head = "HTTP/1.1 " + std::to_string(code) +
                       " Response\r\nConnection: close\r\nX-AnyDrip-Id: " + id + "\r\n";
    const auto drop = hop(response);
    for (const auto &[name, value] : response) {
        const auto key = lower(name);
        if (!drop.contains(key) && key != "x-anydrip-id" &&
            !(policy.dropCookies && (key == "set-cookie" || key == "set-cookie2")))
            head += name + ": " + value + "\r\n";
    }
    if (client->method != "HEAD" && code != 204 && code != 304)
        head += "Transfer-Encoding: chunked\r\n";
    else if (!header(response, "content-length").empty() && code != 204)
        head += "Content-Length: " + header(response, "content-length") + "\r\n";
    client->send(head + "\r\n");
    if (!held.empty()) {
        client->chunk(held);
        held.clear();
    }
}
} // namespace anydrip
