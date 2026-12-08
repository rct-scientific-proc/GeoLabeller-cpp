#include "core/version.h"

namespace geolabeller {

const char* version() { return GEOLABELLER_VERSION; }

bool is_release_build() {
#ifdef GEOLABELLER_RELEASE
    return true;
#else
    return false;
#endif
}

std::string app_title() {
    if (is_release_build()) return std::string("GeoLabeller v") + version();
    return std::string("GeoLabeller (C++ draft ") + version() + ")";
}

}  // namespace geolabeller
