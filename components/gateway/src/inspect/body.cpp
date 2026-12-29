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

namespace {
// Reads the top-level "model" string straight from the bytes. Returns false when the document
// needs the full parser: escapes, a non-string value, malformed syntax or nesting past the limit.
struct ModelScan {
    std::string_view s;
    std::size_t i = 0;
    int depth = 1; // the top-level object is already open

    void ws() {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r'))
            ++i;
    }
    bool string(std::string_view &out, bool &escaped) {
        if (i >= s.size() || s[i] != '"')
            return false;
        const auto start = ++i;
        escaped = false;
        while (i < s.size()) {
            const char c = s[i];
            if (c == '"') {
                out = s.substr(start, i - start);
                ++i;
                return true;
            }
            if (c == '\\') {
                escaped = true;
                i += 2;
                if (i > s.size())
                    return false;
                continue;
            }
            if (static_cast<unsigned char>(c) < 0x20)
                return false;
            ++i;
        }
        return false;
    }
    bool literal() {
        const auto start = i;
        while (i < s.size() && (std::isalnum(static_cast<unsigned char>(s[i])) || s[i] == '-' || s[i] == '+' ||
                                s[i] == '.'))
            ++i;
        const auto token = s.substr(start, i - start);
        if (token == "true" || token == "false" || token == "null")
            return true;
        if (token.empty() || (token[0] != '-' && !std::isdigit(static_cast<unsigned char>(token[0]))))
            return false;
        return std::all_of(token.begin(), token.end(), [](unsigned char c) {
            return std::isdigit(c) || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E';
        });
    }
    bool skipValue() {
        ws();
        if (i >= s.size())
            return false;
        const char c = s[i];
        if (c == '"') {
            std::string_view ignored;
            bool escaped = false;
            return string(ignored, escaped);
        }
        if (c == '{' || c == '[') {
            if (++depth > depthLimit)
                return false;
            ++i;
            ws();
            if (i < s.size() && s[i] == (c == '{' ? '}' : ']')) {
                ++i;
                --depth;
                return true;
            }
            while (true) {
                if (c == '{') {
                    ws();
                    std::string_view key;
                    bool escaped = false;
                    if (!string(key, escaped))
                        return false;
                    ws();
                    if (i >= s.size() || s[i] != ':')
                        return false;
                    ++i;
                }
                if (!skipValue())
                    return false;
                ws();
                if (i >= s.size())
                    return false;
                if (s[i] == ',') {
                    ++i;
                    continue;
                }
                if (s[i] == (c == '{' ? '}' : ']')) {
                    ++i;
                    --depth;
                    return true;
                }
                return false;
            }
        }
        return literal();
    }
};
} // namespace

std::string requestModel(std::string_view body) {
    ModelScan scan{body};
    scan.ws();
    if (scan.i >= body.size() || body[scan.i] != '{')
        return ""; // not an object: the full parser finds no top-level "model" either
    ++scan.i;
    std::string model;
    bool found = false;
    scan.ws();
    if (scan.i < body.size() && body[scan.i] == '}')
        return "";
    while (true) {
        scan.ws();
        std::string_view key;
        bool keyEscaped = false;
        if (!scan.string(key, keyEscaped) || keyEscaped)
            return str(parseBody(body), "model");
        scan.ws();
        if (scan.i >= body.size() || body[scan.i] != ':')
            return str(parseBody(body), "model");
        ++scan.i;
        scan.ws();
        if (key == "model") {
            if (scan.i >= body.size() || body[scan.i] != '"')
                return str(parseBody(body), "model");
            std::string_view value;
            bool escaped = false;
            if (!scan.string(value, escaped) || escaped)
                return str(parseBody(body), "model");
            model.assign(value);
            found = true;
        } else if (!scan.skipValue()) {
            return str(parseBody(body), "model");
        }
        scan.ws();
        if (scan.i >= body.size())
            return str(parseBody(body), "model");
        if (body[scan.i] == ',') {
            ++scan.i;
            continue;
        }
        if (body[scan.i] == '}') {
            ++scan.i;
            break;
        }
        return str(parseBody(body), "model");
    }
    scan.ws();
    if (scan.i != body.size())
        return str(parseBody(body), "model");
    return found ? model : "";
}
} // namespace anydrip
