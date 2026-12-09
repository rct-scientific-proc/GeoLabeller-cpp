#include "raster/h5_library.h"

#include <cctype>
#include <vector>

#include <lzf_filter.h>

namespace geolabeller::raster::h5 {

namespace {

std::recursive_mutex& library_lock() {
    static std::recursive_mutex lock;
    return lock;
}

void init_library() {
    static std::once_flag once;
    std::call_once(once, [] {
        H5open();
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
        register_lzf();
    });
}

herr_t note_entry(unsigned, const H5E_error2_t* entry, void* data) {
    auto* descriptions = static_cast<std::vector<std::string>*>(data);
    descriptions->push_back(entry->desc != nullptr ? entry->desc : "");
    return 0;
}

}  // namespace

Lock::Lock() : guard_(library_lock()) { init_library(); }

std::string error_message(const std::string& fallback) {
    std::vector<std::string> descriptions;
    H5Ewalk2(H5E_DEFAULT, H5E_WALK_DOWNWARD, note_entry, &descriptions);
    H5Eclear2(H5E_DEFAULT);
    if (descriptions.empty()) return fallback;
    std::string top = descriptions.front();
    for (char& c : top) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (!top.empty()) {
        top[0] = static_cast<char>(
            std::toupper(static_cast<unsigned char>(top[0])));
    }
    const std::string& bottom = descriptions.back();
    std::string message = top + " (" + bottom + ")";
    // An error the system gave a number to is raised as an OSError that
    // carries it: "[Errno 2] Unable to synchronously create file (...)".
    const std::string marker = "errno = ";
    const size_t at = bottom.find(marker);
    if (at != std::string::npos) {
        size_t end = at + marker.size();
        while (end < bottom.size() &&
               std::isdigit(static_cast<unsigned char>(bottom[end]))) {
            ++end;
        }
        const std::string number =
            bottom.substr(at + marker.size(), end - at - marker.size());
        if (!number.empty() && number != "0") {
            message = "[Errno " + number + "] " + message;
        }
    }
    return message;
}

}  // namespace geolabeller::raster::h5
