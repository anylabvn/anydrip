#pragma once
#include "anydrip/network/errors.hpp"

namespace anydrip {
class Settings;
extern std::atomic_bool stopping;
void setDashboardSession(std::string cookie);

// Response size ceiling for background downloads; replaced live by configureTransport.
struct TransportConfig {
    std::size_t sourceBytes = 0;
    static TransportConfig from(const Settings &settings);
};
void configureTransport(const TransportConfig &config);

struct Result {
    std::string data, error;
    long status = 0;
    Tick ms = 0;
    std::size_t cap = 0;
    Tick retryAfterMs = 0; // parsed from a Retry-After response header
    static std::size_t write(char *p, std::size_t, std::size_t n, void *ptr);
    static std::size_t header(char *p, std::size_t, std::size_t n, void *ptr);
};
// Blocking: never call on the IO thread. The caller always states its timeout.
Result fetch(std::string url, int timeoutMs, std::string proxy = "", std::string verb = "GET",
             std::string body = "", bool admin = false,
             const std::vector<std::pair<std::string, std::string>> &headers = {});
bool safeURL(std::string url);
} // namespace anydrip
