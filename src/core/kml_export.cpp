#include "core/kml_export.h"

#include <algorithm>

#include "core/etree_writer.h"
#include "core/identity.h"
#include "core/python_text.h"
#include "core/version.h"

namespace geolabeller {

namespace {

constexpr const char* kNamespace = "http://www.opengis.net/kml/2.2";
constexpr const char* kIcon =
    "http://maps.google.com/mapfiles/kml/shapes/placemark_circle.png";
constexpr std::u32string_view kWhite = U"ffffff";

bool ascii_space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

bool hex_digit(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

// Would Python's int(text, 16) take this text? It reads more than six
// plain digits: padding, a sign, a "0x", an underscore between digits and
// the digits of any script all pass, and the colour is then cut from the
// text as it stands.
bool reads_as_hexadecimal(std::string_view text) {
    const std::string s = python_number_text(text);
    size_t i = 0;
    while (i < s.size() && ascii_space(s[i])) ++i;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
    if (i + 1 < s.size() && s[i] == '0' &&
        (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        i += 2;
        if (i < s.size() && s[i] == '_') ++i;
    }
    const size_t first = i;
    char previous = '\0';
    while (i < s.size() && (hex_digit(s[i]) || s[i] == '_')) {
        if (s[i] == '_' && (i == first || previous == '_')) return false;
        previous = s[i];
        ++i;
    }
    if (i == first || previous == '_') return false;
    while (i < s.size() && ascii_space(s[i])) ++i;
    return i == s.size();
}

std::string style_id(size_t index) {
    return "class-" + std::to_string(index);
}

void append_style(pugi::xml_node document, const std::string& id,
                  std::string_view rgb) {
    pugi::xml_node style = document.append_child("Style");
    style.append_attribute("id") = id.c_str();
    pugi::xml_node icon_style = style.append_child("IconStyle");
    append_text_element(icon_style, "color", kml_colour(rgb));
    append_text_element(icon_style, "scale", "1.0");
    pugi::xml_node icon = icon_style.append_child("Icon");
    append_text_element(icon, "href", kIcon);
    pugi::xml_node label_style = style.append_child("LabelStyle");
    append_text_element(label_style, "scale", "0.8");
}

// The text of one entry of a label's "created" attribution: str(value),
// or empty for a value Python counts as false.
std::string attributed(const Json* created, const char* key) {
    if (created == nullptr) return {};
    const auto found = created->find(key);
    if (found == created->end() || !python_truthy(*found)) return {};
    return python_str(*found);
}

}  // namespace

std::string kml_image_name(std::string_view path) {
    std::string p(path);
    std::replace(p.begin(), p.end(), '\\', '/');
    std::string_view rest = p;
    const auto upper = [](char c) {
        return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
    };
    if (p.size() >= 2 && p[0] == '/' && p[1] == '/') {
        // A share (//server/share/...) or a device (//?/C:/...): the
        // first two components after the slashes are the drive.
        std::string head = p.substr(0, 8);
        std::transform(head.begin(), head.end(), head.begin(), upper);
        const size_t start = head == "//?/UNC/" ? 8 : 2;
        const size_t first = p.find('/', start);
        if (first == std::string::npos) return {};
        const size_t second = p.find('/', first + 1);
        if (second == std::string::npos) return {};
        rest = rest.substr(second + 1);
    } else if (!p.empty() && p[0] == '/') {
        rest = rest.substr(1);
    } else if (!p.empty()) {
        // "X:" after one character, whatever the character.
        const auto lead = static_cast<unsigned char>(p[0]);
        const size_t one = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3
                                          : lead >= 0xC0 ? 2 : 1;
        if (p.size() > one && p[one] == ':') {
            rest = rest.substr(one + 1);
            if (!rest.empty() && rest[0] == '/') rest = rest.substr(1);
        }
    }
    std::string_view name;
    while (!rest.empty()) {
        const size_t cut = rest.find('/');
        const std::string_view part = rest.substr(0, cut);
        if (!part.empty() && part != ".") name = part;
        if (cut == std::string_view::npos) break;
        rest = rest.substr(cut + 1);
    }
    return std::string(name);
}

namespace {

// One label as a Placemark at ``ground``.
void append_placemark(pugi::xml_node folder, const ImageEntry& image,
                      const Label& label, const std::string& style,
                      LatLon ground) {
    pugi::xml_node mark = folder.append_child("Placemark");
    mark.append_attribute("id") = ("label-" + std::to_string(label.id)).c_str();
    append_text_element(mark, "name", xml_clean(label.class_name));
    if (!label.description.empty()) {
        append_text_element(mark, "description", xml_clean(label.description));
    }
    const Json* created = nullptr;
    if (label.attribution.is_object()) {
        const auto found = label.attribution.find("created");
        if (found != label.attribution.end() && found->is_object()) {
            created = &*found;
        }
    }
    const std::string when = attributed(created, "at");
    if (!when.empty()) {
        pugi::xml_node stamp = mark.append_child("TimeStamp");
        append_text_element(stamp, "when", xml_clean(when));
    }
    append_text_element(mark, "styleUrl", "#" + style);

    std::vector<std::pair<const char*, std::string>> rows = {
        {"class", label.class_name},
        {"image", kml_image_name(image.path)},
        {"group", image.group},
        {"pixel_x", python_fixed(label.pixel_x, 2)},
        {"pixel_y", python_fixed(label.pixel_y, 2)},
        {"label_id", std::to_string(label.id)},
        {"unique_id", label.unique_id},
        {"object_id", label.object_id},
    };
    if (label.length_m) {
        rows.emplace_back("length_m", python_fixed(*label.length_m, 2));
    }
    if (label.width_m) {
        rows.emplace_back("width_m", python_fixed(*label.width_m, 2));
    }
    if (label.orientation_deg) {
        rows.emplace_back("heading_deg",
                          python_fixed(*label.orientation_deg, 1));
    }
    if (label.confidence != 0) {
        rows.emplace_back("confidence", std::to_string(label.confidence));
    }
    if (!label.review.empty()) rows.emplace_back("review", label.review);
    const std::string by = attributed(created, "by");
    if (!by.empty()) rows.emplace_back("created_by", by);
    if (!when.empty()) rows.emplace_back("created_at", when);
    if (!label.description.empty()) {
        rows.emplace_back("description", label.description);
    }
    pugi::xml_node data = mark.append_child("ExtendedData");
    for (const auto& [key, value] : rows) {
        pugi::xml_node entry = data.append_child("Data");
        entry.append_attribute("name") = key;
        append_text_element(entry, "value", xml_clean(value));
    }
    pugi::xml_node point = mark.append_child("Point");
    append_text_element(point, "coordinates",
                        python_fixed(ground.lon, 8) + "," +
                            python_fixed(ground.lat, 8) + ",0");
}

}  // namespace

std::string KmlReport::summary() const {
    std::string out = std::to_string(written) +
                      (written == 1 ? " label" : " labels");
    if (!classes.empty()) {
        std::vector<std::pair<std::string, int>> ordered = classes;
        std::sort(ordered.begin(), ordered.end(),
                  [](const auto& a, const auto& b) {
                      if (a.second != b.second) return a.second > b.second;
                      return a.first < b.first;
                  });
        out += " (";
        for (size_t i = 0; i < ordered.size(); ++i) {
            if (i > 0) out += ", ";
            out += std::to_string(ordered[i].second) + " " + ordered[i].first;
        }
        out += ")";
    }
    if (no_ground != 0) {
        out += "; " + std::to_string(no_ground) + " without ground left out";
    }
    if (rejected != 0) {
        out += "; " + std::to_string(rejected) + " rejected left out";
    }
    return out;
}

std::string kml_colour(std::string_view rgb) {
    std::string_view text = rgb;
    while (!text.empty() && text.front() == '#') text.remove_prefix(1);
    std::u32string digits = code_points(text);
    if (rgb.empty() || digits.size() != 6 || !reads_as_hexadecimal(text)) {
        digits = kWhite;
    }
    // rrggbb as aabbggrr, in lower case.
    std::u32string swapped = U"ff";
    swapped += digits.substr(4, 2);
    swapped += digits.substr(2, 2);
    swapped += digits.substr(0, 2);
    for (char32_t& c : swapped) {
        if (c >= U'A' && c <= U'Z') c = static_cast<char32_t>(c - U'A' + U'a');
    }
    return utf8(swapped);
}

std::string kml_document(const Project& project, const KmlOptions& options,
                         KmlReport* report) {
    KmlReport counts;
    pugi::xml_document xml;
    pugi::xml_node root = xml.append_child("kml");
    root.append_attribute("xmlns") = kNamespace;
    pugi::xml_node document = root.append_child("Document");
    append_text_element(document, "name",
                        xml_clean(options.name.empty() ? "GeoLabeller labels"
                                                       : options.name));
    append_text_element(
        document, "description",
        std::string("Labels written by GeoLabeller ") +
            (options.app_version.empty() ? version() : options.app_version) +
            " on " + (options.created.empty() ? utc_now() : options.created));

    // A style for every class: the project's list, then any class only a
    // label names.
    std::vector<std::string> classes = project.classes;
    const auto class_index = [&](const std::string& name) {
        return static_cast<size_t>(
            std::find(classes.begin(), classes.end(), name) - classes.begin());
    };
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) {
            if (class_index(label.class_name) == classes.size()) {
                classes.push_back(label.class_name);
            }
        }
    }
    for (size_t i = 0; i < classes.size(); ++i) {
        const auto colour = options.colours.find(classes[i]);
        append_style(document, style_id(i),
                     colour == options.colours.end() ? std::string_view()
                                                     : colour->second);
    }

