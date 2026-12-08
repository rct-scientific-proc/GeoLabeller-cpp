#include "core/canonical_path.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace geolabeller {

namespace {

// Python's ntpath.splitroot on a path whose separators are all backslashes:
// the drive ("C:", "\\server\share"), the root ("\" or "") and the rest.
struct Split {
    std::string drive;
    std::string root;
    std::string rest;
};

Split split_root(const std::string& p) {
    const auto at = [&](size_t i) { return i < p.size() ? p[i] : '\0'; };
    if (at(0) == '\\') {
        if (at(1) == '\\') {
            // \\server\share\..., \\?\UNC\server\share\..., \\.\device\...
            std::string head = p.substr(0, 8);
            std::transform(head.begin(), head.end(), head.begin(),
                           [](unsigned char c) {
                               return static_cast<char>(std::toupper(c));
                           });
            const size_t start = head == "\\\\?\\UNC\\" ? 8 : 2;
            const size_t index = p.find('\\', start);
            if (index == std::string::npos) return {p, "", ""};
            const size_t index2 = p.find('\\', index + 1);
            if (index2 == std::string::npos) return {p, "", ""};
            return {p.substr(0, index2), p.substr(index2, 1),
                    p.substr(index2 + 1)};
        }
        return {"", p.substr(0, 1), p.substr(1)};       // \Windows
    }
    if (at(1) == ':') {
        if (at(2) == '\\') {
            return {p.substr(0, 2), p.substr(2, 1), p.substr(3)};
        }
        return {p.substr(0, 2), "", p.substr(2)};       // X:relative
    }
    return {"", "", p};
}

}  // namespace

std::string canonical_path(std::string_view path) {
    if (path.empty()) return {};
    std::string text(path);
    std::replace(text.begin(), text.end(), '/', '\\');
    const Split split = split_root(text);

    std::vector<std::string> parts;
    size_t begin = 0;
    for (;;) {
        const size_t end = split.rest.find('\\', begin);
        parts.push_back(split.rest.substr(
            begin, end == std::string::npos ? std::string::npos : end - begin));
        if (end == std::string::npos) break;
        begin = end + 1;
    }
    size_t i = 0;
    while (i < parts.size()) {
        if (parts[i].empty() || parts[i] == ".") {
            parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(i));
        } else if (parts[i] == "..") {
            if (i > 0 && parts[i - 1] != "..") {
                parts.erase(parts.begin() + static_cast<std::ptrdiff_t>(i - 1),
                            parts.begin() + static_cast<std::ptrdiff_t>(i + 1));
                --i;
            } else if (i == 0 && !split.root.empty()) {
                parts.erase(parts.begin());
            } else {
                ++i;
            }
        } else {
            ++i;
        }
    }
    std::string out = split.drive + split.root;
    if (out.empty() && parts.empty()) parts.push_back(".");
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k > 0) out += '\\';
        out += parts[k];
    }
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

std::string base_name(std::string_view path) {
    const size_t cut = path.find_last_of("/\\");
    return std::string(cut == std::string_view::npos ? path
                                                     : path.substr(cut + 1));
}

std::string stem(std::string_view path) {
    const std::string name = base_name(path);
    const size_t dot = name.find_last_of('.');
    // A leading dot is part of the name (".hidden"), as pathlib has it.
    if (dot == std::string::npos || dot == 0) return name;
    return name.substr(0, dot);
}

std::string extension_lower(std::string_view path) {
    const std::string name = base_name(path);
    const size_t dot = name.find_last_of('.');
    if (dot == std::string::npos || dot == 0) return {};
    std::string ext = name.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

}  // namespace geolabeller
