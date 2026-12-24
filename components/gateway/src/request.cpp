#include "anydrip/gateway/request.hpp"

namespace anydrip {
void Request::clear() {
    if (easy)
        curl_easy_cleanup(std::exchange(easy, nullptr));
    curl_slist_free_all(std::exchange(fields, nullptr));
}

Request::~Request() {
    clear();
}

void Request::commit() {
    if (c->sent)
        return;
    c->sent = true;
    std::string h = "HTTP/1.1 " + std::to_string(code) +
                    " Response\r\nConnection: close\r\nX-AnyDrip-Id: " + id + "\r\n";
    auto drop = hop(response);
    for (auto &[k, v] : response)
        if (!drop.contains(lower(k)) && lower(k) != "x-anydrip-id")
            h += k + ": " + v + "\r\n";
    if (c->method != "HEAD" && code != 204 && code != 304)
        h += "Transfer-Encoding: chunked\r\n";
    else if (!header(response, "content-length").empty() && code != 204)
        h += "Content-Length: " + header(response, "content-length") + "\r\n";
    c->send(h + "\r\n");
    if (!held.empty()) {
        c->chunk(held);
        held.clear();
    }
}

std::size_t Request::onHeader(char *ptr, std::size_t, std::size_t n, void *user) {
    auto &r = *(Request *)user;
    std::string line = trim(std::string(ptr, n));
    if (line.starts_with("HTTP/")) {
        std::istringstream s(line);
        std::string protocol;
        s >> protocol >> r.code;
        r.response.clear();
        r.ready = false;
    } else if (line.empty() && r.code >= 200 && !r.ready) {
        r.ready = true;
        auto type = lower(header(r.response, "content-type"));
        r.sse = type.starts_with("text/event-stream");
        r.plain = type.find("json") != std::string::npos;
        auto enc = lower(header(r.response, "content-encoding"));
        r.raw = r.mode == "passthrough" || r.c->method == "HEAD" || r.code == 204 || r.code == 304 ||
                (!enc.empty() && enc != "identity");
        if (r.code >= 400)
            r.error = "http_" + std::to_string(r.code);
        else if (r.inference && !r.raw && r.code >= 200 && r.code < 300 && !r.plain && !r.sse)
            r.error = "content_type";
        if (r.raw || (r.mode == "adaptive" && !r.sse && !r.plain && r.error.empty()))
            r.commit();
    } else if (!r.ready) {
        auto p = line.find(':');
        if (p != std::string::npos)
            r.response.emplace_back(line.substr(0, p), trim(line.substr(p + 1)));
    }
    return n;
}

std::size_t Request::onData(char *ptr, std::size_t, std::size_t n, void *user) {
    auto &r = *(Request *)user;
    if (r.c->queued > 512 * 1024) {
        r.paused = true;
        return CURL_WRITEFUNC_PAUSE;
    }
    if (!r.ttfb)
        r.ttfb = now() - r.last;
    std::string_view part(ptr, n);
    if (!r.raw && r.sse && r.error.empty()) {
        try {
            r.events.feed(part);
        } catch (const J::exception &) {
            r.events.error = "invalid_sse";
        }
        r.error = r.events.error;
        if (!r.error.empty())
            return 0;
    }
    if (r.c->sent) {
        r.c->chunk(part);
        return n;
    }
    if (r.held.size() + n > r.cap) {
        r.error = "buffer_limit";
        return 0;
    }
    r.held += part;
    if (r.error.empty() && r.mode != "full") {
        if (r.sse && (r.events.meaningful || (r.events.valid && r.held.size() >= r.initial)))
            r.commit();
        else if (!r.sse && r.mode == "initial" && r.held.size() >= r.initial)
            r.commit();
    }
    return n;
}

} // namespace anydrip
