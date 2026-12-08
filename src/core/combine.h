#pragma once

// Combine Projects: two project files merged into a third. The logic of
// the Python app's labels.combine_projects and of the File menu action
// around it, with every sentence the action shows.
//
// The action asks for two project files and where to save, merges the two
// into a new project, settles the second project's labels that landed on
// the first's (File > Import Options..., duplicates.h), saves the result
// and says what it holds. The open project is not touched, so there is
// nothing to undo.

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "core/duplicates.h"
#include "core/project.h"

namespace geolabeller {

// The merge itself is project_io.h's combine_projects. The Python app
// copies each image through its file form where that copies the entry as
// it is; for projects read from files, which is all the action combines,
// the two give the same positions and the same saved file.

struct CombinedProjects {
    Project project;
    // The labels that came from the second project, by their new ids,
    // ascending: what was looked at for duplicates.
    std::vector<LabelId> second_ids;
    SettledDuplicates duplicates;
    // The second project's waypoints left out because the first holds
    // them already (combine_projects).
    size_t waypoints_left_out = 0;
};

// combine_projects, then the second project's labels that sit on the
// first's settled by ``options`` (``ask`` when the policy is to ask). The
// names are the two files' names, for the window that asks.
CombinedProjects combine_and_settle(const Project& first,
                                    const Project& second,
                                    const std::string& first_name,
                                    const std::string& second_name,
                                    const DuplicateOptions& options = {},
                                    const AskDuplicates& ask = {});

// -- what the action says ----------------------------------------------------

inline constexpr const char* kCombineFirstCaption =
    "Select First Project to Combine";
inline constexpr const char* kCombineSecondCaption =
    "Select Second Project to Combine";
inline constexpr const char* kCombineSaveCaption = "Save Combined Project As";
inline constexpr const char* kCombineOpenFilter =
    "GeoLabeller Project (*.geolabel);;All Files (*)";
inline constexpr const char* kCombineSaveFilter =
    "GeoLabeller Project (*.geolabel)";
inline constexpr const char* kCombinedTitle = "Projects Combined";
inline constexpr const char* kCombineErrorTitle = "Error";

// The chosen output path, with ".geolabel" added unless it ends so.
std::string combined_file_name(std::string_view chosen);

// What the "Projects Combined" box says of the project saved as
// ``output_name``; ``duplicates_clause`` is SettledDuplicates::clause, a
// clause for the end of a sentence ("; 3 duplicates dropped ..."), which
// the box gives a line of its own ("Duplicates: 3 duplicates dropped
// ...").
std::string combined_summary(const CombinedProjects& combined,
                             const std::string& duplicates_clause,
                             const std::string& output_name);
// The status bar's line.
std::string combined_status(const std::string& output_name);
// The error box; ``why`` is what the failure says of itself.
std::string combine_failed_text(const std::string& why);

struct CombineOutcome {
    CombinedProjects combined;
    std::string summary;            // for the box titled kCombinedTitle
    std::string status;             // for the status bar
};

// The whole action once the three files are chosen: both read, merged,
// duplicates settled, and the result saved to ``output_file`` as given
// (combined_file_name is the caller's to apply). Throws what reading and
// writing a project throw; the window shows combine_failed_text(what()).
CombineOutcome combine_project_files(const std::filesystem::path& first_file,
                                     const std::filesystem::path& second_file,
                                     const std::filesystem::path& output_file,
                                     const DuplicateOptions& options = {},
                                     const AskDuplicates& ask = {});

}  // namespace geolabeller
