#include "anydrip/network/http.hpp"

namespace anydrip {
Server::Server(asio::io_context &io, const std::string &address, int port, int cap, HttpLimits bounds,
               std::function<void(Peer)> onRequest, std::function<void(Peer, std::string)> onConnect)
    : acceptor(io), connections(cap), limits(std::make_shared<const HttpLimits>(bounds)),
      handler(std::move(onRequest)), tunnel(std::move(onConnect)) {
    const tcp::endpoint endpoint(asio::ip::make_address(address), static_cast<unsigned short>(port));
    acceptor.open(endpoint.protocol());
#ifdef _WIN32
    BOOL exclusive = TRUE;
    require(setsockopt(acceptor.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE,
                       reinterpret_cast<const char *>(&exclusive), sizeof(exclusive)) == 0,
            "Cannot reserve listener");
#endif
    acceptor.bind(endpoint);
    acceptor.listen();
    accept();
}

void Server::configure(HttpLimits bounds) { limits = std::make_shared<const HttpLimits>(bounds); }

void Server::accept() {
    acceptor.async_accept([this](auto e, tcp::socket s) {
        if (!e && *count < connections) {
            // A response is written in a few small pieces; without this, Nagle waits for the peer's
            // delayed ACK between them and a loopback answer can stall for hundreds of milliseconds.
            asio::error_code ignored;
            s.set_option(tcp::no_delay(true), ignored);
            ++*count;
            Peer c(new Client(std::move(s), limits), [counter = count](Client *p) {
                --*counter;
                delete p;
            });
            c->ready = handler;
            c->tunnel = tunnel;
            c->expire(limits->readTimeoutSec);
            c->read();
        }
        if (acceptor.is_open())
            accept();
    });
}
} // namespace anydrip
