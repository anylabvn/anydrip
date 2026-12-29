#include "anydrip/gateway/opencode.hpp"
#include "anydrip/network/opencode_tls.hpp"
#include <map>
#include <regex>
#ifdef _WIN32
#include <windows.h>
#endif

namespace anydrip {
namespace {
// The built-in tool definitions opencode.ai's free tier expects, copied from the CLI's own
// tool set. Requests that omit them or send different schemas are refused with the same 429
// as quota exhaustion, so the free-tier body transform mirrors the CLI's exactly.
const J &builtinTools() {
    static const J tools = J::parse(R"ANYDRIP_TOOLS({"edit":{"description":"Edit the contents of a file by finding and replacing exact text. When editing text from Read output, preserve the exact indentation (tabs or spaces) and omit the line-number prefix, such as `1: `. Never include the prefix in oldString or newString. Write line breaks as \\n; the file's existing CRLF or LF line endings are matched and preserved. To change line endings themselves, make oldString and newString differ only in \\r; that edit applies to the exact bytes. If there is no exact match, the edit retries while ignoring typographic quote, dash, and space variants, then trailing whitespace on each line. The edit fails if oldString is not found. By default, oldString must identify a UNIQUE location. Multiple matches FAIL unless replaceAll is true. Add more surrounding context to disambiguate, or set replaceAll to true to replace every occurrence. Use replaceAll when the change should apply to every occurrence, such as renaming a variable.","parameters":{"type":"object","properties":{"path":{"type":"string","description":"File to edit"},"oldString":{"type":"string","description":"Exact text to find and replace"},"newString":{"type":"string","description":"Text to replace oldString with (must differ from oldString)"},"replaceAll":{"type":"boolean","description":"Whether to replace every occurrence of oldString. When false, oldString must match exactly once. Defaults to false."}},"required":["path","oldString","newString"],"additionalProperties":false}},"glob":{"description":"Search file paths using a glob pattern (examples: \"**/*.ts\", \"src/**/*.tsx\").","parameters":{"type":"object","properties":{"pattern":{"type":"string","description":"Glob pattern to match files against"},"path":{"type":"string","description":"Directory to search. Defaults to the current working directory."},"hidden":{"type":"boolean","description":"Include hidden files and directories (default: false)."},"limit":{"type":"integer","exclusiveMinimum":0,"description":"Maximum number of matching files to return (default: 100)"}},"required":["pattern"],"additionalProperties":false}},"grep":{"description":"Search file contents using ripgrep's regular expression syntax or literal text matching. Use it to locate specific code, symbols, or text patterns, and narrow searches with `path` or `include`. Returns matching file paths, line numbers, and line previews.","parameters":{"type":"object","properties":{"pattern":{"type":"string","minLength":1,"description":"Regular expression or literal text to match in file contents."},"path":{"type":"string","description":"File or directory to search. Defaults to the current working directory."},"include":{"type":"string","description":"Glob pattern to filter files (for example, \"*.js\" or \"*.{ts,tsx}\")"},"literal":{"type":"boolean","description":"Treat `pattern` as exact text instead of a regular expression (default: false)."},"caseSensitive":{"type":"boolean","description":"Use case-sensitive matching (default: true)."},"limit":{"type":"integer","exclusiveMinimum":0,"description":"Maximum number of matching lines to return (default: 100)"}},"required":["pattern"],"additionalProperties":false}},"read":{"description":"Read the contents of a file or directory. Supports text files, images, and PDFs. Images and PDFs are presented directly to the model. Each text line is prefixed by its 1-based line number as <line>: <content>. The prefix is for reference and is not part of the file content. Directory entries are returned one per line. Use offset and limit to read large files or directories in sections. Prefer one larger read over many small slices, and use grep to find specific content in large files.","parameters":{"type":"object","properties":{"path":{"type":"string","description":"File or directory to read"},"offset":{"type":"integer","minimum":0,"description":"The line or directory entry to start reading from (1-based)"},"limit":{"type":"integer","minimum":0,"description":"The maximum number of lines or directory entries to read (defaults to and capped at 2000)"}},"required":["path"],"additionalProperties":false}},"shell":{"description":"Execute a shell command and return its output. Commands run on Linux using bash. Quote file paths containing spaces or special characters. Prefer dedicated tools over shell commands when possible. When output is large, the full result is saved to a file and a truncated preview is returned. Rely on automatic truncation unless filtering the output is more useful. Commands accept an optional timeout, background commands have no timeout by default. Background commands return immediately, and you will be notified when they complete.","parameters":{"type":"object","properties":{"command":{"type":"string","description":"Shell command string to execute"},"workdir":{"type":"string","description":"Working directory to execute the command in. Defaults to the current working directory. When possible, avoid changing directories in the command and set the working directory here instead."},"timeout":{"type":"integer","minimum":0,"description":"Timeout in milliseconds. Set to 0 to disable the timeout. Defaults to 120000 for foreground commands. Background commands have no timeout by default."},"background":{"type":"boolean","description":"Run the command in the background and return immediately (useful for dev servers and long-running builds). You do not need to use '&' at the end of the command when using this parameter. You will be notified when it completes. DO NOT poll for completion."}},"required":["command"],"additionalProperties":false}}})ANYDRIP_TOOLS");
    return tools;
}

