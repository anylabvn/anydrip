#pragma once
#include "anydrip/core/base.hpp"
#include <asio.hpp>
#include <llhttp.h>

namespace anydrip {
using tcp = asio::ip::tcp;
struct Client : std::enable_shared_from_this<Client> {
    tcp::socket socket;
    asio::steady_timer timer;
    llhttp_t parser{};
    llhttp_settings_t settings{};
    std::array<char, 16384> buf;
    std::string url, method, body, key, value;
    Headers headers;
    bool received = false, closed = false, sent = false, ending = false;
    std::size_t queued = 0, headerSize = 0;
    std::deque<std::string> out;
    std::function<void(std::shared_ptr<Client>)> ready;
    std::function<void()> cancel;
    Client(tcp::socket s);
    void close();
    void expire(int seconds);
    void read();
    void flushEnd();
    void write();
    void send(std::string s);
    void end();
    void reply(int status, std::string s, std::string type = "application/json", std::string extra = "");
    void fail(int status, std::string err, std::string id = "");
    void chunk(std::string_view s);
};
using Peer = std::shared_ptr<Client>;
struct Server {
    tcp::acceptor acceptor;
    std::shared_ptr<int> count = std::make_shared<int>(0);
    int limit;
    std::function<void(Peer)> handler;
    Server(asio::io_context &io, std::string addr, int port, int cap, std::function<void(Peer)> f);
    void accept();
};

} // namespace anydrip
