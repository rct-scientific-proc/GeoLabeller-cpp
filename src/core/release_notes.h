#pragma once

// Help > Release Notes: what changed in each release, newest first. The
// C++ counterpart of the reader in the Python app's app/release_notes.py
// (its window is not here).
//
// The notes are a text file shipped beside the program. They are read
// here and not handed to a Markdown reader: they are prose and "*" / "-"
// lists with wrapped lines, and they name code (_seat, label_x, <path>)
// that a Markdown reader would take for emphasis or markup.
//
// A release starts at a line "## 1.2.3 (2026-12-07)" or
// "## 1.2.3 (2026-12-07) - A title". What follows is paragraphs (ended by
// a blank line) and lists (an item starts "* ", "- " or "1. "; the
// indented lines after it continue it, across blank lines between items).

#include <string>
#include <string_view>
#include <vector>

namespace geolabeller {

struct NotesBlock {
    bool list = false;
    std::string text;                   // a paragraph
    std::vector<std::string> items;     // a list
    bool operator==(const NotesBlock&) const = default;
};

struct Release {
    std::string version;
    std::string date;
    std::string title;
    std::vector<NotesBlock> blocks;
    bool operator==(const Release&) const = default;
};

// The releases in the text, in its order. Lines before the first release
// heading belong to none and are passed over.
std::vector<Release> parse_release_notes(std::string_view text);

}  // namespace geolabeller
