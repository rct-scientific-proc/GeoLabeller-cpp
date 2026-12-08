#include "core/etree_writer.h"

#include <fstream>
#include <stdexcept>
#include <vector>

#include "core/paths.h"
#include "core/python_text.h"

namespace geolabeller {

namespace {

// ElementTree's _escape_cdata.
void append_text(std::string& out, std::string_view text) {
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        default: out += c; break;
        }
    }
}

// ElementTree's _escape_attrib.
void append_attribute_value(std::string& out, std::string_view text) {
    for (const char c : text) {
        switch (c) {
        case '&': out += "&amp;"; break;
        case '<': out += "&lt;"; break;
        case '>': out += "&gt;"; break;
        case '"': out += "&quot;"; break;
        case '\r': out += "&#13;"; break;
        case '\n': out += "&#10;"; break;
        case '\t': out += "&#09;"; break;
        default: out += c; break;
        }
    }
}

bool blank(const std::string& text) { return python_strip(text).empty(); }

void append_indentation(std::string& out, int level) {
    out += '\n';
    out.append(static_cast<size_t>(level) * 2, ' ');
}

bool is_text(const pugi::xml_node& node) {
    return node.type() == pugi::node_pcdata || node.type() == pugi::node_cdata;
}

void append_element(std::string& out, const pugi::xml_node& element,
                    int level) {
    out += '<';
    out += element.name();
    for (const pugi::xml_attribute& attribute : element.attributes()) {
        out += ' ';
        out += attribute.name();
        out += "=\"";
        append_attribute_value(out, attribute.value());
        out += '"';
    }

    // The text before the first child element, the child elements, and
    // the text after each (ElementTree's text and tails).
    std::string text;
    std::vector<pugi::xml_node> children;
    std::vector<std::string> tails;
    for (const pugi::xml_node& child : element.children()) {
        if (child.type() == pugi::node_element) {
            children.push_back(child);
            tails.emplace_back();
        } else if (is_text(child)) {
            (children.empty() ? text : tails.back()) += child.value();
        }
    }

    if (children.empty()) {
        if (text.empty()) {
            out += " />";
            return;
        }
        out += '>';
        append_text(out, text);
    } else {
        // ET.indent: white space alone between elements becomes a line
        // end and the indentation of what follows; other text is kept.
        out += '>';
        if (blank(text)) {
            append_indentation(out, level + 1);
        } else {
            append_text(out, text);
        }
        for (size_t i = 0; i < children.size(); ++i) {
            append_element(out, children[i], level + 1);
            if (blank(tails[i])) {
                const bool last = i + 1 == children.size();
                append_indentation(out, last ? level : level + 1);
            } else {
                append_text(out, tails[i]);
            }
        }
    }
    out += "</";
    out += element.name();
    out += '>';
}

}  // namespace

std::string xml_clean(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x20 || c == '\t' || c == '\n') out += c;
    }
    return out;
}

pugi::xml_node append_text_element(pugi::xml_node parent, const char* name,
                                   const std::string& text) {
    pugi::xml_node element = parent.append_child(name);
    if (!text.empty()) {
        element.append_child(pugi::node_pcdata).set_value(text.c_str());
    }
    return element;
}

std::string elementtree_text(const pugi::xml_document& document) {
    std::string out = "<?xml version='1.0' encoding='UTF-8'?>\n";
    append_element(out, document.document_element(), 0);
    return out;
}

void write_text_file(const std::filesystem::path& file,
                     std::string_view text) {
    std::string bytes;
    bytes.reserve(text.size() + text.size() / 16);
    for (const char c : text) {
        if (c == '\n') bytes += '\r';
        bytes += c;
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    if (out) {
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.flush();
    }
    if (!out) {
        throw std::runtime_error("The file could not be written: " +
                                 to_utf8(file));
    }
}

}  // namespace geolabeller
