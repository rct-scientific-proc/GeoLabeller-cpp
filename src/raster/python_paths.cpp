#include "raster/python_paths.h"

#include <algorithm>

#include "core/paths.h"
#include "core/python_lower.h"

namespace geolabeller::raster::pypath {

namespace {

struct Split {
    std::string drive;
    std::string root;
    std::string rest;
};

std::string ascii_upper(std::string text) {
    for (char& c : text) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return text;
}

// How many bytes the first character of UTF-8 ``text`` takes.
size_t first_size(const std::string& text) {
    if (text.empty()) return 0;
    const auto lead = static_cast<unsigned char>(text[0]);
    size_t size = 1;
    if (lead >= 0xF0) {
        size = 4;
    } else if (lead >= 0xE0) {
        size = 3;
    } else if (lead >= 0xC0) {
        size = 2;
    }
    return std::min(size, text.size());
}

std::string backslashes(std::string path) {
    std::replace(path.begin(), path.end(), '/', '\\');
    return path;
}

// ntpath.splitroot() of a path whose separators are all "\".
Split split_root(const std::string& p) {
    if (!p.empty() && p[0] == '\\') {
        if (p.size() > 1 && p[1] == '\\') {
            // \\server\share, \\?\UNC\server\share, \\.\device
            const size_t start =
                ascii_upper(p.substr(0, 8)) == "\\\\?\\UNC\\" ? 8 : 2;
            const size_t index = p.find('\\', start);
            if (index == std::string::npos) return {p, "", ""};
            const size_t index2 = p.find('\\', index + 1);
            if (index2 == std::string::npos) return {p, "", ""};
            return {p.substr(0, index2), "\\", p.substr(index2 + 1)};
        }
        return {"", "\\", p.substr(1)};
    }
    const size_t first = first_size(p);
    if (first > 0 && p.size() > first && p[first] == ':') {
        const size_t after = first + 1;
        if (p.size() > after && p[after] == '\\') {
            return {p.substr(0, after), "\\", p.substr(after + 1)};
        }
        return {p.substr(0, after), "", p.substr(after)};
    }
    return {"", "", p};
}

std::vector<std::string> split_on(const std::string& text, char separator) {
    std::vector<std::string> parts;
    size_t begin = 0;
    while (true) {
        const size_t end = text.find(separator, begin);
        if (end == std::string::npos) {
            parts.push_back(text.substr(begin));
            return parts;
        }
        parts.push_back(text.substr(begin, end - begin));
        begin = end + 1;
    }
}

}  // namespace

std::string Parsed::name() const {
    return tail.empty() ? std::string() : tail.back();
}

Parsed parse_path(const std::string& path) {
    Parsed out;
    if (path.empty()) return out;
    Split split = split_root(backslashes(path));
    if (split.root.empty() && !split.drive.empty() &&
        split.drive.front() == '\\' && split.drive.back() != '\\') {
        const std::vector<std::string> parts = split_on(split.drive, '\\');
        const auto in_question_dot = [](const std::string& part) {
            return part.empty() || part == "?" || part == "." || part == "?.";
        };
        if ((parts.size() == 4 && !in_question_dot(parts[2])) ||
            parts.size() == 6) {
            split.root = "\\";      // //server/share, //?/unc/server/share
        }
    }
    out.drive = split.drive;
    out.root = split.root;
    for (std::string& part : split_on(split.rest, '\\')) {
        if (!part.empty() && part != ".") out.tail.push_back(std::move(part));
    }
    return out;
}

Parsed join_paths(const std::string& first,
                  const std::vector<std::string>& more) {
    // ntpath.join(first, *more), then the whole read as one path.
    Split joined = split_root(backslashes(first));
    for (const std::string& part : more) {
        Split next = split_root(backslashes(part));
        if (!next.root.empty()) {
            // A path from the root: it replaces what came before, the
            // drive too when it names one or there was none.
            if (!next.drive.empty() || joined.drive.empty()) {
                joined.drive = next.drive;
            }
            joined.root = next.root;
            joined.rest = next.rest;
            continue;
        }
        if (!next.drive.empty() && next.drive != joined.drive) {
            if (python_lower(next.drive) != python_lower(joined.drive)) {
                joined = next;      // another drive: the first is dropped
                continue;
            }
            joined.drive = next.drive;      // the same drive, other capitals
        }
        if (!joined.rest.empty() && joined.rest.back() != '\\') {
            joined.rest += '\\';
        }
        joined.rest += next.rest;
    }
    const bool bare_share = !joined.rest.empty() && joined.root.empty() &&
                            !joined.drive.empty() &&
                            joined.drive.back() != ':' &&
                            joined.drive.back() != '\\';
    return parse_path(bare_share
                          ? joined.drive + "\\" + joined.rest
                          : joined.drive + joined.root + joined.rest);
}

std::string as_native(const Parsed& path) {
    std::string text;
    for (const std::string& part : path.tail) {
        if (!text.empty()) text += '\\';
        text += part;
    }
    if (!path.drive.empty() || !path.root.empty()) {
        text = path.drive + path.root + text;
    } else if (!path.tail.empty()) {
        const std::string& first = path.tail.front();
        const size_t size = first_size(first);
        if (size > 0 && first.size() > size && first[size] == ':') {
            text = ".\\" + text;    // not to be read as a drive
        }
    }
    if (text.empty()) text = ".";
#ifndef _WIN32
    // Off Windows the system's own separator is "/", and a path written
    // with "\" would name no file: str(path) as Python gives it there.
    std::replace(text.begin(), text.end(), '\\', '/');
#endif
    return text;
}

std::string as_posix(const Parsed& path) {
    std::string text = as_native(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

std::pair<std::string, std::string> split_ext(const std::string& name) {
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos) {
        for (size_t i = 0; i < dot; ++i) {
            if (name[i] != '.') return {name.substr(0, dot), name.substr(dot)};
        }
    }
    return {name, ""};
}

std::string base_name(const std::string& path) {
    const std::string rest = split_root(backslashes(path)).rest;
    const size_t slash = rest.rfind('\\');
    return slash == std::string::npos ? rest : rest.substr(slash + 1);
}

std::string python_repr(const std::string& text) {
    const bool has_single = text.find('\'') != std::string::npos;
    const bool has_double = text.find('"') != std::string::npos;
    const char quote = (has_single && !has_double) ? '"' : '\'';
    std::string out(1, quote);
    for (const char c : text) {
        if (c == '\\' || c == quote) {
            out += '\\';
            out += c;
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\r') {
            out += "\\r";
        } else if (c == '\t') {
            out += "\\t";
        } else {
            out += c;
        }
    }
    out += quote;
    return out;
}

std::string os_error_text(const std::error_code& failure,
                          const std::string& path,
                          const std::string& second) {
    // The system's sentence without the full stop and line break it ends
    // with, as Python trims it.
    std::string sentence = failure.message();
    while (!sentence.empty() &&
           (static_cast<unsigned char>(sentence.back()) <= ' ' ||
            sentence.back() == '.')) {
        sentence.pop_back();
    }
    // Python words a path with "\" on Windows.
    const auto worded = [](std::string text) {
#ifdef _WIN32
        std::replace(text.begin(), text.end(), '/', '\\');
#endif
        return python_repr(text);
    };
#ifdef _WIN32
    std::string out = "[WinError " + std::to_string(failure.value()) + "] ";
#else
    std::string out = "[Errno " + std::to_string(failure.value()) + "] ";
#endif
    out += sentence + ": " + worded(path);
    if (!second.empty()) out += " -> " + worded(second);
    return out;
}

bool make_folders(const std::filesystem::path& folder, std::string& error) {
    std::error_code failure;
    if (std::filesystem::create_directory(folder, failure) || !failure) {
        return true;        // made, or there already
    }
    // No folder above it to make it in: the ones above first, then again.
    if (failure == std::errc::no_such_file_or_directory &&
        folder.has_parent_path() && folder.parent_path() != folder) {
        if (!make_folders(folder.parent_path(), error)) return false;
        std::error_code again;
        if (std::filesystem::create_directory(folder, again) || !again) {
            return true;
        }
        failure = again;
    }
    std::error_code ignored;
    if (std::filesystem::is_directory(folder, ignored)) return true;
    error = os_error_text(failure, to_utf8(folder));
    return false;
}

}  // namespace geolabeller::raster::pypath
