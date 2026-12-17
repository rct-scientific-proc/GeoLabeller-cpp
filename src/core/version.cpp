#include "core/version.h"

namespace geolabeller {

const char* version() { return GEOLABELLER_VERSION; }

std::string app_title() { return std::string(kProductName) + " v" + version(); }

std::string licence_missing_text(const std::string& file) {
    return file + " could not be read.\n\n" + kProductName +
           " is licensed under the " + kLicenceName +
           ", version 3 or (at your option) any later version:\n" + kLicenceUrl +
           "\n\nIts source code is at " + kSourceUrl + "\n";
}

}  // namespace geolabeller
