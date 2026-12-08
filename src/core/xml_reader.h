#pragma once

// Reading XML as the Python app reads it. The Python app parses a GPX
// file with xml.etree.ElementTree, which stands on the expat parser, and
// shows expat's own sentence when a file is not well-formed ("mismatched
// tag: line 3, column 2"). This reader gives the same elements for a
// document expat takes and the same sentence, line and column for one it
// refuses: it follows expat's tokens byte for byte, namespaces included.
//
// What it does not do is said by XmlUnsupported rather than guessed at:
// an entity declared in the document's own DOCTYPE, an attribute default
// declared there, an encoding that is not a table of 256 characters, and
// UTF-16 that is broken (half a character, half a surrogate pair), which
// is refused whole where expat reads as far as the break. Inside a
// DOCTYPE's internal subset the declarations are stepped over, not
// checked.

#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace geolabeller {

// One element, as ElementTree has it.
struct XmlElement {
    // "{namespace}name", or the name alone outside any namespace.
    std::string tag;
    // In the order written; a prefixed name as "{namespace}name". The
    // xmlns declarations are not among them.
    std::vector<std::pair<std::string, std::string>> attributes;
    // Element.text: the character data before the first child element.
    std::string text;
    // The index of the parent in the document's list; -1 for the root.
    int parent = -1;

    // The value of the attribute, or nullptr.
    const std::string* attribute(std::string_view key) const;
};

// The document is not well-formed. what() is the text of Python's
// xml.etree.ElementTree.ParseError for the same bytes.
class XmlParseError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The document uses something this reader leaves alone. what() is a
// clause to follow the file's name: "is in the encoding Shift_JIS, which
// is not read here".
class XmlUnsupported : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The elements of the document in document order, the root first
// (Element.iter()'s order).
std::vector<XmlElement> parse_xml(std::string_view bytes);

// A tag without its namespace.
std::string_view xml_local_name(std::string_view tag);

}  // namespace geolabeller
