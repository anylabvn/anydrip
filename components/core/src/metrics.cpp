#include "anydrip/core/metrics.hpp"
#ifdef _WIN32
#include <windows.h>
#include <psapi.h>
#else
#include <unistd.h>
#endif

namespace anydrip {
J processUsage() {
    static Tick prev = now(), ticks = 0;
    static double cpu = 0;
    Tick t = now(), ms = 0, memory = 0;
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS c{};
    GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof(c));
    memory = c.WorkingSetSize;
    FILETIME a, b, k, u;
    GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u);
    auto val = [](FILETIME x) { return ((Tick(x.dwHighDateTime) << 32) + x.dwLowDateTime) / 10000; };
    ms = val(k) + val(u);
#else
    long pages = 0;
    std::ifstream("/proc/self/statm") >> pages >> memory;
    memory *= sysconf(_SC_PAGESIZE);
    ms = clock() * 1000 / CLOCKS_PER_SEC;
#endif
    if (t - prev >= 500) {
        cpu = 100. * (ms - ticks) / (t - prev);
        ticks = ms;
        prev = t;
    }
    return {{"cpu", cpu}, {"ramMiB", memory / 1048576}};
}

} // namespace anydrip
