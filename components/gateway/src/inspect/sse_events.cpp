#include "anydrip/gateway/guard.hpp"

namespace anydrip {
namespace {
constexpr std::size_t openCallLimit = 1024; // distinct unfinished tool calls in one stream

const J &member(const J &j, const char *key) {
    static const J none = J::object();
    return j.is_object() && j.contains(key) ? j[key] : none;
}
} // namespace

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
    const J j = parseBody(data);
    if (j.is_discarded() || (!j.is_object() && !j.is_array())) {
        error = "invalid_sse";
        return;
    }
    const auto type = str(j, "type", event);
    if (const auto failure = appError(j); !failure.empty())
        error = failure;
    if (!error.empty())
        return;
    if (!j.is_object()) {
        error = "invalid_sse";
        return;
    }
    if (type != "ping")
        inspect(j, type);
}

void Events::inspect(const J &j, const std::string &t) {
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
    if (t == "content_block_start" && str(member(j, "content_block"), "type") == "tool_use") {
        const auto key = "a" + dump(member(j, "index"));
        started.insert(key);
        if (!str(member(j, "content_block"), "name").empty())
            names.insert(key);
    }
    if (t == "content_block_delta" && member(j, "delta").contains("partial_json"))
        args["a" + dump(member(j, "index"))] += str(member(j, "delta"), "partial_json");
    if (t == "content_block_stop")
        finished.insert("a" + dump(member(j, "index")));
    if (t == "response.output_item.added" && str(member(j, "item"), "type") == "function_call") {
        const auto id = "r" + str(member(j, "item"), "id");
        started.insert(id);
        if (!str(member(j, "item"), "name").empty())
            names.insert(id);
    }
    if (t == "response.output_item.done" && j.contains("item"))
        finished.insert("r" + str(member(j, "item"), "id"));
    if (t == "response.function_call_arguments.delta")
        args["r" + str(j, "item_id")] += str(j, "delta");
    if (j.contains("choices") && j["choices"].is_array())
        inspectChoices(j["choices"]);
    if (j.contains("candidates")) {
        meaningful = true;
        for (const auto &c : j["candidates"])
            if (!str(c, "finishReason").empty())
                terminal = true;
    }
    if (t.ends_with(".delta") || t == "content_block_delta")
        meaningful = true;
}

void Events::inspectChoices(const J &choices) {
    for (const auto &c : choices) {
        if (!c.is_object())
            continue;
        const auto id = "c" + dump(member(c, "index"));
        if (!str(c, "finish_reason").empty())
            finished.insert(id);
        if (!str(c, "text").empty())
            meaningful = true;
        const J &d = member(c, "delta");
        for (const auto *key : {"content", "reasoning_content", "reasoning", "refusal", "audio", "tool_calls",
                                "function_call"})
            if (d.contains(key) && !d[key].empty() && d[key] != "")
                meaningful = true;
        if (member(d, "function_call").is_object() && d.contains("function_call"))
            args[id + "f"] += str(d["function_call"], "arguments");
        if (!d.contains("tool_calls") || !d["tool_calls"].is_array())
            continue;
        for (const auto &tool : d["tool_calls"]) {
            if (!tool.is_object()) {
                error = "tool_incomplete";
                return;
            }
            const auto key = id + "t" + dump(member(tool, "index"));
            const J &function = member(tool, "function");
            if (!str(function, "name").empty())
                names.insert(key);
            args[key] += str(function, "arguments");
        }
    }
}

void Events::feed(std::string_view v) {
    std::size_t i = 0;
    if (cr && !v.empty()) {
        if (v[0] == '\n')
            ++i;
        cr = false;
    }
    while (i < v.size() && error.empty()) {
        const auto nl = v.find_first_of("\r\n", i);
        if (nl == std::string_view::npos) {
            if (line.size() + data.size() + (v.size() - i) > limit) {
                error = "event_too_large";
                break;
            }
            line.append(v.substr(i));
            break;
        }
        const auto segment = v.substr(i, nl - i);
        if (line.size() + data.size() + segment.size() > limit) {
            error = "event_too_large";
            break;
        }
        line.append(segment);
        const char c = v[nl];
        i = nl + 1;
        if (c == '\r') {
            if (i < v.size()) {
                if (v[i] == '\n')
                    ++i;
            } else {
                cr = true;
            }
        }
        if (first && line.starts_with("\xef\xbb\xbf"))
            line.erase(0, 3);
        first = false;
        if (line.empty()) {
            dispatch();
            event.clear();
            data.clear();
        } else {
            const auto pos = line.find(':');
            const auto name = std::string_view(line).substr(0, pos);
            auto value = pos == std::string::npos ? std::string_view() : std::string_view(line).substr(pos + 1);
            if (value.starts_with(" "))
                value.remove_prefix(1);
            if (name == "data") {
                data.append(value);
                data.push_back('\n');
            } else if (name == "event") {
                event.assign(value);
            }
        }
        line.clear();
    }
    bytes += v.size();
    if (bytes > limit) {
        std::size_t held = 0;
        for (const auto &[key, a] : args)
            held += a.size();
        if (held > limit || args.size() > openCallLimit)
            error = "event_too_large";
        bytes = held;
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
    for (const auto &key : started)
        if (!finished.contains(key) || !names.contains(key))
            return "tool_incomplete";
    for (const auto &[key, a] : args)
        if (!argumentsOK(a) || (key[0] == 'c' && key.find('t') != std::string::npos && !names.contains(key)))
            return "tool_incomplete";
    return "";
}
} // namespace anydrip
