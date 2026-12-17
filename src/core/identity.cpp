#include "core/identity.h"

#include "core/platform.h"

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <random>

namespace geolabeller {

std::string new_uuid() {
    static std::mutex guard;
    static std::mt19937_64 engine = [] {
        std::random_device device;
        std::seed_seq seed{device(), device(), device(), device(),
                           device(), device(), device(), device()};
        return std::mt19937_64(seed);
    }();
    std::array<unsigned char, 16> bytes{};
    {
        const std::lock_guard<std::mutex> lock(guard);
        for (size_t i = 0; i < 16; i += 8) {
            std::uint64_t word = engine();
            for (size_t k = 0; k < 8; ++k) {
                bytes[i + k] = static_cast<unsigned char>(word & 0xff);
                word >>= 8;
            }
        }
    }
    bytes[6] = static_cast<unsigned char>((bytes[6] & 0x0f) | 0x40);  // v4
    bytes[8] = static_cast<unsigned char>((bytes[8] & 0x3f) | 0x80);  // RFC
    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(36);
    for (size_t i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) out += '-';
        out += hex[bytes[i] >> 4];
        out += hex[bytes[i] & 0x0f];
    }
    return out;
}

std::string clean_user_name(std::string_view name) {
    // " ".join(text.split()): runs of white space become one space, none
    // at either end.
    std::string out;
    bool pending_space = false;
    for (const char c : name) {
        const bool space = c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
                           c == '\f' || c == '\v';
        if (space) {
            pending_space = !out.empty();
            continue;
        }
        if (pending_space) out += ' ';
        pending_space = false;
        out += c;
    }
    // At most 64 characters (not bytes): cut on a UTF-8 boundary.
    size_t characters = 0;
    size_t i = 0;
    while (i < out.size() && characters < 64) {
        const unsigned char lead = static_cast<unsigned char>(out[i]);
        i += lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        ++characters;
    }
    if (i < out.size()) out.resize(i);
    return out;
}

std::string utc_now() {
    const std::time_t now =
        std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
    const std::tm utc = utc_calendar(now);
    // Room for six ints of any length, which is what GCC checks for.
    char text[80];
    std::snprintf(text, sizeof text, "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, utc.tm_hour,
                  utc.tm_min, utc.tm_sec);
    return text;
}

Json stamp(std::string_view user) {
    const std::string name = clean_user_name(user);
    if (name.empty()) return nullptr;
    Json out = Json::object();
    out["by"] = name;
    out["at"] = utc_now();
    return out;
}

Json valid_attribution(const Json& data) {
    Json kept = Json::object();
    if (!data.is_object()) return kept;
    for (const auto& [key, value] : data.items()) {
        if (!value.is_object()) continue;
        const auto by = value.find("by");
        if (by == value.end() || !by->is_string() ||
            by->get_ref<const std::string&>().empty()) {
            continue;
        }
        Json entry = Json::object();
        entry["by"] = clean_user_name(by->get_ref<const std::string&>());
        const auto at = value.find("at");
        if (at != value.end() && at->is_string()) entry["at"] = *at;
        kept[key] = std::move(entry);
    }
    return kept;
}

}  // namespace geolabeller
