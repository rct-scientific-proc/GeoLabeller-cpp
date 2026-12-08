#pragma once

// About > Third-Party Notices: the notices of the libraries the program is
// built from, as they ship in the licenses folder beside it
// (packaging/notices.cmake writes that folder: THIRD-PARTY-NOTICES.txt,
// which lists the libraries, and one text per library).

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace geolabeller {

struct Notice {
    std::string name;                   // "The list", or a library: "gdal"
    std::vector<std::string> lines;     // its text, one line each
    bool operator==(const Notice&) const = default;
};

// The name the list of libraries has in the folder.
inline constexpr const char* kNoticesListFile = "THIRD-PARTY-NOTICES.txt";
// And what it is called in the window.
inline constexpr const char* kNoticesListName = "The list";

// A text as its lines: either kind of line ending, a tab as spaces to the
// next eighth column, nothing kept of trailing blank lines.
std::vector<std::string> notice_lines(std::string_view text);

// Every notice in the folder: the list first, then each library's text by
// name. Empty when the folder is not there or holds none.
std::vector<Notice> read_notices(const std::filesystem::path& folder);

// A notice as one text, as Copy puts it on the clipboard.
std::string notice_text(const Notice& notice);

}  // namespace geolabeller
