#pragma once
#include "anydrip/control/fleet/state.hpp"
#include "anydrip/gateway/output_target.hpp"

namespace anydrip {
enum class HealthEffect { Ignored, Success, ProxyFailure, ProviderFailure, Paused, RateLimited };

HealthEffect applyOutcome(MemberHealth &health, const OutputOutcome &outcome, const Recovery &recovery, Tick at);
// Raised by the app itself before anything reached the provider.
bool raisedLocally(const std::string &error);
void expireHealth(MemberHealth &health, Tick at);
void retryHealth(MemberHealth &health); // explicit user retry
} // namespace anydrip
