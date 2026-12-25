#include "ops.hpp"

namespace anydrip::ops {
const std::map<std::string, Op> &table() {
    static const std::map<std::string, Op> handlers = {
        {"schema", {Thread::Control, schema}},   {"settings", {Thread::Control, settings}},
        {"presets", {Thread::Control, presets}}, {"monitor", {Thread::Io, monitor}},
        {"fleets", {Thread::Control, fleets}},   {"proxies", {Thread::Control, proxies}},
        {"sources", {Thread::Control, sources}}, {"router", {Thread::Control, router}},
        {"events", {Thread::Control, events}},   {"trace", {Thread::Control, trace}},
        {"queue", {Thread::Io, queue}},          {"runtime", {Thread::Io, runtime}}};
    return handlers;
}
} // namespace anydrip::ops
