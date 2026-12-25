#include "ops.hpp"

namespace anydrip::ops {
void proxies(ControlContext &c, Request request) {
    const auto action = str(request.q, "action", "list");
    if (action == "list") {
        request.done()(c.supply->list(request.q));
        return;
    }
    const int count = action == "add" ? c.supply->add(str(request.q, "text"))
                                      : c.supply->apply(action, request.q.value("ids", J::array()));
    c.reconciler->refresh(); // a block must release its binding before the reply
    request.done()({{"ok", true}, {"count", count}});
}

void sources(ControlContext &c, Request request) {
    const auto action = str(request.q, "action", "list"), name = str(request.q, "name");
    if (action == "save")
        c.supply->saveSource(request.q.value("source", J()));
    else if (action == "remove")
        c.supply->removeSource(name);
    else if (action == "fetch")
        c.supply->fetchSources(name);
    else if (action != "list")
        throw ApiError("invalid_action", "Thao tác không được hỗ trợ.", "action");
    if (action != "list")
        c.reconciler->refresh();
    request.done()({{"sources", c.supply->sources()}});
}
} // namespace anydrip::ops
