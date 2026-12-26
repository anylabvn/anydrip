#include "anydrip/gateway/guard.hpp"

namespace anydrip {
namespace {
// Protocol limit, not a tunable: no API answer, tool argument or event nests anywhere near this deep,
// while the JSON parser builds, walks and destroys its tree once per level. The depth is measured over
// the raw bytes first, because a body deep enough to matter would otherwise overflow the stack during
// the parse itself, before any caller could turn it into a clean failure.
constexpr int depthLimit = 512;

bool nestedTooDeep(std::string_view body) {
    int depth = 0;
    bool quoted = false, escaped = false;
    for (const char c : body) {
        if (quoted) {
            if (escaped)
                escaped = false;
            else if (c == '\\')
                escaped = true;
            else if (c == '"')
                quoted = false;
            continue;
        }
        if (c == '"') {
            quoted = true;
            continue;
        }
        if (c == ']' || c == '}')
            depth = std::max(0, depth - 1);
        else if ((c == '[' || c == '{') && ++depth > depthLimit)
            return true;
    }
    return false;
}
} // namespace

int parseDepthLimit() { return depthLimit; }

J parseBody(std::string_view body) {
    // A refused body is indistinguishable from a malformed one at every call site, which is the
    // intended outcome: neither carries usable data, and both are retryable.
    return nestedTooDeep(body) ? J(J::value_t::discarded) : J::parse(body.begin(), body.end(), nullptr, false);
}
} // namespace anydrip
