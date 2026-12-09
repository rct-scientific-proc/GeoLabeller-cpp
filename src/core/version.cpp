#include "core/version.h"

namespace geolabeller {

const char* version() { return GEOLABELLER_VERSION; }

std::string app_title() { return std::string(kProductName) + " v" + version(); }

}  // namespace geolabeller
