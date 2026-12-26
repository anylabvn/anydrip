#include "context.hpp"

// Calls our own bridge exactly as 9Router would, so the fleet provider is proven over its real
// path. The reply is only drained: the reconciler learns the result from the outcome.
namespace anydrip {
namespace {
constexpr std::size_t drainBytes = 4096;

struct Probe : std::enable_shared_from_this<Probe> {
    asio::ip::tcp::socket socket;
    asio::steady_timer deadline;
    std::string request;
    std::array<char, drainBytes> reply{};

    Probe(asio::io_context &io, std::string text) : socket(io), deadline(io), request(std::move(text)) {}

    void start(int port, int timeoutSec) {
        auto self = shared_from_this();
        deadline.expires_after(std::chrono::seconds(timeoutSec));
        deadline.async_wait([self](auto error) {
            if (!error)
                self->close();
        });
        socket.async_connect({asio::ip::address_v4::loopback(), static_cast<unsigned short>(port)},
                             [self](auto error) {
                                 if (error)
                                     return self->close();
                                 asio::async_write(self->socket, asio::buffer(self->request),
                                                   [self](auto failed, std::size_t) {
                                                       failed ? self->close() : self->drain();
                                                   });
                             });
    }
    void drain() {
        socket.async_read_some(asio::buffer(reply), [self = shared_from_this()](auto error, std::size_t) {
            error ? self->close() : self->drain();
        });
    }
    void close() {
        asio::error_code ignored;
        socket.close(ignored);
        deadline.cancel();
    }
};
} // namespace

void probeMember(ControlContext &c, std::string fleetId, std::string memberId, std::string header) {
    const int timeout = c.settings->integer("router.providerCallTimeoutSec");
    auto text = "GET /bridge/" + fleetId + "/v1/models HTTP/1.1\r\nHost: 127.0.0.1:" +
                std::to_string(c.opt.admin) + "\r\n" + header + "\r\n" +
                (memberId.empty() ? std::string() : "X-AnyDrip-Probe: " + memberId + "\r\n") +
                "Connection: close\r\n\r\n";
    asio::post(c.io, [&c, text = std::move(text), timeout, flag = c.alive]() mutable {
        if (*flag)
            std::make_shared<Probe>(c.io, std::move(text))->start(c.opt.admin, timeout);
    });
}
} // namespace anydrip
