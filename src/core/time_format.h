#pragma once
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>

namespace lobbyscreening {
inline constexpr int system_time_zone = 1440;
bool valid_time_zone(int offset_minutes);
void set_time_zone(int offset_minutes);
int time_zone();
std::optional<std::int64_t> parse_timestamp(const std::string& value);
std::string timestamp_from_epoch(std::int64_t seconds);
std::string now_timestamp();
std::string dynamic_time(const std::string& value, std::int64_t now = static_cast<std::int64_t>(std::time(nullptr)));
std::string local_time_filename();
}
