#pragma once
#include "anydrip/core/config.hpp"
#include "anydrip/network/errors.hpp"

namespace anydrip {
extern std::atomic_bool stopping;
void setDashboardSession(std::string cookie);
struct Result {
    std::string data, error;
    long status = 0;
    Tick ms = 0;
    std::size_t cap = 0;
    static std::size_t write(char *p, std::size_t, std::size_t n, void *ptr);
};
Result fetch(std::string url, int timeout = 6000, std::string proxy = "", std::string verb = "GET",
             std::string body = "", bool admin = false);
bool safeURL(std::string url);

} // namespace anydrip
