#include "core/debug_log.h"

#include <chrono>
#include <cstdio>
#include <deque>
#include <mutex>

namespace geolabeller {

namespace {

struct Log {
    std::mutex lock;
    std::deque<std::string> lines;
    std::uint64_t serial = 0;
};

Log& log() {
    static Log instance;
    return instance;
}

}  // namespace

std::string debug_line(std::string_view text, std::int64_t unix_seconds) {
    // The civil date of a day count (Howard Hinnant's days_from_civil,
    // turned round): no time zone, no locale.
    std::int64_t days = unix_seconds / 86400;
    std::int64_t second_of_day = unix_seconds % 86400;
    if (second_of_day < 0) {
        second_of_day += 86400;
        --days;
    }
    days += 719468;
    const std::int64_t era = (days >= 0 ? days : days - 146096) / 146097;
    const std::int64_t day_of_era = days - era * 146097;
    const std::int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36524 -
         day_of_era / 146096) /
        365;
    const std::int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const std::int64_t shifted_month = (5 * day_of_year + 2) / 153;
    const std::int64_t day = day_of_year - (153 * shifted_month + 2) / 5 + 1;
    const std::int64_t month =
        shifted_month < 10 ? shifted_month + 3 : shifted_month - 9;
    const std::int64_t year = year_of_era + era * 400 + (month <= 2 ? 1 : 0);

    // Room for six numbers of any length: GCC checks the format against
    // what a long long could hold, not what a date does.
    char stamp[160];
    std::snprintf(stamp, sizeof(stamp),
                  "[%04lld-%02lld-%02lld %02lld:%02lld:%02lldZ DEBUG]: ",
                  static_cast<long long>(year), static_cast<long long>(month),
                  static_cast<long long>(day),
                  static_cast<long long>(second_of_day / 3600),
                  static_cast<long long>(second_of_day / 60 % 60),
                  static_cast<long long>(second_of_day % 60));
    std::string line = stamp;
    line += text;
    return line;
}

void debug(std::string_view text) {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    std::string line = debug_line(
        text, std::chrono::duration_cast<std::chrono::seconds>(now).count());
    Log& kept = log();
    const std::lock_guard<std::mutex> guard(kept.lock);
    kept.lines.push_back(std::move(line));
    while (kept.lines.size() > kDebugHistoryMax) kept.lines.pop_front();
    ++kept.serial;
}

std::uint64_t debug_serial() {
    Log& kept = log();
    const std::lock_guard<std::mutex> guard(kept.lock);
    return kept.serial;
}

std::vector<std::string> debug_history() {
    Log& kept = log();
    const std::lock_guard<std::mutex> guard(kept.lock);
    return {kept.lines.begin(), kept.lines.end()};
}

void clear_debug_history() {
    Log& kept = log();
    const std::lock_guard<std::mutex> guard(kept.lock);
    kept.lines.clear();
    ++kept.serial;
}

}  // namespace geolabeller