    std::vector<std::pair<std::string, pugi::xml_node>> folders;
    for (const auto& image : project.images()) {
        const bool grounded = image->affine && !image->crs_key().empty();
        std::vector<const Label*> labels;
        for (const Label& label : image->labels) labels.push_back(&label);
        std::stable_sort(labels.begin(), labels.end(),
                         [](const Label* a, const Label* b) {
                             return a->id < b->id;
                         });
        for (const Label* label : labels) {
            if (label->review == kReviewRejected) {
                ++counts.rejected;
                continue;
            }
            // Where the label is: its own lat / lon, or - for one that
            // came from a file without them - where its pixel is by the
            // image. On imagery without georeferencing a place of exactly
            // (0, 0) is the stand-in for "nowhere", not the Gulf of
            // Guinea.
            const auto ground = image->ground_of(*label);
            if (!ground ||
                (!grounded && ground->lat == 0.0 && ground->lon == 0.0)) {
                ++counts.no_ground;
                continue;
            }
            auto folder = std::find_if(
                folders.begin(), folders.end(), [&](const auto& entry) {
                    return entry.first == label->class_name;
                });
            if (folder == folders.end()) {
                pugi::xml_node made = document.append_child("Folder");
                append_text_element(made, "name",
                                    xml_clean(label->class_name));
                folders.emplace_back(label->class_name, made);
                counts.classes.emplace_back(label->class_name, 0);
                folder = folders.end() - 1;
            }
            append_placemark(folder->second, *image, *label,
                             style_id(class_index(label->class_name)),
                             *ground);
            ++counts.written;
            ++counts.classes[static_cast<size_t>(folder - folders.begin())]
                  .second;
        }
    }
    if (report != nullptr) *report = std::move(counts);
    return elementtree_text(xml);
}

KmlReport write_kml(const std::filesystem::path& file, const Project& project,
                    const KmlOptions& options) {
    KmlReport report;
    write_text_file(file, kml_document(project, options, &report));
    return report;
}

}  // namespace geolabeller
