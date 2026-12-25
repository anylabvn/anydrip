#pragma once
#include "anydrip/core/base.hpp"

namespace anydrip {
// Admin API failure: {error,message,field?}.
struct ApiError : std::invalid_argument {
    ApiError(std::string code_, const std::string &message, std::string field_ = "")
        : std::invalid_argument(message), code(std::move(code_)), field(std::move(field_)) {}
    std::string code, field;
};
} // namespace anydrip
