#include "app/ui.h"

// What goes between this project and other files: waypoints (GPX, or the
// waypoints of another project).

#include "app/file_dialogs.h"
#include "core/paths.h"
#include "core/version.h"
#include "core/waypoint_io.h"

namespace geolabeller::app {

namespace {

constexpr const char* kProjectDirKey = "recent/project_dir";
constexpr const char* kExportDirKey = "recent/export_dir";

std::string folder_of(const std::string& path) {
    return to_utf8(from_utf8(path).parent_path());
}

std::string name_of(const std::string& path) {
    return to_utf8(from_utf8(path).filename());
}

bool ends_with_extension(const std::string& path, std::string_view extension) {
    if (path.size() < extension.size()) return false;
    for (size_t i = 0; i < extension.size(); ++i) {
        const char a = path[path.size() - extension.size() + i];
        const char lower = a >= 'A' && a <= 'Z' ? static_cast<char>(a + 32) : a;
        if (lower != extension[i]) return false;
    }
    return true;
}

}  // namespace

// -- waypoints --------------------------------------------------------------------

void Ui::import_waypoints() {
    defer([this] {
        const auto path = ask_open_file(
            window_,
            {{"Waypoint files", "gpx,geolabel,json"},
             {"GPX files", "gpx"},
             {"GeoLabeller projects", "geolabel,json"}},
            settings_.text(kProjectDirKey));
        if (!path) return;
        settings_.set_text(kProjectDirKey, folder_of(*path));
        import_waypoints_file(*path);
    });
}

// Only what is new is added: a waypoint already in the project at that
// place, under that name (or unnamed in the file), is left as it is - so
// a file imported twice adds nothing the second time.
void Ui::import_waypoints_file(const std::string& path) {
    WaypointsRead read;
    try {
        read = read_waypoints(from_utf8(path));
    } catch (const WaypointFileError& problem) {
        message("Import Waypoints", problem.what());
        return;
    }
    WaypointImportPlan plan = plan_import(session_.project(), read.found);
    const std::string name = name_of(path);
    std::vector<std::string> notes;
    if (plan.already > 0) {
        notes.push_back(std::to_string(plan.already) +
                        " already in this project");
    }
    if (read.skipped > 0) {
        notes.push_back(std::to_string(read.skipped) +
                        (read.skipped == 1 ? " entry" : " entries") +
                        " without a usable position");
    }
    std::string left_out;
    for (size_t i = 0; i < notes.size(); ++i) {
        if (i != 0) left_out += ", ";
        left_out += notes[i];
    }
    if (plan.fresh.empty()) {
        message("Import Waypoints",
                read.found.empty() && read.skipped == 0
                    ? name + " holds no waypoints."
                    : "Nothing new in " + name + ": " + left_out + ".");
        return;
    }
    std::string question = "Add " + std::to_string(plan.fresh.size()) +
                           " waypoint(s) from " + name + "?";
    if (!notes.empty()) question += "\n\nLeft out: " + left_out + ".";
    ask("Import Waypoints", question, "Yes", "No",
        [this, path, name, fresh = std::move(plan.fresh),
         already = plan.already, skipped = read.skipped] {
            const int added = session_.import_waypoints(fresh, name);
            debug("waypoints imported: " + std::to_string(added) + " from " +
                  path + " (" + std::to_string(already) + " already here, " +
                  std::to_string(skipped) + " skipped)");
        });
}

void Ui::export_waypoints() {
    if (session_.project().waypoints.empty()) {
        message("Export Waypoints", "No waypoints to export.");
        return;
    }
    defer([this] {
        auto path = ask_save_file(window_, {{"GPX Files", "gpx"}},
                                  settings_.text(kExportDirKey),
                                  std::string("waypoints") + kGpxExtension);
        if (!path) return;
        settings_.set_text(kExportDirKey, folder_of(*path));
        if (!ends_with_extension(*path, kGpxExtension)) *path += kGpxExtension;
        write_gpx_file(*path);
    });
}

bool Ui::write_gpx_file(const std::string& path) {
    int count = 0;
    try {
        count = write_gpx(from_utf8(path), session_.project().waypoints);
    } catch (const std::exception& problem) {
        message("Export Waypoints",
                "Could not write " + path + ":\n" + problem.what());
        return false;
    }
    debug("waypoints exported: " + std::to_string(count) + " to " + path);
    session_.say("Exported " + std::to_string(count) + " waypoint(s) to " + path,
                 5000);
    return true;
}

}  // namespace geolabeller::app
