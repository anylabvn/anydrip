#include "anydrip/network/curl_loop.hpp"
#include <unordered_map>

namespace anydrip {
namespace {
using udp = asio::ip::udp;

udp nativeProtocol(curl_socket_t fd) {
    sockaddr_storage address{};
#ifdef _WIN32
    int size = sizeof(address);
#else
    socklen_t size = sizeof(address);
#endif
    return getsockname(fd, reinterpret_cast<sockaddr *>(&address), &size) == 0 && address.ss_family == AF_INET6
               ? udp::v6()
               : udp::v4();
}

void relinquish(udp::socket &socket) {
    if (!socket.is_open())
        return;
    asio::error_code ec;
    socket.cancel(ec);
    socket.release(ec); // libcurl, never Asio, owns and closes this native descriptor.
}

enum Direction { Read, Write, Error, Directions };

struct Watch {
    // Readiness only: a datagram socket keeps Asio's Windows IOCP backend on the select reactor
    // for read waits, so no 0-byte WSARecv is left pending when libcurl takes the descriptor back.
    udp::socket socket;
    int interest = 0;
    bool pending[Directions] = {};
    explicit Watch(asio::io_context &io) : socket(io) {}
    ~Watch() { relinquish(socket); }
    bool wants(Direction direction) const {
        if (direction == Read)
            return interest == CURL_POLL_IN || interest == CURL_POLL_INOUT;
        // A failed non-blocking connect is only reported through the error set on Windows.
        return interest == CURL_POLL_OUT || interest == CURL_POLL_INOUT;
    }
};
} // namespace

struct CurlLoop::State : std::enable_shared_from_this<CurlLoop::State> {
    asio::io_context &io;
    CURLM *multi = curl_multi_init();
    CURLSH *shared = nullptr;
    asio::steady_timer timer;
    std::unordered_map<curl_socket_t, std::shared_ptr<Watch>> watches;
    std::unordered_map<CURL *, Done> handlers;
    std::vector<std::pair<CURL *, CURLcode>> finished;
    std::uint64_t revision = 0;

