#pragma once
#include "../context.hpp"
#include "anydrip/control/guarded.hpp"

// One handler per admin operation. Handlers throw ApiError/SettingsError/invalid_argument.
namespace anydrip::ops {
struct Request {
    J q;
    std::function<void(J result, std::string extraHeaders)> reply; // from any thread
    std::function<void(J result)> done() const {
        return [reply = reply](J result) { reply(std::move(result), ""); };
    }
};

enum class Thread { Io, Control };
struct Op {
    Thread thread;
    void (*run)(ControlContext &context, Request request);
};
const std::map<std::string, Op> &table();

// Runs blocking work off the control thread; a failure still answers the caller.
template <class Job> void offload(ControlContext &context, Request request, Job job) {
    postGuarded(context.views, std::move(job), [request] {
        request.done()({{"error", "internal"}, {"message", "Không thực hiện được lệnh này."}});
    });
}

void schema(ControlContext &, Request);
void settings(ControlContext &, Request);
void presets(ControlContext &, Request);
void monitor(ControlContext &, Request);
void fleets(ControlContext &, Request);
void proxies(ControlContext &, Request);
void sources(ControlContext &, Request);
void router(ControlContext &, Request);
void events(ControlContext &, Request);
void trace(ControlContext &, Request);
void queue(ControlContext &, Request);
void runtime(ControlContext &, Request);
} // namespace anydrip::ops
