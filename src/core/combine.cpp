#include "core/combine.h"

#include <set>
#include <unordered_set>

#include "core/canonical_path.h"
#include "core/paths.h"
#include "core/project_io.h"

namespace geolabeller {

namespace {

// U+2022, the bullet each line of the summary begins with.
constexpr const char* kBullet = "\xE2\x80\xA2";

bool ends_with(std::string_view text, std::string_view ending) {
    return text.size() >= ending.size() &&
           text.substr(text.size() - ending.size()) == ending;
}

}  // namespace

CombinedProjects combine_and_settle(const Project& first,
                                    const Project& second,
                                    const std::string& first_name,
                                    const std::string& second_name,
                                    const DuplicateOptions& options,
                                    const AskDuplicates& ask) {
    CombinedProjects out;
    out.project = combine_projects(first, second);
    std::unordered_set<LabelId> first_ids;
    for (const auto& image : first.images()) {
        for (const Label& label : image->labels) first_ids.insert(label.id);
    }
    std::set<LabelId> second_ids;
    for (const auto& image : out.project.images()) {
        for (const Label& label : image->labels) {
            if (first_ids.count(label.id) == 0) second_ids.insert(label.id);
        }
    }
    out.second_ids.assign(second_ids.begin(), second_ids.end());
    out.duplicates = settle_duplicates(out.project, out.second_ids, options,
                                       ask, first_name, second_name);
    out.waypoints_left_out = first.waypoints.size() +
                             second.waypoints.size() -
                             out.project.waypoints.size();
    return out;
}

// -- what the action says ----------------------------------------------------

std::string combined_file_name(std::string_view chosen) {
    std::string name(chosen);
    if (!ends_with(chosen, ".geolabel")) name += ".geolabel";
    return name;
}

std::string combined_summary(const CombinedProjects& combined,
                             const std::string& duplicates_clause,
                             const std::string& output_name) {
    const Project& project = combined.project;
    const auto line = [](const char* what, const std::string& value) {
        return std::string(kBullet) + " " + what + ": " + value + "\n";
    };
    const auto count = [&line](const char* what, size_t number) {
        return line(what, std::to_string(number));
    };
    std::string text = "Successfully combined projects:\n\n";
    text += count("Classes", project.classes.size());
    text += count("Images", project.image_count());
    text += count("Labels", project.label_count());
    // The second project's waypoints the first holds already are left
    // out; the box says how many (Python 2.11.7).
    std::string waypoints = std::to_string(project.waypoints.size());
    if (const size_t shared = combined.waypoints_left_out; shared > 0) {
        waypoints += " (" + std::to_string(shared) + " repeat" +
                     (shared == 1 ? "" : "s") +
                     " left out: the same place and name)";
    }
    text += line("Waypoints", waypoints);
    text += count("Description presets", project.descriptions.size());
    // The clause is written for the end of a sentence ("; 3 duplicates
    // dropped ..."); a line of its own reads "Duplicates: 3 duplicates
    // dropped ..." (Python 2.11.7).
    std::string_view duplicates = duplicates_clause;
    if (duplicates.starts_with("; ")) duplicates.remove_prefix(2);
    if (!duplicates.empty()) text += line("Duplicates", std::string(duplicates));
    text += "\nSaved to: " + output_name;
    return text;
}

std::string combined_status(const std::string& output_name) {
    return "Combined projects saved to " + output_name;
}

std::string combine_failed_text(const std::string& why) {
    return "Failed to combine projects: " + why;
}

CombineOutcome combine_project_files(const std::filesystem::path& first_file,
                                     const std::filesystem::path& second_file,
                                     const std::filesystem::path& output_file,
                                     const DuplicateOptions& options,
                                     const AskDuplicates& ask) {
    const Project first = load_project(first_file);
    const Project second = load_project(second_file);
    CombineOutcome outcome;
    outcome.combined =
        combine_and_settle(first, second, base_name(to_utf8(first_file)),
                           base_name(to_utf8(second_file)), options, ask);
    save_project(outcome.combined.project, output_file);
    const std::string output_name = base_name(to_utf8(output_file));
    outcome.summary = combined_summary(
        outcome.combined, outcome.combined.duplicates.clause, output_name);
    outcome.status = combined_status(output_name);
    return outcome;
}

}  // namespace geolabeller
