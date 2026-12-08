#pragma once

#include <string>
#include <string_view>

namespace geolabeller {

// SHA-256 as lowercase hex. The only hash the app uses: the Python app
// keys object colours and path identity on it, and MD5 / SHA-1 are refused
// on FIPS-enabled machines.
std::string sha256_hex(std::string_view text);

}  // namespace geolabeller
