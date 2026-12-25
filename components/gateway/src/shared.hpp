#pragma once
#include "anydrip/network/http.hpp"
#include <asio/post.hpp>

namespace anydrip {
// Response and request memory reserved by both relays against one configured ceiling.
struct BufferBudget {
    Tick reserved = 0, limit = 0;
    bool fits(Tick bytes) const { return reserved + bytes <= limit; }
};

// Responses that were handed to a client but not flushed yet; shutdown waits for them.
class FlushTracker : public std::enable_shared_from_this<FlushTracker> {
  public:
    std::function<void()> changed;
    int pending() const { return count; }
    // Re-checks idleness on the next turn; reads `changed` only then, so a destroyed owner is safe.
    void notify(asio::io_context &io) {
        asio::post(io, [self = shared_from_this()] {
            if (self->changed)
                self->changed();
        });
    }
    void track(const Peer &client) {
        if (client->closed || client->finished)
            return;
        ++count;
        client->finished = [self = shared_from_this()] {
            --self->count;
            if (self->changed)
                self->changed();
        };
    }

  private:
    int count = 0;
};
} // namespace anydrip
