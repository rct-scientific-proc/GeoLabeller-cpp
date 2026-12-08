#include "core/file_seen.h"

#include <fstream>
#include <sstream>
#include <system_error>

#include "core/paths.h"
#include "core/sha256.h"

namespace geolabeller {

std::string file_key(const std::filesystem::path& file) {
    std::error_code failed;
    std::filesystem::path whole = std::filesystem::absolute(file, failed);
    if (failed) whole = file;
    whole = whole.lexically_normal();
    whole.make_preferred();
    std::string key = to_utf8(whole);
    // As the Python app's normcase: the letters of ASCII. Two spellings
    // that differ only in the case of other letters are taken for two
    // files, which costs a question not asked, never a wrong answer.
    for (char& c : key) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return key;
}

std::optional<FileSeen> file_state(const std::filesystem::path& file,
                                   const FileSeen* seen) {
    std::error_code failed;
    const std::uintmax_t size = std::filesystem::file_size(file, failed);
    if (failed) return std::nullopt;
    const auto written = std::filesystem::last_write_time(file, failed);
    if (failed) return std::nullopt;
    const std::int64_t modified =
        static_cast<std::int64_t>(written.time_since_epoch().count());
    if (seen != nullptr && seen->size == size && seen->modified == modified) {
        return *seen;
    }
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream bytes;
    bytes << in.rdbuf();
    if (in.bad()) return std::nullopt;
    FileSeen state;
    state.key = file_key(file);
    state.size = size;
    state.modified = modified;
    state.digest = sha256_hex(bytes.str());
    return state;
}

bool changed_since(const std::filesystem::path& file, FileSeen& seen) {
    const std::optional<FileSeen> now = file_state(file, &seen);
    if (!now) return false;
    if (now->digest == seen.digest) {
        seen = *now;
        return false;
    }
    return true;
}

}  // namespace geolabeller
