#include "anydrip/network/http.hpp"
#include "anydrip/core/settings.hpp"

namespace anydrip {
HttpLimits HttpLimits::from(const Settings &settings) {
    HttpLimits limits;
    limits.bodyBytes = std::size_t(settings.integer("input.maxBodyMiB")) * 1024 * 1024;
    limits.readTimeoutSec = settings.integer("input.readTimeoutSec");
    limits.writeTimeoutSec = settings.integer("input.writeTimeoutSec");
    return limits;
}

namespace {
Client &self(llhttp_t *parser) { return *static_cast<Client *>(parser->data); }
} // namespace

Client::Client(tcp::socket s, std::shared_ptr<const HttpLimits> bounds)
    : socket(std::move(s)), timer(socket.get_executor()), limits(std::move(bounds)) {
    llhttp_settings_init(&settings);
    settings.on_url = [](llhttp_t *p, const char *d, std::size_t n) {
        auto &c = self(p);
        c.url.append(d, n);
        return c.url.size() > urlLimit ? int(HPE_USER) : 0;
    };
    settings.on_header_field = [](llhttp_t *p, const char *d, std::size_t n) {
        auto &c = self(p);
        c.key.append(d, n);
        return (c.headerSize += n) > headerLimit ? int(HPE_USER) : 0;
    };
    settings.on_header_value = [](llhttp_t *p, const char *d, std::size_t n) {
        auto &c = self(p);
        c.value.append(d, n);
        return (c.headerSize += n) > headerLimit ? int(HPE_USER) : 0;
    };
    settings.on_header_value_complete = [](llhttp_t *p) {
        auto &c = self(p);
        c.headers.emplace_back(std::exchange(c.key, {}), std::exchange(c.value, {}));
        return c.headers.size() > headerCountLimit ? 1 : 0;
    };
    settings.on_headers_complete = [](llhttp_t *p) {
        auto &c = self(p);
        c.method = llhttp_method_name(static_cast<llhttp_method_t>(p->method));
        if (p->upgrade && lower(header(c.headers, "upgrade")) == "h2c")
            p->upgrade = 0;
        if (p->method == HTTP_CONNECT && c.tunnel)
            return 2; // llhttp pauses at the exact end of the CONNECT headers.
        if (p->upgrade || p->method == HTTP_CONNECT)
            return -1;
        if (lower(header(c.headers, "expect")) == "100-continue")
            c.send("HTTP/1.1 100 Continue\r\n\r\n");
        return 0;
    };
    settings.on_body = [](llhttp_t *p, const char *d, std::size_t n) {
        auto &c = self(p);
        c.body.append(d, n);
        return c.limits && c.body.size() > c.limits->bodyBytes ? 1 : 0;
    };
    settings.on_message_complete = [](llhttp_t *p) {
        auto &c = self(p);
        return c.method == "CONNECT" && c.tunnel ? 0 : int(HPE_PAUSED);
    };
    llhttp_init(&parser, HTTP_REQUEST, &settings);
    parser.data = this;
}

void Client::close() {
    if (std::exchange(closed, true))
        return;
    asio::error_code ec;
    timer.cancel();
    socket.shutdown(tcp::socket::shutdown_both, ec);
    socket.close(ec);
    drained = {};
    if (cancel)
        std::exchange(cancel, {})();
    if (finished)
        std::exchange(finished, {})();
}

void Client::expire(int seconds) {
    timer.expires_after(std::chrono::seconds(seconds));
    timer.async_wait([c = shared_from_this()](auto ec) {
        if (!ec)
            c->close();
    });
}

void Client::read() {
    socket.async_read_some(asio::buffer(buf), [c = shared_from_this()](auto e, std::size_t n) {
        if (e || c->received) {
            c->close();
            return;
        }
        const int result = llhttp_execute(&c->parser, c->buf.data(), n);
        if (result == HPE_PAUSED_UPGRADE && c->method == "CONNECT" && c->tunnel) {
            c->received = c->taken = true;
            c->timer.cancel();
            const auto end = llhttp_get_error_pos(&c->parser);
            const auto offset = end ? std::size_t(end - c->buf.data()) : n;
            if (offset > n) {
                c->close();
                return;
            }
            auto handoff = std::exchange(c->tunnel, {});
            c->ready = {};
            handoff(c, std::string(c->buf.data() + offset, n - offset));
            return;
        }
        if (result == HPE_PAUSED) {
            c->received = true;
            c->timer.cancel();
            c->ready(c);
        } else if (result != HPE_OK) {
            const bool tooLarge = c->limits && c->body.size() > c->limits->bodyBytes;
            c->fail(tooLarge ? 413 : 400, "bad_request");
            return;
        }
        if (!c->closed && !c->taken)
            c->read();
    });
}

void Client::flushEnd() {
    asio::error_code ec;
    socket.shutdown(tcp::socket::shutdown_send, ec);
    // Release the connection slot as soon as the peer has read the answer and closed, instead of
    // holding it for the whole linger period; the timer still bounds a peer that never closes.
    auto self = shared_from_this();
    timer.expires_after(std::chrono::seconds(lingerSec));
    timer.async_wait([self](auto error) {
        if (!error)
            self->close();
    });
    socket.async_read_some(asio::buffer(buf), [self](auto error, std::size_t) {
        if (error != asio::error::operation_aborted)
            self->close();
    });
    if (finished)
        std::exchange(finished, {})();
}

void Client::write() {
    asio::async_write(socket, asio::buffer(out.front()), [c = shared_from_this()](auto e, std::size_t) {
        if (e) {
            c->close();
            return;
        }
        c->queued -= c->out.front().size();
        c->out.pop_front();
        if (!c->out.empty())
            c->write();
        else if (c->ending)
            c->flushEnd();
        if (c->drained)
            c->drained();
    });
}

void Client::send(std::string s) {
    if (closed || s.empty())
        return;
    queued += s.size();
    if (out.size() > 1) {
        out.back() += s;
        return;
    }
    out.emplace_back(std::move(s));
    if (out.size() == 1)
        write();
}

void Client::end() {
    ending = true;
    cancel = {};
    if (out.empty())
        flushEnd();
    else if (limits)
        expire(limits->writeTimeoutSec);
}

void Client::reply(int status, std::string s, std::string type, std::string extra) {
    if (sent) {
        end();
        return;
    }
    sent = true;
    send("HTTP/1.1 " + std::to_string(status) + (status < 400 ? " OK" : " Error") +
         "\r\nContent-Type: " + type +
         "\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nConnection: close\r\n" + extra +
         "Content-Length: " + std::to_string(s.size()) + "\r\n\r\n" + s);
    end();
}

void Client::fail(int status, std::string err, std::string id) {
    reply(status, dump(J{{"error", {{"message", err}, {"type", "gateway_error"}}}, {"request_id", id}}));
}

void Client::chunk(std::string_view s) {
    if (s.empty() || closed)
        return;
    char head[24];
    const auto result = std::to_chars(head, head + sizeof(head), s.size(), 16);
    const std::size_t headSize = std::size_t(result.ptr - head);
    if (out.size() > 1) {
        auto &back = out.back();
        back.reserve(back.size() + headSize + 4 + s.size());
        back.append(head, headSize);
        back.append("\r\n");
        back.append(s);
        back.append("\r\n");
        queued += headSize + 4 + s.size();
        return;
    }
    std::string frame;
    frame.reserve(headSize + 4 + s.size());
    frame.append(head, headSize);
    frame.append("\r\n");
    frame.append(s);
    frame.append("\r\n");
    send(std::move(frame));
}
} // namespace anydrip
