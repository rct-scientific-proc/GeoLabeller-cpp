#include "core/sha256.h"

#include <picosha2.h>

namespace geolabeller {

std::string sha256_hex(std::string_view text) {
    return picosha2::hash256_hex_string(text.begin(), text.end());
}

}  // namespace geolabeller
