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
    return out;
}

// -- what the action says ----------------------------------------------------

std::string combined_file_name(std::string_view chosen) {
    std::string name(chosen);
    if (!ends_with(chosen, ".geolabel")) name += ".geolabel";
    return name;
}

std::string combined_summary(const Project& combined,
                             const std::string& duplicates_clause,
                             const std::string& output_name) {
    const auto line = [](const char* what, size_t count) {
        return std::string(kBullet) + " " + what + ": " +
               std::to_string(count) + "\n";
    };
    std::string text = "Successfully combined projects:\n\n";
    text += line("Classes", combined.classes.size());
    text += line("Images", combined.image_count());
    text += line("Labels", combined.label_count());
    text += line("Waypoints", combined.waypoints.size());
    text += line("Description presets", combined.descriptions.size());
    if (!duplicates_clause.empty()) {
        text += std::string(kBullet) + " Duplicates" + duplicates_clause + "\n";
    }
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
    outcome.summary =
        combined_summary(outcome.combined.project,
                         outcome.combined.duplicates.clause, output_name);
    outcome.status = combined_status(output_name);
    return outcome;
}

}  // namespace geolabeller