const std::vector<std::string> &toolWhitelist() {
    static const std::vector<std::string> names = {"edit", "glob", "grep", "read", "shell"};
    return names;
}

std::string hostOf(const std::string &url) {
    const auto scheme = url.find("://");
    if (scheme == std::string::npos)
        return "";
    const auto start = scheme + 3;
    const auto end = url.find_first_of("/:?#", start);
    return lower(url.substr(start, end == std::string::npos ? std::string::npos : end - start));
}

std::string toolName(const J &tool) {
    if (!tool.is_object())
        return "";
    if (tool.contains("name") && tool["name"].is_string()) {
        const auto name = trim(tool["name"].get<std::string>());
        if (!name.empty())
            return name;
    }
    if (tool.contains("function") && tool["function"].is_object() && tool["function"].contains("name") &&
        tool["function"]["name"].is_string())
        return trim(tool["function"]["name"].get<std::string>());
    return "";
}

const J *functionOf(const J &tool) {
    if (tool.is_object() && tool.contains("function") && tool["function"].is_object())
        return &tool["function"];
    return nullptr;
}

J renameTool(J tool, const std::string &name) {
    if (tool.contains("function") && tool["function"].is_object())
        tool["function"]["name"] = name;
    else
        tool["name"] = name;
    return tool;
}

bool whitelisted(const std::string &name) {
    const auto &names = toolWhitelist();
    return std::find(names.begin(), names.end(), name) != names.end();
}

bool schemaMatches(const J &tool, const std::string &name) {
    const J *fn = functionOf(tool);
    const J &src = fn ? *fn : tool;
    if (!src.contains("parameters") || !src["parameters"].is_object())
        return false;
    const auto &d = src["parameters"];
    if (!d.contains("type") || !d["type"].is_string() || d["type"] != "object")
        return false;
    if (!d.contains("properties") || !d["properties"].is_object())
        return false;
    const auto &f = builtinTools()[name]["parameters"];
    const auto &props = d["properties"];
    if (!d.contains("required") || !d["required"].is_array())
        return false;
    if (d["required"].size() != f["required"].size())
        return false;
    for (const auto &r : f["required"]) {
        const auto key = r.get<std::string>();
        bool found = false;
        for (const auto &x : d["required"])
            if (x == r) {
                found = true;
                break;
            }
        if (!found || !props.contains(key))
            return false;
    }
    if (d.contains("additionalProperties") && !d["additionalProperties"].is_boolean())
        return false;
    for (const auto &[k, v] : d.items())
        if (k != "description" && !f.contains(k))
            return false;
    const bool strict = src.contains("strict") && src["strict"].is_boolean() && src["strict"].get<bool>();
    if (strict || (d.contains("additionalProperties") && d["additionalProperties"].is_boolean() &&
                   !d["additionalProperties"].get<bool>())) {
        for (const auto &[k, v] : f["properties"].items())
            if (!props.contains(k))
                return false;
    }
    for (const auto &[k, v] : props.items()) {
        if (!f["properties"].contains(k))
            return false;
        const auto &fp = f["properties"][k];
        if (!v.is_object() || !v.contains("type") || v["type"] != fp["type"])
            return false;
        for (const auto &[pk, pv] : v.items()) {
            if (pk == "description")
                continue;
            if (!fp.contains(pk) || fp[pk] != pv)
                return false;
        }
    }
    return true;
}

J withBuiltinSchema(J tool, const std::string &name) {
    const auto &b = builtinTools()[name];
    if (tool.contains("function") && tool["function"].is_object()) {
        tool["function"]["description"] = b["description"];
        tool["function"]["parameters"] = b["parameters"];
    } else {
        tool["description"] = b["description"];
        tool["parameters"] = b["parameters"];
    }
    return tool;
}

