#include "anydrip/gateway/guard.hpp"
#include <curl/curl.h>

namespace anydrip {
std::string appError(const J &j) {
    if (!j.is_object())
        return "";
    auto type = str(j, "type");
    if ((j.contains("error") && !j["error"].is_null() && j["error"] != false) || type == "error" ||
        type == "response.failed" || str(j, "status") == "failed") {
        std::string s = lower(dump(j));
        if (s.find("unauthorized") != std::string::npos ||
            s.find("invalid_api_key") != std::string::npos ||
            s.find("authentication") != std::string::npos || s.find("401") != std::string::npos)
            return "auth";
        if (s.find("forbidden") != std::string::npos || s.find("permission") != std::string::npos ||
            s.find("403") != std::string::npos)
            return "denied";
        if (s.find("429") != std::string::npos || s.find("rate_limit") != std::string::npos ||
            s.find("rate limit") != std::string::npos || s.find("freeusagelimit") != std::string::npos ||
            s.find("quota") != std::string::npos)
            return "quota";
        for (auto v : {"overloaded", "timeout", "fetch failed", "connection reset", "temporarily",
                       "unavailable", "server_error", "502", "503", "504"})
            if (s.find(v) != std::string::npos)
                return "temporary";
        return "upstream_error";
    }
    if (type == "response.incomplete" || str(j, "status") == "incomplete")
        return "incomplete";
    return "";
}

bool argumentsOK(std::string s) {
    return parse(s).is_object();
}

bool completeCalls(const J &list) {
    if (!list.is_array())
        return false;
    for (auto &item : list) {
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

std::string validateJson(const std::string &body, std::string path) {
    if (trim(body).empty())
        return "empty";
    J j = parse(body);
    if (j.is_discarded() || j.is_null())
        return "invalid_json";
    auto error = appError(j);
    if (!error.empty())
        return error;
    if (path.ends_with("/chat/completions") || path.ends_with("/completions")) {
        if (!j.contains("choices") || !j["choices"].is_array() || j["choices"].empty())
            return "empty_choices";
        for (auto &c : j["choices"]) {
            if (str(c, "finish_reason").empty())
                return "incomplete";
            if (!c.contains("message") && !c.contains("text"))
                return "empty_message";
            if (c.contains("message")) {
                auto &m = c["message"];
                if (!m.is_object())
                    return "empty_message";
                if (m.contains("tool_calls") && !m["tool_calls"].is_null() &&
                    !completeCalls(m["tool_calls"]))
                    return "tool_incomplete";
                if (str(c, "finish_reason") == "tool_calls" &&
                    (!m.contains("tool_calls") || m["tool_calls"].empty()))
                    return "tool_incomplete";
                if (m.contains("function_call") && !m["function_call"].is_null() &&
                    !argumentsOK(str(m["function_call"], "arguments")))
                    return "tool_incomplete";
                if (str(c, "finish_reason") == "stop" && str(m, "content").empty() &&
                    !m["content"].is_array() && str(m, "reasoning_content").empty() &&
                    str(m, "reasoning").empty() && !m.contains("audio") && !m.contains("refusal") &&
                    !m.contains("tool_calls"))
                    return "empty_message";
            }
        }
    }
    if (path.ends_with("/responses") && str(j, "status") != "completed" &&
        str(j, "status") != "queued" && str(j, "status") != "in_progress")
        return "incomplete";
    if (path.ends_with("/messages") && (!j.contains("content") || str(j, "stop_reason").empty()))
        return "incomplete";
    for (auto k : {"output", "content"})
        if (j.contains(k) && j[k].is_array() && !completeCalls(j[k]))
            return "tool_incomplete";
    return "";
}

void Events::dispatch() {
    if (data.empty()) {
        event.clear();
        return;
    }
    data.pop_back();
    if (event == "error")
        error = "upstream_error";
    if (data == "[DONE]") {
        terminal = true;
        return;
    }
    J j = parse(data);
    if (j.is_discarded() || (!j.is_object() && !j.is_array())) {
        error = "invalid_sse";
        return;
    }
    auto t = str(j, "type", event);
    auto e = appError(j);
    if (!e.empty())
        error = e;
    if (!error.empty())
        return;
    if (!j.is_object()) {
        error = "invalid_sse";
        return;
    }
    if (t == "ping")
        return;
    valid = true;
    if (t == "response.completed" || t == "message_stop")
        terminal = meaningful = true;
    if (t == "response.output_item.done" && j.contains("item") && !completeCalls(J::array({j["item"]})))
        error = "tool_incomplete";
    if (t == "response.function_call_arguments.done" && !argumentsOK(str(j, "arguments")))
        error = "tool_incomplete";
    if (t == "response.completed" && j.contains("response") && j["response"].contains("output") &&
        !completeCalls(j["response"]["output"]))
        error = "tool_incomplete";
    if (t == "content_block_start" && str(j["content_block"], "type") == "tool_use") {
        std::string key = "a" + dump(j["index"]);
        started.insert(key);
        if (!str(j["content_block"], "name").empty())
            names.insert(key);
    }
    if (t == "content_block_delta" && j.contains("delta") && j["delta"].contains("partial_json"))
        args["a" + dump(j["index"])] += str(j["delta"], "partial_json");
    if (t == "content_block_stop")
        finished.insert("a" + dump(j["index"]));
    if (t == "response.output_item.added" && j.contains("item") &&
        str(j["item"], "type") == "function_call") {
        auto id = "r" + str(j["item"], "id");
        started.insert(id);
        if (!str(j["item"], "name").empty())
            names.insert(id);
    }
    if (t == "response.output_item.done" && j.contains("item"))
        finished.insert("r" + str(j["item"], "id"));
    if (t == "response.function_call_arguments.delta")
        args["r" + str(j, "item_id")] += str(j, "delta");
    if (j.contains("choices") && j["choices"].is_array()) {
        for (auto &c : j["choices"]) {
            if (!c.is_object())
                continue;
            std::string id = "c" + dump(c["index"]);
            if (!str(c, "finish_reason").empty())
                finished.insert(id);
            if (!str(c, "text").empty())
                meaningful = true;
            auto &d = c["delta"];
            for (auto k : {"content", "reasoning_content", "reasoning", "refusal", "audio", "tool_calls",
                           "function_call"})
                if (d.contains(k) && !d[k].empty() && d[k] != "")
                    meaningful = true;
            if (d.contains("function_call") && d["function_call"].is_object())
                args[id + "f"] += str(d["function_call"], "arguments");
            if (d.contains("tool_calls") && d["tool_calls"].is_array())
                for (auto &tool : d["tool_calls"]) {
                    if (!tool.is_object()) {
                        error = "tool_incomplete";
                        return;
                    }
                    std::string key = id + "t" + dump(tool["index"]);
                    auto &f = tool["function"];
                    if (!str(f, "name").empty())
                        names.insert(key);
                    args[key] += str(f, "arguments");
                }
        }
    }
    if (j.contains("candidates")) {
        meaningful = true;
        for (auto &c : j["candidates"])
            if (!str(c, "finishReason").empty())
                terminal = true;
    }
    if (t.ends_with(".delta") || t == "content_block_delta")
        meaningful = true;
}

void Events::feed(std::string_view v) {
    for (char c : v) {
        if (cr && c == '\n') {
            cr = false;
            continue;
        }
        cr = c == '\r';
        if (c != '\n' && !cr) {
            line += c;
            if (line.size() + data.size() > 1024 * 1024)
                error = "event_too_large";
        } else {
            if (first && line.starts_with("\xef\xbb\xbf"))
                line.erase(0, 3);
            first = false;
            if (line.empty()) {
                dispatch();
                event.clear();
                data.clear();
            } else {
                auto pos = line.find(':');
                std::string name = line.substr(0, pos),
                            value = pos == std::string::npos ? "" : line.substr(pos + 1);
                if (value.starts_with(" "))
                    value.erase(0, 1);
                if (name == "data")
                    data += value + "\n";
                else if (name == "event")
                    event = value;
            }
            line.clear();
        }
        if (!error.empty())
            break;
    }
    bytes += v.size();
    if (bytes > 1024 * 1024) {
        std::size_t n = 0;
        for (auto &[_, a] : args)
            n += a.size();
        if (n > 1024 * 1024 || args.size() > 1024)
            error = "event_too_large";
        bytes = n;
    }
}

std::string Events::finish(bool strict) {
    if (!error.empty())
        return error;
    if (!valid)
        return "empty_stream";
    if (!data.empty() || !line.empty() || (strict && !terminal))
        return "truncated";
    if (strict && !meaningful && finished.empty())
        return "empty_stream";
    for (auto &k : started)
        if (!finished.contains(k) || !names.contains(k))
            return "tool_incomplete";
    for (auto &[k, a] : args)
        if (!argumentsOK(a) || (k[0] == 'c' && k.find('t') != std::string::npos && !names.contains(k)))
            return "tool_incomplete";
    return "";
}

bool retryable(std::string err) {
    static std::set<std::string> safe = {
        "dns",           "connect",      "reset",        "timeout",     "truncated",
        "empty",         "empty_stream", "invalid_json", "invalid_sse", "empty_choices",
        "empty_message", "temporary",    "http_408",     "http_429",    "http_500",
        "http_502",      "http_503",     "http_504",     "http_529",    "tool_incomplete"};
    return safe.contains(err);
}

Tick retryAfter(std::string s) {
    if (s.empty())
        return 0;
    if (s.find_first_not_of("0123456789") == std::string::npos)
        return Tick(number(s, 86400)) * 1000;
    auto date = curl_getdate(s.c_str(), nullptr);
    return std::max<Tick>(0, Tick(date) * 1000 - epoch());
}

} // namespace anydrip
