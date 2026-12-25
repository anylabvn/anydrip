#include "anydrip/network/trace.hpp"

namespace anydrip {
J Span::json() const {
    J row = {{"trace", trace},   {"hop", hop},           {"name", name},   {"at", at},
             {"ms", ms},         {"status", status},     {"error", error}, {"fleet", fleet},
             {"provider", provider}, {"proxy", proxy},   {"attempt", attempt}};
    if (!match.empty())
        row["match"] = match;
    return row;
}
} // namespace anydrip
