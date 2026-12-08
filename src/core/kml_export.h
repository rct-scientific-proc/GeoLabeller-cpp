#pragma once

// The labels as KML: Export > Labels (KML)... The C++ counterpart of the
// Python app's app/kml_export.py, and the file is the same file.
//
// KML 2.2 is what Google Earth, QGIS, ArcGIS and GDAL read. One Placemark
// per label with ground: a Folder per class, a Style per class in the
// project's marker colour, the class as the placemark's name, the label's
// own description as its description, and everything else known of it -
// image, group, pixel position, size, heading, confidence, review, who
// made it and when, the ids - as ExtendedData, so nothing of the label is
// lost on the way out.
//
// What is left out, and counted: a label on imagery without ground (no
// georeferencing and no position recorded), and a label rejected in the
// Snippet Editor, which the other exports leave out too.

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/project.h"

namespace geolabeller {

inline constexpr const char* kKmlExtension = ".kml";

// What an export came to.
struct KmlReport {
    int written = 0;
    int no_ground = 0;      // labels with no position on the ground
    int rejected = 0;       // labels rejected in review, left out
    // Class -> labels written, in the order the classes were first met.
    std::vector<std::pair<std::string, int>> classes;

    // "5 labels (2 barge, 2 rock, 1 vessel); 1 without ground left out;
    // 1 rejected left out": the classes by count, then by name.
    std::string summary() const;
};

struct KmlOptions {
    // Class name -> its marker colour as "#rrggbb" (the canvas's); white
    // for a class not given.
    std::map<std::string, std::string> colours;
    // The Document's name: the project file's, by the caller. Empty =
    // "GeoLabeller labels".
    std::string name;
    // The moment written into the file ("2026-12-07T21:30:05Z"); empty =
    // now. And the version of the app that wrote it; empty = this one's.
    std::string created;
    std::string app_version;
};

// A "#rrggbb" colour as KML writes it: aabbggrr, opaque. White for an
// empty text and for one that is not six hexadecimal digits.
std::string kml_colour(std::string_view rgb);

// The file name a placemark gives for its image: the last part of the
// path as Windows reads one (Python's PurePath(path).name there), which a
// drive, a share and a "." are not.
std::string kml_image_name(std::string_view path);

// The KML 2.2 document of the project's labels, line ends as "\n"; the
// counts go to ``report`` when one is given.
std::string kml_document(const Project& project, const KmlOptions& options = {},
                         KmlReport* report = nullptr);

// Write the document to ``file``; returns the counts. Throws
// std::runtime_error when the file cannot be written.
KmlReport write_kml(const std::filesystem::path& file, const Project& project,
                    const KmlOptions& options = {});

}  // namespace geolabeller
