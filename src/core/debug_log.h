#pragma once

// The debug log: timestamped lines for Help > Debug Console. Call debug()
// from anywhere, any thread. The last lines are kept, so a console opened
// later still shows what led up to now.
//
// A line reads "[YYYY-MM-DD HH:MM:SSZ DEBUG]: <message>", the time in UTC.

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace geolabeller {

inline constexpr size_t kDebugHistoryMax = 2000;

void debug(std::string_view text);

// Goes up with every line and every clearing: a window compares it with
// the one it last drew from.
std::uint64_t debug_serial();
// The lines kept, oldest first.
std::vector<std::string> debug_history();
void clear_debug_history();

// A message as the log writes it, for a time in seconds since 1970 (UTC).
std::string debug_line(std::string_view text, std::int64_t unix_seconds);

}  // namespace geolabeller
