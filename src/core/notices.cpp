#include "core/notices.h"

#include <algorithm>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>

#include "core/paths.h"

namespace geolabeller {

namespace {

constexpr size_t kTabStop = 8;

bool is_blank(const std::string& line) {
    return line.find_first_not_of(' ') == std::string::npos;
}

}  // namespace

std::vector<std::string> notice_lines(std::string_view text) {
    // A byte order mark is not part of the text.
    if (text.substr(0, 3) == "\xEF\xBB\xBF") text.remove_prefix(3);
    std::vector<std::string> lines;
    std::string line;
    for (size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n') ++i;
            lines.push_back(std::move(line));
            line.clear();
        } else if (c == '\t') {
            line.append(kTabStop - line.size() % kTabStop, ' ');
        } else {
            line.push_back(c);
        }
    }
    if (!line.empty()) lines.push_back(std::move(line));
    while (!lines.empty() && is_blank(lines.back())) lines.pop_back();
    return lines;
}

std::vector<Notice> read_notices(const std::filesystem::path& folder) {
    std::vector<Notice> notices;
    std::error_code error;
    std::filesystem::directory_iterator files(folder, error);
    if (error) return notices;
    std::optional<Notice> list;
    for (const std::filesystem::directory_entry& entry : files) {
        std::error_code ignored;
        if (!entry.is_regular_file(ignored)) continue;
        const std::filesystem::path& file = entry.path();
        if (file.extension() != ".txt") continue;
        std::ifstream in(file, std::ios::binary);
        if (!in) continue;
        std::ostringstream text;
        text << in.rdbuf();
        Notice notice;
        notice.lines = notice_lines(text.str());
        if (to_utf8(file.filename()) == kNoticesListFile) {
            notice.name = kNoticesListName;
            list = std::move(notice);
        } else {
            notice.name = to_utf8(file.stem());
            notices.push_back(std::move(notice));
        }
    }
    // By name, whatever order the folder gave them in.
    std::sort(notices.begin(), notices.end(),
              [](const Notice& a, const Notice& b) { return a.name < b.name; });
    if (list) notices.insert(notices.begin(), std::move(*list));
    return notices;
}

std::string notice_text(const Notice& notice) {
    std::string text;
    for (const std::string& line : notice.lines) {
        text += line;
        text += '\n';
    }
    return text;
}

}  // namespace geolabeller
