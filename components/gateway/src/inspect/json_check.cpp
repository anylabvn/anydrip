#include "anydrip/gateway/guard.hpp"

namespace anydrip {
bool argumentsOK(const std::string &s) { return parseBody(s).is_object(); }

bool completeCalls(const J &list) {
    if (!list.is_array())
        return false;
    for (const auto &item : list) {
        if (str(item, "type") == "tool_use" &&
            (!item.contains("input") || !item["input"].is_object() || str(item, "name").empty()))
            return false;
        if (str(item, "type") == "function_call" &&
            (!argumentsOK(str(item, "arguments")) || str(item, "name").empty()))
            return false;
        if (item.contains("function") &&
            (!argumentsOK(str(item["function"], "arguments")) || str(item["function"], "name").empty()))
            return false;
    }
    return true;
}

namespace {
std::string checkChoice(const J &c) {
    const auto reason = str(c, "finish_reason");
    if (reason.empty())
        return "incomplete";
    if (!c.contains("message"))
        return c.contains("text") ? "" : "empty_message";
    const auto &m = c["message"];
    if (!m.is_object())
        return "empty_message";
    if (m.contains("tool_calls") && !m["tool_calls"].is_null() && !completeCalls(m["tool_calls"]))
        return "tool_incomplete";
    if (reason == "tool_calls" && (!m.contains("tool_calls") || m["tool_calls"].empty()))
        return "tool_incomplete";
    if (m.contains("function_call") && !m["function_call"].is_null() &&
        !argumentsOK(str(m["function_call"], "arguments")))
        return "tool_incomplete";
    if (reason == "stop" && str(m, "content").empty() &&
        !(m.contains("content") && m["content"].is_array()) && str(m, "reasoning_content").empty() &&
        str(m, "reasoning").empty() && !m.contains("audio") && !m.contains("refusal") && !m.contains("tool_calls"))
        return "empty_message";
    return "";
}
} // namespace

std::string validateJson(const std::string &body, const std::string &path) {
    if (trim(body).empty())
        return "empty";
    const J j = parseBody(body);
    if (j.is_discarded() || j.is_null())
        return "invalid_json";
    if (const auto error = appError(j); !error.empty())
        return error;
    if (path.ends_with("/chat/completions") || path.ends_with("/completions")) {
        if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty())
            return "empty_choices";
        for (const auto &c : j["choices"])
            if (const auto error = checkChoice(c); !error.empty())
                return error;
    }
    if (path.ends_with("/responses") && str(j, "status") != "completed" && str(j, "status") != "queued" &&
        str(j, "status") != "in_progress")
        return "incomplete";
    if (path.ends_with("/messages") && (!j.contains("content") || str(j, "stop_reason").empty()))
        return "incomplete";
    for (const auto *key : {"output", "content"})
        if (j.contains(key) && j[key].is_array() && !completeCalls(j[key]))
            return "tool_incomplete";
    return "";
}
} // namespace anydrip