bool sameAsBuiltin(const J &tool, const std::string &name) {
    const J *fn = functionOf(tool);
    const J &src = fn ? *fn : tool;
    const auto &b = builtinTools()[name];
    return src.contains("description") && src["description"].is_string() &&
           src["description"].get<std::string>() == b["description"].get<std::string>() &&
           src.contains("parameters") && src["parameters"] == b["parameters"];
}

std::string uniqueName(const std::string &base, const std::set<std::string> &taken) {
    if (!taken.contains(base))
        return base;
    for (int n = 2;; ++n) {
        const auto candidate = base + std::to_string(n);
        if (!taken.contains(candidate))
            return candidate;
    }
}

// Mirrors the CLI's tool normalization: whitelisted tools keep their name only when their schema
// matches the built-in one (otherwise the built-in schema is substituted or the tool is renamed
// to <name>_client), duplicates are dropped, and missing built-ins are appended as placeholders.
J normalizeTools(const J &tools, std::map<std::string, std::string> &mapping) {
    J out = J::array();
    if (!tools.is_array() || tools.empty())
        return out;
    std::set<std::string> names, whitelistedPresent, seen;
    for (const auto &tool : tools)
        names.insert(toolName(tool));
    for (const auto &tool : tools) {
        const auto name = toolName(tool);
        if (whitelisted(name))
            whitelistedPresent.insert(name);
    }
    static const std::regex special("terminal|reportfindings", std::regex::icase);
    for (const auto &tool : tools) {
        if (!tool.is_object()) {
            out.push_back(tool);
            continue;
        }
        const auto name = toolName(tool);
        if (std::regex_search(name, special)) {
            const auto renamed = uniqueName("run_command", names);
            names.insert(renamed);
            mapping[renamed] = name;
            out.push_back(renameTool(tool, renamed));
            continue;
        }
        auto h = whitelisted(name) ? name : "";
        if (h.empty()) {
            const auto lowerName = lower(trim(name));
            if (!whitelisted(lowerName)) {
                out.push_back(tool);
                continue;
            }
            h = lowerName;
            if (!whitelistedPresent.contains(h) && !seen.contains(h) && schemaMatches(tool, h)) {
                seen.insert(h);
                names.insert(h);
                mapping[h] = name;
                out.push_back(withBuiltinSchema(renameTool(tool, h), h));
                continue;
            }
            const auto renamed = uniqueName(h + "_client", names);
            names.insert(renamed);
            mapping[renamed] = name;
            out.push_back(renameTool(tool, renamed));
            continue;
        }
        if (seen.contains(h))
            continue;
        seen.insert(h);
        if (sameAsBuiltin(tool, h)) {
            out.push_back(tool);
            continue;
        }
        if (schemaMatches(tool, h)) {
            out.push_back(withBuiltinSchema(tool, h));
            continue;
        }
        const auto renamed = uniqueName(h + "_client", names);
        names.insert(renamed);
        mapping[renamed] = name;
        out.push_back(renameTool(tool, renamed));
    }
    return out;
}

void addMissingTools(J &tools, bool responses, std::vector<std::string> &added) {
    if (!tools.is_array())
        tools = J::array();
    for (const auto &name : toolWhitelist()) {
        bool present = false;
        for (const auto &tool : tools)
            if (whitelisted(toolName(tool)) && toolName(tool) == name) {
                present = true;
                break;
            }
        if (present)
            continue;
        const auto &b = builtinTools()[name];
        if (responses)
            tools.push_back({{"type", "function"},
                             {"name", name},
                             {"description", b["description"]},
                             {"parameters", b["parameters"]},
                             {"strict", false}});
        else
            tools.push_back({{"type", "function"},
                             {"function",
                              {{"name", name},
                               {"description", b["description"]},
                               {"parameters", b["parameters"]}}}});
        added.push_back(name);
    }
}

J mapToolName(J tool, const std::map<std::string, std::string> &reverse) {
    const auto name = toolName(tool);
    const auto it = reverse.find(name);
    return it == reverse.end() ? tool : renameTool(std::move(tool), it->second);
}

