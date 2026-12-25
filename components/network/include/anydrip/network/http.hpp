#pragma once
#include "anydrip/core/base.hpp"
#include <asio.hpp>
#include <llhttp.h>

namespace anydrip {
class Settings;
using tcp = asio::ip::tcp;

// Listener limits, read once per configure from Settings.
struct HttpLimits {
    std::size_t bodyBytes = 0;
    int readTimeoutSec = 0, writeTimeoutSec = 0;
    static HttpLimits from(const Settings &settings);
};

struct Client : std::enable_shared_from_this<Client> {
    static constexpr std::size_t readChunk = 16384; // one socket read, not a message limit
    // Header section bounds: a local API client never legitimately approaches them.
    static constexpr std::size_t urlLimit = 8192, headerLimit = 65536, headerCountLimit = 200;
    static constexpr int lingerSec = 2; // lets the peer read our FIN before the socket is destroyed
    tcp::socket socket;
    asio::steady_timer timer;
    llhttp_t parser{};
    llhttp_settings_t settings{};
    std::array<char, readChunk> buf{};
    std::string url, method, body, key, value;
    Headers headers;
    std::shared_ptr<const HttpLimits> limits;
    bool received = false, closed = false, sent = false, ending = false, taken = false;
    std::size_t queued = 0, headerSize = 0;
    std::deque<std::string> out;
    std::function<void(std::shared_ptr<Client>)> ready;
    std::function<void(std::shared_ptr<Client>, std::string)> tunnel;
    std::function<void()> cancel;
    std::function<void()> drained;  // queued output shrank
    std::function<void()> finished; // response fully flushed or connection gone; runs once
    explicit Client(tcp::socket socket, std::shared_ptr<const HttpLimits> limits = {});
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
    int connections;
    std::shared_ptr<const HttpLimits> limits;
    std::function<void(Peer)> handler;
    std::function<void(Peer, std::string)> tunnel;
    Server(asio::io_context &io, const std::string &address, int port, int connections, HttpLimits limits,
           std::function<void(Peer)> handler, std::function<void(Peer, std::string)> connect = {});
    void configure(HttpLimits limits); // applies to connections accepted afterwards
    void accept();
};
} // namespace anydrip
