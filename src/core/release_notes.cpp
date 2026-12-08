#include "core/release_notes.h"

#include <optional>

#include "core/python_text.h"

namespace geolabeller {

namespace {

using Text = std::u32string;
using TextView = std::u32string_view;

// text.splitlines(): the line ends Python knows, none of them kept.
std::vector<Text> split_lines(TextView text) {
    const auto ends_line = [](char32_t c) {
        return c == U'\n' || c == U'\r' || c == 0x0B || c == 0x0C ||
               c == 0x1C || c == 0x1D || c == 0x1E || c == 0x85 ||
               c == 0x2028 || c == 0x2029;
    };
    std::vector<Text> lines;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        if (!ends_line(text[i])) {
            ++i;
            continue;
        }
        lines.emplace_back(text.substr(start, i - start));
        if (text[i] == U'\r' && i + 1 < text.size() && text[i + 1] == U'\n') {
            ++i;
        }
        ++i;
        start = i;
    }
    if (start < text.size()) lines.emplace_back(text.substr(start));
    return lines;
}

Text rstrip(TextView text) {
    size_t end = text.size();
    while (end > 0 && python_is_space(text[end - 1])) --end;
    return Text(text.substr(0, end));
}

Text strip(TextView text) {
    size_t start = 0;
    while (start < text.size() && python_is_space(text[start])) ++start;
    return rstrip(text.substr(start));
}

bool is_digit(char32_t c) { return python_decimal_digit(c) >= 0; }

// "## 1.2.3 (2026-12-07)" or "## 1.2.3 (2026-12-07) - A title".
std::optional<Release> heading(const Text& line) {
    size_t at = 0;
    const auto literal = [&](TextView wanted) {
        if (line.compare(at, wanted.size(), wanted) != 0) return false;
        at += wanted.size();
        return true;
    };
    // At least ``least`` digits; no more than ``most`` are taken.
    const auto digits = [&](size_t least, size_t most) {
        size_t count = 0;
        while (at < line.size() && count < most && is_digit(line[at])) {
            ++at;
            ++count;
        }
        return count >= least;
    };
    const size_t any = Text::npos;

    if (!literal(U"## ")) return std::nullopt;
    const size_t version_start = at;
    if (!digits(1, any) || !literal(U".") || !digits(1, any) ||
        !literal(U".") || !digits(1, any)) {
        return std::nullopt;
    }
    const size_t version_end = at;
    if (!literal(U" (")) return std::nullopt;
    const size_t date_start = at;
    if (!digits(4, 4) || !literal(U"-") || !digits(2, 2) || !literal(U"-") ||
        !digits(2, 2)) {
        return std::nullopt;
    }
    const size_t date_end = at;
    if (!literal(U")")) return std::nullopt;

    Release release;
    release.version =
        utf8(TextView(line).substr(version_start, version_end - version_start));
    release.date = utf8(TextView(line).substr(date_start, date_end - date_start));
    if (at == line.size()) return release;
    // Anything after the date is " - " and a title, or this is no heading.
    if (!literal(U" - ") || at == line.size()) return std::nullopt;
    release.title = utf8(strip(TextView(line).substr(at)));
    return release;
}

// "* text", "- text" or "12. text": the text, or nothing for a line that
// starts no list item.
std::optional<Text> bullet(const Text& stripped) {
    size_t at = 0;
    if (!stripped.empty() && (stripped[0] == U'*' || stripped[0] == U'-')) {
        at = 1;
    } else {
        while (at < stripped.size() && is_digit(stripped[at])) ++at;
        if (at == 0 || at == stripped.size() || stripped[at] != U'.') {
            return std::nullopt;
        }
        ++at;
    }
    const size_t space = at;
    while (at < stripped.size() && python_is_space(stripped[at])) ++at;
    if (at == space) return std::nullopt;
    return stripped.substr(at);
}

std::string joined(const std::vector<Text>& parts) {
    Text whole;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i != 0) whole += U' ';
        whole += parts[i];
    }
    return utf8(whole);
}

// Paragraphs and lists. A blank line ends a paragraph; a line that starts
// a list item starts or goes on with a list, and the indented lines after
// it continue the item, across blank lines between items.
std::vector<NotesBlock> blocks_of(const std::vector<Text>& lines) {
    std::vector<NotesBlock> blocks;
    std::vector<Text> paragraph;
    std::optional<std::vector<std::vector<Text>>> items;

    const auto end_paragraph = [&] {
        if (paragraph.empty()) return;
        NotesBlock block;
        block.text = joined(paragraph);
        blocks.push_back(std::move(block));
        paragraph.clear();
    };
    const auto end_list = [&] {
        if (items && !items->empty()) {
            NotesBlock block;
            block.list = true;
            for (const std::vector<Text>& item : *items) {
                block.items.push_back(joined(item));
            }
            blocks.push_back(std::move(block));
        }
        items.reset();
    };

    for (const Text& raw : lines) {
        const Text stripped = strip(raw);
        if (stripped.empty()) {
            end_paragraph();
            continue;
        }
        if (const std::optional<Text> text = bullet(stripped)) {
            end_paragraph();
            if (!items) items.emplace();
            items->push_back({*text});
        } else if (items && (raw[0] == U' ' || raw[0] == U'\t')) {
            items->back().push_back(stripped);      // an item's wrapped line
        } else {
            end_list();
            paragraph.push_back(stripped);
        }
    }
    end_paragraph();
    end_list();
    return blocks;
}

}  // namespace

std::vector<Release> parse_release_notes(std::string_view text) {
    std::vector<Release> releases;
    std::vector<Text> lines;
    const auto close = [&] {
        if (!releases.empty()) releases.back().blocks = blocks_of(lines);
    };
    for (const Text& whole : split_lines(code_points(text))) {
        const Text line = rstrip(whole);
        if (std::optional<Release> release = heading(line)) {
            close();
            releases.push_back(std::move(*release));
            lines.clear();
        } else if (!releases.empty()) {
            lines.push_back(line);
        }
    }
    close();
    return releases;
}

}  // namespace geolabeller