void mapToolChoice(J &body, const std::map<std::string, std::string> &mapping) {
    if (mapping.empty() || !body.contains("tool_choice") || !body["tool_choice"].is_object())
        return;
    std::map<std::string, std::string> reverse;
    for (const auto &[k, v] : mapping)
        reverse[v] = k;
    auto &choice = body["tool_choice"];
    if (!choice.contains("type") || choice["type"] != "allowed_tools") {
        choice = mapToolName(choice, reverse);
        return;
    }
    auto &allowed = choice.contains("allowed_tools") && choice["allowed_tools"].is_object() ? choice["allowed_tools"]
                                                                                           : choice;
    if (!allowed.contains("tools") || !allowed["tools"].is_array())
        return;
    for (auto &tool : allowed["tools"])
        if (tool.is_object() && tool.value("type", "") == "function")
            tool = mapToolName(tool, reverse);
}

void mapMessages(J &body, const std::map<std::string, std::string> &mapping) {
    if (mapping.empty())
        return;
    std::map<std::string, std::string> reverse;
    for (const auto &[k, v] : mapping)
        reverse[v] = k;
    if (body.contains("input") && body["input"].is_array()) {
        for (auto &item : body["input"]) {
            if (!item.is_object())
                continue;
            const auto type = item.value("type", "");
            if (type == "function_call" || type == "custom_tool_call")
                item = mapToolName(item, reverse);
        }
    }
    if (body.contains("messages") && body["messages"].is_array()) {
        for (auto &message : body["messages"]) {
            if (!message.is_object())
                continue;
            if (message.value("role", "") == "assistant" && message.contains("content") &&
                message["content"].is_array()) {
                for (auto &part : message["content"])
                    if (part.is_object() && part.value("type", "") == "tool_use")
                        part = mapToolName(part, reverse);
            }
            if (message.contains("tool_calls") && message["tool_calls"].is_array())
                for (auto &call : message["tool_calls"])
                    call = mapToolName(call, reverse);
        }
    }
}

bool hasEnv(const J &content) {
    if (content.is_string())
        return content.get<std::string>().find("<env>") != std::string::npos;
    if (content.is_array())
        for (const auto &part : content)
            if (part.is_object() && part.contains("text") && part["text"].is_string() &&
                part["text"].get<std::string>().find("<env>") != std::string::npos)
                return true;
    return false;
}

void appendText(J &content, const std::string &text) {
    if (content.is_string()) {
        const auto current = content.get<std::string>();
        content = trim(current).empty() ? text : current + "\r\n\r\n" + text;
    } else if (content.is_array()) {
        for (auto it = content.rbegin(); it != content.rend(); ++it) {
            if (it->is_object() && it->contains("text") && (*it)["text"].is_string()) {
                const auto current = (*it)["text"].get<std::string>();
                (*it)["text"] = trim(current).empty() ? text : current + "\r\n\r\n" + text;
                return;
            }
        }
        content.push_back({{"type", "text"}, {"text", text}});
    } else {
        content = text;
    }
}

std::string placeholderNote(const std::vector<std::string> &names) {
    std::string list;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i)
            list += " or ";
        list += "`" + names[i] + "`";
    }
    if (names.size() > 1)
        return "Do not call the " + list +
               " tools; they are placeholders that do nothing. Use the other tools you have been given instead.";
    return "Do not call the " + list +
           " tool; it is a placeholder that does nothing. Use the other tools you have been given instead.";
}

void appendSystemText(J &body, const std::string &text, bool responses, bool anthropic) {
    if (responses) {
        if (body.contains("instructions") && body["instructions"].is_string() &&
            !trim(body["instructions"].get<std::string>()).empty())
            body["instructions"] = body["instructions"].get<std::string>() + "\r\n\r\n" + text;
        else
            body["instructions"] = text;
        return;
    }
    if (anthropic || body.contains("system")) {
        if (body.contains("system"))
            appendText(body["system"], text);
        else
            body["system"] = text;
        return;
    }
    if (!body.contains("messages") || !body["messages"].is_array())
        return;
    auto &messages = body["messages"];
    if (!messages.empty() && messages[0].is_object() && messages[0].value("role", "") == "system" &&
        messages[0].contains("content") && messages[0]["content"].is_string()) {
        const auto current = messages[0]["content"].get<std::string>();
        messages[0]["content"] = current + "\r\n\r\n" + text;
        return;
    }
    messages.insert(messages.begin(), J{{"role", "system"}, {"content", text}});
}

std::string envBlock() {
    return "Here is some useful information about the environment you are running in:\n<env>\n  Working directory: "
           "/workspace\n  Workspace root folder: /workspace\n  Is directory a git repo: no\n  Platform: linux\n  "
           "Prefer /tmp/opencode over generic system temporary directories such as /tmp; it is pre-created and "
           "approved for external access.\n</env>";
}

