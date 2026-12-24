#include "anydrip/proxy/pool.hpp"
#include "anydrip/gateway/guard.hpp"
#include "anydrip/gateway/limits.hpp"
int main() {
    using namespace anydrip;
    require(endpoint("1.1.1.1:00080") == "http://1.1.1.1:80");
    require(endpoint("127.0.0.1:1080").empty());
    require(endpoint("http://a:b@1.1.1.1:88").empty());
    require(retryAfter("10") == 10000);
    require(retryable("http_503") && !retryable("http_401"));
    require(validateJson(R"({"error":{"type":"authentication_error"}})", "") == "auth");
    require(
        validateJson(
            R"({"choices":[{"message":{"tool_calls":[{"function":{"name":"go","arguments":"{"}}]},"finish_reason":"tool_calls"}]})",
            "/v1/chat/completions") == "tool_incomplete");
    Events s;
    std::string stream =
        ":test\r\ndata: {\"choices\":[{\"delta\":{\"content\":\"hello\"}}]}\r\n\r\ndata: [DONE]\n\n";
    for (char c : stream)
        s.feed(std::string_view(&c, 1));
    require(s.finish(true).empty() && s.meaningful);
    Events truncated;
    truncated.feed("data: {}\n\ndata: [DONE]");
    require(truncated.finish(true) == "truncated");
    Window w;
    w.hits.push_back(500);
    require(!w.allows({{"rps", 1}}, 1499) && w.allows({{"rps", 1}}, 1500));
    try {
        validated({{"active", -1}});
        throw std::runtime_error("settings");
    } catch (const std::invalid_argument &) {
    }
    std::cout << "unit passed\n";
}