    explicit State(asio::io_context &context) : io(context), timer(context) {
        require(multi != nullptr, "Cannot initialize transfer loop");
        shared = curl_share_init();
        if (shared) {
            curl_share_setopt(shared, CURLSHOPT_LOCKFUNC,
                              +[](CURL *, curl_lock_data, curl_lock_access, void *) {});
            curl_share_setopt(shared, CURLSHOPT_UNLOCKFUNC, +[](CURL *, curl_lock_data, void *) {});
            curl_share_setopt(shared, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
            curl_share_setopt(shared, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        }
        curl_multi_setopt(multi, CURLMOPT_SOCKETFUNCTION,
            +[](CURL *, curl_socket_t fd, int action, void *data, void *) -> int {
                static_cast<State *>(data)->watch(fd, action);
                return 0;
            });
        curl_multi_setopt(multi, CURLMOPT_SOCKETDATA, this);
        curl_multi_setopt(multi, CURLMOPT_TIMERFUNCTION, +[](CURLM *, long ms, void *data) -> int {
            static_cast<State *>(data)->timeout(ms);
            return 0;
        });
        curl_multi_setopt(multi, CURLMOPT_TIMERDATA, this);
    }

    ~State() { close(); }

    void close() {
        if (!multi)
            return;
        ++revision;
        timer.cancel();
        curl_multi_setopt(multi, CURLMOPT_SOCKETFUNCTION, nullptr);
        curl_multi_setopt(multi, CURLMOPT_TIMERFUNCTION, nullptr);
        watches.clear();
        handlers.clear();
        curl_multi_cleanup(std::exchange(multi, nullptr));
        if (shared)
            curl_share_cleanup(std::exchange(shared, nullptr));
    }

    void timeout(long ms) {
        const auto current = ++revision;
        timer.cancel();
        if (ms < 0)
            return;
        auto fire = [weak = weak_from_this(), current] {
            if (auto self = weak.lock(); self && self->revision == current)
                self->drive(CURL_SOCKET_TIMEOUT, 0);
        };
        // Never re-enter curl from inside one of its callbacks.
        if (ms == 0)
            asio::post(io, std::move(fire));
        else {
            timer.expires_after(std::chrono::milliseconds(ms));
            timer.async_wait([fire = std::move(fire)](auto ec) {
                if (!ec)
                    fire();
            });
        }
    }

    void forget(curl_socket_t fd) {
        const auto it = watches.find(fd);
        if (it == watches.end())
            return;
        relinquish(it->second->socket);
        watches.erase(it);
    }

    void watch(curl_socket_t fd, int action) {
        if (action == CURL_POLL_REMOVE) {
            forget(fd);
            return;
        }
        auto &entry = watches[fd];
        if (!entry) {
            entry = std::make_shared<Watch>(io);
            asio::error_code ec;
            entry->socket.assign(nativeProtocol(fd), fd, ec);
            if (ec) {
                watches.erase(fd);
                return;
            }
            // libcurl drives every transfer non-blocking; a socket that slipped back into
            // blocking mode would stall the whole IO thread inside recv/send.
            entry->socket.non_blocking(true, ec);
        }
        entry->interest = action;
        arm(fd, entry);
    }

    void arm(curl_socket_t fd, const std::shared_ptr<Watch> &entry) {
        static constexpr asio::socket_base::wait_type types[Directions] = {
            asio::socket_base::wait_read, asio::socket_base::wait_write, asio::socket_base::wait_error};
        static constexpr int events[Directions] = {CURL_CSELECT_IN, CURL_CSELECT_OUT, CURL_CSELECT_ERR};
        for (int i = 0; i < Directions; ++i) {
            const auto direction = static_cast<Direction>(i);
            if (entry->pending[i] || !entry->wants(direction))
                continue;
            entry->pending[i] = true;
            entry->socket.async_wait(types[i], [weak = weak_from_this(), entry, fd, i](auto ec) {
                entry->pending[i] = false;
                auto self = weak.lock();
                if (!self || !self->multi || ec == asio::error::operation_aborted)
                    return;
                auto it = self->watches.find(fd);
                if (it == self->watches.end() || it->second != entry)
                    return;
                self->drive(fd, ec ? CURL_CSELECT_ERR : events[i]);
                it = self->watches.find(fd);
                if (it != self->watches.end() && it->second == entry)
                    self->arm(fd, entry);
            });
        }
    }

    void drive(curl_socket_t fd, int action) {
        if (!multi)
            return;
        int running = 0, remaining = 0;
        const auto code = curl_multi_socket_action(multi, fd, action, &running);
        // Reuse the buffer across calls; a completion handler may re-enter drive(), so the outer
        // call keeps its own list while the member stays available for the inner one.
        auto doneList = std::move(finished);
        doneList.clear();
        if (code != CURLM_OK)
            for (const auto &[easy, done] : handlers)
                doneList.emplace_back(easy, CURLE_FAILED_INIT);
        else
            while (const auto message = curl_multi_info_read(multi, &remaining))
                if (message->msg == CURLMSG_DONE)
                    doneList.emplace_back(message->easy_handle, message->data.result);
        for (const auto &[easy, result] : doneList) {
            // An earlier handler may have removed this transfer.
            const auto it = handlers.find(easy);
            if (it == handlers.end())
                continue;
            auto done = std::move(it->second);
            handlers.erase(it);
            done(result);
        }
        finished = std::move(doneList);
    }
};

CurlLoop::CurlLoop(asio::io_context &io) : state(std::make_shared<State>(io)) {}
CurlLoop::~CurlLoop() { state->close(); }
CURLM *CurlLoop::handle() const { return state->multi; }
CURLSH *CurlLoop::share() const { return state->shared; }
asio::io_context &CurlLoop::io() const { return state->io; }

bool CurlLoop::add(CURL *easy, Done done) {
    if (!state->multi)
        return false;
    state->handlers[easy] = std::move(done);
    if (curl_multi_add_handle(state->multi, easy) == CURLM_OK)
        return true;
    state->handlers.erase(easy);
    return false;
}

void CurlLoop::remove(CURL *easy) {
    state->handlers.erase(easy);
    if (state->multi)
        curl_multi_remove_handle(state->multi, easy);
}

void CurlLoop::forget(curl_socket_t fd) { state->forget(fd); }
void CurlLoop::close() { state->close(); }
} // namespace anydrip