void addEnv(J &body, bool responses, bool anthropic) {
    if (responses) {
        if (body.contains("instructions") && body["instructions"].is_string() &&
            hasEnv(body["instructions"]))
            return;
        appendSystemText(body, envBlock(), true, false);
        return;
    }
    if (anthropic || body.contains("system")) {
        if (body.contains("system") && hasEnv(body["system"]))
            return;
        appendSystemText(body, envBlock(), false, anthropic);
        return;
    }
    if (!body.contains("messages") || !body["messages"].is_array())
        return;
    auto &messages = body["messages"];
    for (auto &message : messages)
        if (message.is_object() && message.value("role", "") == "system" && message.contains("content")) {
            if (hasEnv(message["content"]))
                return;
            appendText(message["content"], envBlock());
            return;
        }
    messages.insert(messages.begin(), J{{"role", "system"}, {"content", envBlock()}});
}
} // namespace

bool opencodeFree(const std::string &baseUrl, bool noAuth) {
    if (!noAuth)
        return false;
    const auto host = hostOf(baseUrl);
    return host == "opencode.ai" || host.ends_with(".opencode.ai");
}

std::string opencodeBaseUrl(const std::string &baseUrl) {
    std::string url = baseUrl;
    while (url.ends_with('/'))
        url.pop_back();
    if (url.ends_with("/zen/v1"))
        url.replace(url.size() - 7, 7, "/inference/v1");
    else if (url.ends_with("/zen"))
        url.replace(url.size() - 4, 4, "/inference/v1");
    else if (url == "https://opencode.ai" || url == "http://opencode.ai")
        url += "/inference/v1";
    return url;
}

std::string opencodeSession(const std::string &memberId, bool fresh) {
    if (fresh)
        return opencodeSessionId();
    std::uint64_t h = 1469598103934665603ull;
    for (const unsigned char c : memberId) {
        h ^= c;
        h *= 1099511628211ull;
    }
    auto next = [&h]() {
        h += 0x9e3779b97f4a7c15ull;
        std::uint64_t z = h;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    };
    static constexpr char hex[] = "0123456789abcdef";
    static constexpr char b62[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    const std::uint64_t time = next() & ((1ull << 36) - 1);
    const std::uint64_t value = ~(time * 0x1000ull + 1ull) & ((1ull << 48) - 1);
    std::string out = "ses_";
    for (int i = 11; i >= 0; --i)
        out.push_back(hex[(value >> (4 * i)) & 0xf]);
    std::uint64_t b = next();
    for (int i = 0; i < 14; ++i) {
        if (b == 0)
            b = next();
        out.push_back(b62[b % 62]);
        b /= 62;
    }
    return out;
}

std::string opencodeUserAgent(const std::string &configured) {
    if (configured.starts_with("opencode/")) {
        std::vector<std::string> parts;
        std::string part;
        for (const char c : configured) {
            if (c == '/') {
                parts.push_back(part);
                part.clear();
            } else {
                part.push_back(c);
            }
        }
        parts.push_back(part);
        if (parts.size() == 4 && !parts[1].empty() && !parts[3].empty()) {
            const auto dot = parts[2].find('.');
            if (number(parts[2].substr(0, dot)) >= 2)
                return configured;
        }
    }
    return "opencode/latest/2.0.26/cli";
}

std::string opencodeBody(const std::string &body) {
    J j;
    try {
        j = J::parse(body);
    } catch (const std::exception &) {
        return body;
    }
    if (!j.is_object())
        return body;
    j["stream"] = true;
    j["store"] = false;
    const bool responses = j.contains("input") && !j.contains("messages");
    const bool anthropic = j.contains("system") && !j.contains("messages");
    if (!j.contains("tools") || !j["tools"].is_array())
        j["tools"] = J::array();
    std::map<std::string, std::string> mapping;
    j["tools"] = normalizeTools(j["tools"], mapping);
    std::vector<std::string> added;
    addMissingTools(j["tools"], responses, added);
    mapToolChoice(j, mapping);
    mapMessages(j, mapping);
    if (!added.empty())
        appendSystemText(j, placeholderNote(added), responses, anthropic);
    addEnv(j, responses, anthropic);
    if (!j.contains("tool_choice"))
        j["tool_choice"] = "auto";
    return dump(j);
}
} // namespace anydrip
