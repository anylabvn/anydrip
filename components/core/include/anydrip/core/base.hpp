#pragma once
#include <json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <utility>
#include <functional>
#include <mutex>
#include <stdexcept>
#include <iostream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>
#include <string_view>
#include <cstdint>

namespace anydrip {
using J = nlohmann::json;
using Tick = std::int64_t;
using Headers = std::vector<std::pair<std::string, std::string>>;
using Done = std::function<void(J)>;
Tick now();
Tick epoch();
std::string env(const char *key);
std::string lower(std::string s);
std::string trim(std::string s);
std::string uid();
std::string str(const J &j, std::string k, std::string def = "");
J parse(const std::string &s);
std::string dump(const J &j);
void require(bool ok, const std::string &why = "Invalid input");
int number(std::string s, int def = 0);
bool label(std::string_view s);
std::string tag(std::string s, std::string def = "unknown");
std::string header(const Headers &h, std::string key);
std::set<std::string> hop(const Headers &h);

} // namespace anydrip
