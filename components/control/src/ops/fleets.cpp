#include "ops.hpp"

namespace anydrip::ops {
void fleets(ControlContext &c, Request request) {
    const auto action = str(request.q, "action", "list"), id = str(request.q, "id");
    auto &reconciler = *c.reconciler;
    if (action == "list")
        request.done()(reconciler.list());
    else if (action == "save")
        request.done()(reconciler.save(request.q.value("fleet", J())));
    else if (action == "remove")
        request.done()(reconciler.remove(id));
    else if (action == "pause" || action == "resume")
        request.done()(reconciler.setEnabled(id, action == "resume"));
    else if (action == "retry")
        request.done()(reconciler.retry(id));
    else
        throw ApiError("invalid_action", "Thao tác không được hỗ trợ.", "action");
}
} // namespace anydrip::ops
