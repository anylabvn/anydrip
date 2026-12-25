#include "state.hpp"
#include <asio/write.hpp>

namespace anydrip {
namespace {
constexpr int sendBurst = 4; // bounded work per wakeup keeps one tunnel from starving the IO thread
// A TLS proxy socket can be writable while curl still answers AGAIN; back off instead of spinning.
constexpr int retryFirstMs = 2, retryCapMs = 32;
} // namespace

bool ProxyRelay::State::cleanWarm(const std::shared_ptr<Tunnel> &t) {
    if (!t->ready || !t->easy || now() - t->readyAt >= cfg.standbyTtlMs)
        return false;
    char byte;
    std::size_t size = 0;
    const auto code = curl_easy_recv(t->easy, &byte, 1, &size);
    // Idle tunnels carry no application protocol. Buffered data is unsafe for another consumer.
    return code == CURLE_AGAIN && size == 0;
}

void ProxyRelay::State::readClient(const std::shared_ptr<Session> &s) {
    if (s->reading || s->eof || s->upSize != s->upOffset || stopped)
        return;
    s->upSize = s->upOffset = 0;
    s->reading = true;
    s->client->socket.async_read_some(asio::buffer(s->up),
        [weak = weak_from_this(), s](auto ec, std::size_t size) {
            auto self = weak.lock();
            if (!self || self->stopped || !self->sessions.contains(s->id))
                return;
            s->reading = false;
            if (ec && ec != asio::error::eof)
                return self->finishSession(s->id, "client_cancelled");
            s->upSize = size;
            s->upOffset = 0;
            if (ec == asio::error::eof)
                s->eof = true;
            if (s->established)
                self->pump(s->winner);
            else if (s->eof && size == 0)
                self->finishSession(s->id, "client_cancelled");
        });
}

void ProxyRelay::State::waitTunnel(const std::shared_ptr<Tunnel> &t, bool read, bool write) {
    auto wait = [&](bool forRead) {
        bool &pending = forRead ? t->readWait : t->writeWait;
        if (pending || !t->socket.is_open())
            return;
        pending = true;
        t->socket.async_wait(forRead ? tcp::socket::wait_read : tcp::socket::wait_write,
            [weak = weak_from_this(), t, forRead](auto ec) {
                (forRead ? t->readWait : t->writeWait) = false;
                auto self = weak.lock();
                if (!self || self->stopped || ec == asio::error::operation_aborted || !self->tunnels.contains(t->id))
                    return;
                if (ec) {
                    if (t->session)
                        return self->finishSession(t->session, "tunnel_io_failed", true);
                    self->retireDead(t);
                    return self->reconcile();
                }
                if (!t->session) {
                    if (self->cleanWarm(t))
                        return self->waitTunnel(t, true, false);
                    self->retireDead(t);
                    return self->reconcile();
                }
                if (forRead)
                    return self->pump(t->id);
                if (t->retrying)
                    return;
                t->retrying = true;
                t->retryDelay = std::clamp(t->retryDelay * 2, retryFirstMs, retryCapMs);
                t->retry.expires_after(std::chrono::milliseconds(t->retryDelay));
                t->retry.async_wait([weak, t](auto error) {
                    t->retrying = false;
                    if (auto owner = weak.lock(); owner && !error && owner->tunnels.contains(t->id))
                        owner->pump(t->id);
                });
            });
    };
    if (read)
        wait(true);
    if (write)
        wait(false);
}

void ProxyRelay::State::pump(std::uint64_t id) {
    const auto it = tunnels.find(id);
    if (it == tunnels.end())
        return;
    const auto t = it->second;
    const auto session = sessions.find(t->session);
    if (session == sessions.end() || !session->second->announced)
        return;
    const auto s = session->second;
    bool needWrite = false;
    for (int i = 0; i < sendBurst && !t->retrying && s->upOffset < s->upSize; ++i) {
        std::size_t size = 0;
        const auto code = curl_easy_send(t->easy, s->up.data() + s->upOffset, s->upSize - s->upOffset, &size);
        if (code != CURLE_OK && code != CURLE_AGAIN)
            return finishSession(s->id, "tunnel_send_failed", true);
        if (code == CURLE_AGAIN || !size) {
            needWrite = true;
            break;
        }
        t->retryDelay = 0;
        s->upOffset += size;
        s->bytesUp += Tick(size);
        metrics.bytesUp += Tick(size);
        routes.traffic(t->claim, Tick(size), 0);
    }
    if (s->upOffset < s->upSize)
        needWrite = !t->retrying;
    else if (!s->eof)
        readClient(s);
    else if (!t->sendClosed) {
        asio::error_code ec;
        // curl has no write half-close for CONNECT_ONLY TLS. For an HTTPS proxy this is a
        // transport FIN; all accepted application bytes were already drained through curl.
        t->socket.shutdown(tcp::socket::shutdown_send, ec);
        if (ec)
            return finishSession(s->id, "tunnel_shutdown_failed");
        t->sendClosed = true;
    }
    if (!t->writing && !t->remoteEof) {
        std::size_t size = 0;
        const auto code = curl_easy_recv(t->easy, t->down.data(), t->down.size(), &size);
        if (code != CURLE_OK && code != CURLE_AGAIN)
            return finishSession(s->id, "tunnel_recv_failed", true);
        if (code == CURLE_OK && !size)
            t->remoteEof = true;
        if (size) {
            t->writing = true;
            asio::async_write(s->client->socket, asio::buffer(t->down.data(), size),
                [weak = weak_from_this(), t, s](auto ec, std::size_t transferred) {
                    auto self = weak.lock();
                    if (!self || !self->sessions.contains(s->id) || !self->tunnels.contains(t->id))
                        return;
                    t->writing = false;
                    s->bytesDown += Tick(transferred);
                    self->metrics.bytesDown += Tick(transferred);
                    self->routes.traffic(t->claim, 0, Tick(transferred));
                    if (ec)
                        self->finishSession(s->id, "client_cancelled");
                    else
                        self->pump(t->id);
                });
        }
    }
    if (t->remoteEof && !t->writing) {
        if (!t->clientSendClosed) {
            // Downstream EOF says nothing about the remaining upload: expose it, then keep
            // forwarding client bytes until that direction has finished too.
            asio::error_code ec;
            s->client->socket.shutdown(tcp::socket::shutdown_send, ec);
            if (ec)
                return finishSession(s->id, "client_cancelled");
            t->clientSendClosed = true;
        }
        if (t->sendClosed)
            return finishSession(s->id, "");
    }
    if (t->retrying)
        needWrite = false;
    waitTunnel(t, !t->writing && !t->remoteEof, needWrite);
}
} // namespace anydrip
