#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
// opencode.ai's free tier (V2) accepts only requests shaped like its own CLI: the /inference/v1
// endpoints, OpenCode session headers, a streaming body with tool stubs and an <env> block.
bool opencodeFree(const std::string &baseUrl, bool noAuth);
std::string opencodeBaseUrl(const std::string &baseUrl);
std::string opencodeSession(const std::string &memberId, bool fresh = false);
std::string opencodeUserAgent(const std::string &configured);
// Returns the body unchanged when it is not a JSON object.
std::string opencodeBody(const std::string &body);
} // namespace anydrip
