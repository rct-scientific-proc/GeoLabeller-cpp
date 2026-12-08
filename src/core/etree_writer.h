#pragma once

// Writing XML the way the Python app writes it. The Python app builds its
// KML and GPX with xml.etree.ElementTree, indents the tree and writes it
// in text mode; the files written here are the same bytes: the declaration
// in single quotes, two spaces a level, "<name />" for an element with
// nothing in it, ElementTree's own escapes, no line end after the root.
//
// For the .cpp files of core only: the document is built with pugixml,
// which the rest of the program does not see.

#include <filesystem>
#include <string>
#include <string_view>

#include <pugixml.hpp>

namespace geolabeller {

// Text as XML can carry it: without the control characters below a space,
// tab and line feed aside (one such character in a name made a whole GPX
// file unreadable).
std::string xml_clean(std::string_view text);

// A child element of ``parent`` holding ``text``; no text node for an
// empty text, so the element is written "<name />".
pugi::xml_node append_text_element(pugi::xml_node parent, const char* name,
                                   const std::string& text);

// The document as ElementTree spells it after ET.indent(tree), declaration
// first, line ends as "\n". Elements, their attributes and their text are
// written; comments and processing instructions are not.
std::string elementtree_text(const pugi::xml_document& document);

// Write ``text`` as Python's open(path, "w") does on Windows: every "\n"
// as "\r\n". Throws std::runtime_error when the file cannot be written.
void write_text_file(const std::filesystem::path& file,
                     std::string_view text);

}  // namespace geolabeller
