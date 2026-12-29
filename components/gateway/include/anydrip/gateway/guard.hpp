#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
std::string appError(const J &j);
bool argumentsOK(const std::string &s);
bool completeCalls(const J &list);
std::string validateJson(const std::string &body, const std::string &path);
bool retryable(const std::string &error);
Tick retryAfter(const std::string &value); // Retry-After header to milliseconds
// Wait before the next attempt: a fast failure retries after about the time it took to fail
// (bounded below by a short floor and above by the configured exponential delay); a slow
// failure waits the full delay, and a 429 keeps the configured wait.
Tick retryWaitMs(Tick baseMs, int tries, Tick attemptMs, int status);

// The only way gateway code turns bytes off the network into a J. A document nested deeper than the
// limit comes back discarded, so the caller reports invalid_json/invalid_sse instead of the parser
// exhausting the stack while it builds, walks or destroys the tree.
J parseBody(std::string_view body);
int parseDepthLimit();
// Top-level "model" string of a request body. Reads only the bytes it needs and falls back to the
// full parser for escapes, non-string values or malformed input, so the answer matches parseBody.
std::string requestModel(std::string_view body);

// Incremental inspector of one server-sent event stream.
class Events {
  public:
    explicit Events(std::size_t byteLimit) : limit(byteLimit) {} // largest single event or argument set
    void feed(std::string_view v);
    std::string finish(bool strict);
    bool valid = false, terminal = false, meaningful = false;
    std::string error;

  private:
    std::size_t limit, bytes = 0;
    std::string line, data, event;
    bool cr = false, first = true;
    std::map<std::string, std::string> args;
    std::set<std::string> names, started, finished;
    void dispatch();
    void inspect(const J &j, const std::string &type);
    void inspectChoices(const J &choices);
};
} // namespace anydrip
