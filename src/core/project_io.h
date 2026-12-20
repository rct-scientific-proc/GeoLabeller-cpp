#pragma once

// Reading and writing the .geolabel project file, format 5.4: the contract
// between this program and the Python app. A file written here is read by
// the Python app with nothing lost, and the other way round.
//
// The current format is read, and 5.3, which differs from it only in
// having no "group_splits". A project in an older format is opened and
// saved once in the Python app first.

#include <filesystem>
#include <stdexcept>
#include <string>

#include "core/json.h"
#include "core/project.h"

namespace geolabeller {

inline constexpr const char* kProjectFormat = "5.4";
// The oldest format read: every field of it is a field of the current one.
inline constexpr const char* kOldestProjectFormat = "5.3";

// The file cannot be taken in as a project. what() is the one sentence the
// user is shown, after "Failed to open project:".
class ProjectFileError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// The whole project as plain data, as Save writes it. The derived fields
// (corners_wgs84, geodesic_*) are included.
Json project_to_json(const Project& project);

// One image's entry, as project_to_json writes it.
Json image_to_json(const ImageEntry& image);

// A project from parsed data. Every field comes out as its declared type,
// or ProjectFileError names the image, the label and the field.
Project project_from_json(const Json& data);

// One image's entry read back (image_to_json's inverse).
ImageEntry image_from_json(const Json& data);

// Open, Import Ground Truth, Combine and the recovery restore all read
// through here. Throws ProjectFileError.
Project load_project(const std::filesystem::path& file);

// Written to a temporary file beside the destination and renamed over it,
// so the copy already on disk survives a failure part-way. Returns what
// was written. Throws std::runtime_error when the file cannot be written.
Json save_project(const Project& project, const std::filesystem::path& file);

// Write already-built data the same safe way (a recovery copy, a ground
// truth export). ``pretty`` = indented, as a project file is.
void write_json_file(const Json& data, const std::filesystem::path& file,
                     bool pretty = true);

// A fingerprint of everything the project would save: "are there unsaved
// changes?" is whether this differs from the fingerprint at the last save.
// The id counters are left out - they only ever rise, so an edit undone
// would otherwise leave the project changed for good. Pass ``data`` when
// project_to_json's result is already to hand.
std::string content_digest(const Project& project, const Json* data = nullptr);

// Merge two projects into a new one, taking everything from both. Neither
// input is changed; label ids that collide are renumbered (the second
// project's are shifted clear of the first's).
Project combine_projects(const Project& first, const Project& second);

}  // namespace geolabeller
