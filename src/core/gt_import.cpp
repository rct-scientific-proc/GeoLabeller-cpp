#include "core/gt_import.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

#include "core/geo.h"
#include "core/python_lower.h"
#include "core/relocate.h"

namespace geolabeller {

namespace {

constexpr const char* kNotLoadedNote = "no image of this name is loaded here";
constexpr const char* kNoMatchNote =
    "a file of this name is loaded here, but it does not match";
constexpr const char* kOtherCrsNote =
    "a file of this name is loaded here, but its coordinate system differs";
constexpr const char* kClaimedTwiceNote =
    "another image in the GT fits the same file here";

std::string plural(size_t n, const char* word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

std::string name_key(const std::string& path) {
    return python_lower(parse_path(path).name());
}

bool has_record(const ImageEntry& image) {
    return image.original_width != 0 || image.original_height != 0 ||
           !image.crs_key().empty();
}

// Both sides recorded a CRS, and not the same one.
bool crs_differs(const ImageEntry& local, const ImageEntry& gt_image) {
    const CrsKey here = local.crs_key();
    const CrsKey theirs = gt_image.crs_key();
    return !here.empty() && !theirs.empty() && here != theirs;
}

// What ``image``'s file says of itself, for an entry that recorded
// nothing: a stand-in with its size, transform and CRS. A CRS the map
// cannot place (a local grid) is left off, as the project holds such a
// file as a plain picture.
std::optional<ImageEntry> from_file(const ImageEntry& image,
                                    const HeaderReader& read_header) {
    if (!read_header) return std::nullopt;
    const std::optional<FileHeader> header = read_header(image.path);
    if (!header) return std::nullopt;
    ImageEntry probe;
    probe.path = image.path;
    probe.name = image.name;
    probe.group = image.group;
    probe.original_width = header->width;
    probe.original_height = header->height;
    if (!header->crs.empty() && CrsTransformer::get(header->crs) != nullptr) {
        // A file with a CRS and no transform of its own has the identity.
        probe.affine = header->affine.value_or(
            std::array<double, 6>{1.0, 0.0, 0.0, 0.0, 1.0, 0.0});
        if (header->crs.epsg) {
            probe.crs_epsg = header->crs.epsg;
        } else {
            probe.crs_wkt = header->crs.wkt;
        }
    }
    return probe;
}

struct Difference {
    // Why the image here is not the GT's image; null when it may be.
    const char* why = nullptr;
    // Its size, when it is the GT's image at another resolution.
    std::optional<ImageSize> other_size;
};

// Compared on what both projects recorded, without opening anything. A
// side that recorded nothing is not held against the other; an image here
// with no record of its own is checked against its file instead.
Difference difference(const ImageEntry& here, const ImageEntry& gt_image,
                      const HeaderReader& read_header) {
    const ImageEntry* local = &here;
    std::optional<ImageEntry> probe;
    if (!has_record(here)) {
        if (verify_candidate(here.path, gt_image, read_header)) return {};
        probe = from_file(here, read_header);
        if (!probe) return {kNoMatchNote, std::nullopt};
        local = &*probe;
    }
    if (local->original_width != 0 && gt_image.original_width != 0 &&
        local->original_height != 0 && gt_image.original_height != 0 &&
        (local->original_width != gt_image.original_width ||
         local->original_height != gt_image.original_height)) {
        // The same name at another size is the GT's image at another
        // resolution, unless the CRS says it is another file.
        if (crs_differs(*local, gt_image)) return {kOtherCrsNote, std::nullopt};
        return {nullptr,
                ImageSize{local->original_width, local->original_height}};
    }
    if (crs_differs(*local, gt_image)) return {kOtherCrsNote, std::nullopt};
    return {};
}

// What of an image's record an import can change.
struct Record {
    int width = 0;
    int height = 0;
    std::optional<std::array<double, 6>> affine;
    std::optional<int> crs_epsg;
    std::string crs_wkt;
    bool hard_negative_source = false;
    std::string location;
    bool operator==(const Record&) const = default;
};

Record record_of(const ImageEntry& image) {
    Record record;
    record.width = image.original_width;
    record.height = image.original_height;
    record.affine = image.affine;
    record.crs_epsg = image.crs_epsg;
    record.crs_wkt = image.crs_wkt;
    record.hard_negative_source = image.hard_negative_source;
    record.location = image.location;
    return record;
}

bool fills(const ImageEntry& local, const ImageEntry& gt_image) {
    return (gt_image.hard_negative_source && !local.hard_negative_source) ||
           (!gt_image.location.empty() && local.location.empty());
}

std::unordered_set<std::string> unique_ids(const Project& project) {
    std::unordered_set<std::string> ids;
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) ids.insert(label.unique_id);
    }
    return ids;
}

size_t mask_count(const Label& label) {
    return label.masks.is_array() ? label.masks.size() : 0;
}

// Python's min(max(value, 0.0), limit), which is not std::clamp: a value
// that is no number stays one, and -0.0 is not below 0.0.
double within(double value, double limit) {
    const double raised = 0.0 > value ? 0.0 : value;
    return limit < raised ? limit : raised;
}

// Python's math.isclose(a, b, rel_tol=1e-3).
bool close(double a, double b) {
    constexpr double tolerance = 1e-3;
    if (a == b) return true;
    if (std::isinf(a) || std::isinf(b)) return false;
    const double gap = std::fabs(b - a);
    return gap <= std::fabs(tolerance * b) || gap <= std::fabs(tolerance * a);
}

// The angle of a vector drawn from the origin to (columns, rows), as the
// Snippet Editor stores a heading: atan2(-rows, columns), rows growing
// downward, within (-pi, pi]. Unset for no vector at all.
std::optional<double> pixel_angle(double columns, double rows) {
    constexpr double pi = 3.141592653589793;
    if (columns == 0.0 && rows == 0.0) return std::nullopt;
    const double angle = std::atan2(-rows, columns);
    return angle <= -pi ? pi : angle;
}

// Put a label made on ``gt_image`` where it belongs on ``local``, the
// same image at another resolution. The position goes by ground where
// both images are georeferenced and by fraction of the image otherwise,
// and is kept inside the image. The true-north heading and everything
// measured in metres are the object's and stay.
void fit_label(Label& label, const ImageEntry& gt_image,
               const ImageEntry& local) {
    const double sx = static_cast<double>(local.original_width) /
                      static_cast<double>(gt_image.original_width);
    const double sy = static_cast<double>(local.original_height) /
                      static_cast<double>(gt_image.original_height);
    std::optional<std::array<double, 2>> pixel;
    if (local.georeferenced() && gt_image.georeferenced()) {
        if (const auto ground =
                gt_image.pixel_to_latlon(label.pixel_x, label.pixel_y)) {
            pixel = local.latlon_to_pixel(ground->lat, ground->lon);
        }
    }
    if (!pixel) pixel = {label.pixel_x * sx, label.pixel_y * sy};
    // Inside the image: 0 <= x < width is what every reader requires.
    label.pixel_x = within((*pixel)[0], local.original_width - 1e-6);
    label.pixel_y = within((*pixel)[1], local.original_height - 1e-6);
    if (const auto ground =
            local.pixel_to_latlon(label.pixel_x, label.pixel_y)) {
        label.lat = ground->lat;
        label.lon = ground->lon;
    }
    label.masks = Json::array();
    if (label.orientation_px_rad && !close(sx, sy)) {
        // The drawn vector, stretched as the image is.
        const double angle = *label.orientation_px_rad;
        label.orientation_px_rad =
            pixel_angle(std::cos(angle) * sx, -std::sin(angle) * sy);
    }
}

// ``first`` then ``second``, each text once, the first of it kept.
std::vector<std::string> merged(const std::vector<std::string>& first,
                                const std::vector<std::string>& second) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;
    for (const auto* list : {&first, &second}) {
        for (const std::string& text : *list) {
            if (seen.insert(text).second) out.push_back(text);
        }
    }
    return out;
}

bool contains(const std::vector<std::string>& list, const std::string& text) {
    return std::find(list.begin(), list.end(), text) != list.end();
}

// Python's f"{value:.3g}".
std::string three_digits(double value) {
    char text[64];
    std::snprintf(text, sizeof text, "%.3g", value);
    return text;
}

std::string size_text(const ImageSize& size) {
    return std::to_string(size.width) + "x" + std::to_string(size.height);
}

}  // namespace

// -- matching ------------------------------------------------------------------

const char* match_status_text(MatchStatus status) {
    switch (status) {
        case MatchStatus::Matched: return "Found";
        case MatchStatus::NotLoaded: return "Not loaded here";
        case MatchStatus::Mismatch: return "Different file";
        case MatchStatus::Ambiguous: return "Ambiguous";
    }
    return "";
}

double ImageMatch::scale() const {
    if (!gt_size || !local_size || gt_size->width == 0) return 1.0;
    return static_cast<double>(local_size->width) /
           static_cast<double>(gt_size->width);
}

std::string ImageMatch::name() const { return parse_path(gt_path).name(); }

std::vector<const ImageMatch*> ImportPlan::matched() const {
    std::vector<const ImageMatch*> out;
    for (const ImageMatch& match : matches) {
        if (match.status == MatchStatus::Matched) out.push_back(&match);
    }
    return out;
}

size_t ImportPlan::new_labels() const {
    size_t count = 0;
    for (const ImageMatch* match : matched()) count += match->new_labels;
    return count;
}

size_t ImportPlan::duplicate_labels() const {
    size_t count = 0;
    for (const ImageMatch* match : matched()) {
        count += match->labels - match->new_labels;
    }
    return count;
}

size_t ImportPlan::left_out_labels() const {
    size_t count = 0;
    for (const ImageMatch& match : matches) {
        if (match.status != MatchStatus::Matched) count += match.labels;
    }
    return count;
}

std::vector<const ImageMatch*> ImportPlan::rescaled() const {
    std::vector<const ImageMatch*> out;
    for (const ImageMatch* match : matched()) {
        if (match->rescaled()) out.push_back(match);
    }
    return out;
}

size_t ImportPlan::masks_left_out() const {
    size_t count = 0;
    for (const ImageMatch* match : rescaled()) count += match->masks_left_out;
    return count;
}

size_t ImportPlan::image_updates(const Project& current) const {
    if (gt == nullptr) return 0;
    size_t count = 0;
    for (const ImageMatch* match : matched()) {
        const ImageEntry* local = current.image(*match->local_path);
        const ImageEntry* gt_image = gt->image(match->gt_path);
        if (local != nullptr && gt_image != nullptr &&
            fills(*local, *gt_image)) {
            ++count;
        }
    }
    return count;
}

ImportPlan plan_import(const Project& current, const Project& gt,
                       const HeaderReader& read_header) {
    std::unordered_map<std::string, std::vector<const ImageEntry*>> by_name;
    for (const auto& image : current.images()) {
        by_name[name_key(image->path)].push_back(image.get());
    }
    const std::unordered_set<std::string> here = unique_ids(current);

    ImportPlan plan;
    plan.gt = &gt;
    for (const auto& gt_image : gt.images()) {
        ImageMatch& match = plan.matches.emplace_back();
        match.gt_path = gt_image->path;
        match.labels = gt_image->labels.size();
        const auto named = by_name.find(name_key(gt_image->path));
        if (named == by_name.end()) {
            match.note = kNotLoadedNote;
            continue;
        }

        struct Candidate {
            const ImageEntry* image;
            std::optional<ImageSize> other_size;
        };
        std::vector<Candidate> verified;
        const char* first_reason = nullptr;
        for (const ImageEntry* image : named->second) {
            const Difference found = difference(*image, *gt_image, read_header);
            if (found.why == nullptr) {
                verified.push_back({image, found.other_size});
            } else if (first_reason == nullptr) {
                first_reason = found.why;
            }
        }
        if (verified.empty()) {
            match.status = MatchStatus::Mismatch;
            match.note = first_reason;
            continue;
        }
        // The GT's own files and their mirror at another resolution both
        // loaded: the labels belong on the files they were made on.
        const auto same_size = static_cast<size_t>(std::count_if(
            verified.begin(), verified.end(),
            [](const Candidate& c) { return !c.other_size; }));
        if (same_size != 0 && same_size < verified.size()) {
            std::erase_if(verified,
                          [](const Candidate& c) { return bool(c.other_size); });
        }
        if (verified.size() > 1) {
            std::vector<int> scores;
            for (const Candidate& candidate : verified) {
                scores.push_back(
                    tail_overlap(candidate.image->path, gt_image->path));
            }
            const int best = *std::max_element(scores.begin(), scores.end());
            std::vector<Candidate> kept;
            for (size_t i = 0; i < verified.size(); ++i) {
                if (scores[i] == best) kept.push_back(verified[i]);
            }
            verified = std::move(kept);
        }
        if (verified.size() > 1) {
            match.status = MatchStatus::Ambiguous;
            match.note = std::to_string(verified.size()) +
                         " images loaded here fit equally well";
            continue;
        }
        match.status = MatchStatus::Matched;
        match.local_path = verified.front().image->path;
        if (verified.front().other_size) {
            match.local_size = verified.front().other_size;
            match.gt_size = ImageSize{gt_image->original_width,
                                      gt_image->original_height};
        }
    }

    // One image here, two GT images claiming it: whichever is right, the
    // other's labels would land on the wrong image.
    std::unordered_map<std::string, int> claims;
    for (const ImageMatch& match : plan.matches) {
        if (match.status == MatchStatus::Matched) ++claims[*match.local_path];
    }
    for (ImageMatch& match : plan.matches) {
        if (match.status != MatchStatus::Matched) continue;
        if (claims[*match.local_path] > 1) {
            match.status = MatchStatus::Ambiguous;
            match.local_path.reset();
            match.note = kClaimedTwiceNote;
        }
    }

    for (ImageMatch& match : plan.matches) {
        if (match.status != MatchStatus::Matched) continue;
        for (const Label& label : gt.image(match.gt_path)->labels) {
            if (here.count(label.unique_id) != 0) continue;
            ++match.new_labels;
            if (match.rescaled()) match.masks_left_out += mask_count(label);
        }
    }
    return plan;
}

// -- merging --------------------------------------------------------------------

ImportResult apply_import(Project& current, const ImportPlan& plan,
                          const HeaderReader& read_header) {
    ImportResult result;
    result.left_out = plan.left_out_labels();
    if (plan.gt == nullptr) return result;
    const Project& gt = *plan.gt;

    std::unordered_set<std::string> here = unique_ids(current);
    LabelId top = 0;
    for (const auto& image : current.images()) {
        for (const Label& label : image->labels) top = std::max(top, label.id);
    }
    LabelId next_id = std::max(current.next_id, top + 1);

    std::vector<std::string> used;      // class names, first used first
    for (const ImageMatch* match : plan.matched()) {
        const ImageEntry* gt_image = gt.image(match->gt_path);
        ImageEntry* local = current.image(*match->local_path);
        if (gt_image == nullptr || local == nullptr) continue;
        ++result.images;
        const Record before = record_of(*local);
        if (match->rescaled()) {
            ++result.rescaled_images;
            if (!has_record(*local)) {
                // It was matched on what its file says; the labels are
                // placed by that too, and the entry keeps it.
                if (const auto probe = from_file(*local, read_header)) {
                    local->original_width = probe->original_width;
                    local->original_height = probe->original_height;
                    local->affine = probe->affine;
                    local->crs_epsg = probe->crs_epsg;
                    local->crs_wkt = probe->crs_wkt;
                }
            }
        }
        for (const Label& label : gt_image->labels) {
            if (here.count(label.unique_id) != 0) {
                ++result.duplicates;
                continue;
            }
            Label placed = label;
            if (match->rescaled()) {
                result.masks_left_out += mask_count(placed);
                fit_label(placed, *gt_image, *local);
            }
            placed.id = next_id++;
            here.insert(placed.unique_id);
            if (!contains(used, placed.class_name)) {
                used.push_back(placed.class_name);
            }
            result.label_ids.push_back(placed.id);
            ++result.labels_added;
            current.put_label(local->path, std::move(placed));
        }
        if (gt_image->hard_negative_source) local->hard_negative_source = true;
        if (!gt_image->location.empty() && local->location.empty()) {
            local->location = gt_image->location;
        }
        if (record_of(*local) != before) {
            result.images_changed.push_back(local->path);
        }
    }
    current.next_id = next_id;

    // The GT's own class order, then any class a label used that its list
    // did not name.
    std::vector<std::string> ordered;
    for (const std::string& name : gt.classes) {
        if (contains(used, name)) ordered.push_back(name);
    }
    for (const std::string& name : used) {
        if (!contains(gt.classes, name)) ordered.push_back(name);
    }
    for (const std::string& name : ordered) {
        if (contains(current.classes, name)) continue;
        current.classes.push_back(name);
        result.classes_added.push_back(name);
    }

    std::vector<std::string> descriptions =
        merged(current.descriptions, gt.descriptions);
    result.descriptions_changed = descriptions != current.descriptions;
    current.descriptions = std::move(descriptions);
    std::vector<std::string> mask_names =
        merged(current.mask_names, gt.mask_names);
    result.mask_names_changed = mask_names != current.mask_names;
    current.mask_names = std::move(mask_names);
    return result;
}

EditScope import_edit_scope(const ImportPlan& plan) {
    EditScope scope;
    scope.all_labels = true;
    for (const ImageMatch* match : plan.matched()) {
        scope.images.push_back(*match->local_path);
    }
    scope.lists = {ProjectList::Classes, ProjectList::Descriptions,
                   ProjectList::MaskNames};
    return scope;
}

ImportOutcome import_ground_truth(Project& current, const ImportPlan& plan,
                                  const std::string& source_name,
                                  const DuplicateOptions& options,
                                  const AskDuplicates& ask,
                                  const HeaderReader& read_header) {
    ImportOutcome outcome;
    outcome.result = apply_import(current, plan, read_header);
    outcome.duplicates =
        settle_duplicates(current, outcome.result.label_ids, options, ask,
                          "Already here", source_name);
    outcome.message =
        import_message(outcome.result, source_name, outcome.duplicates.clause);
    return outcome;
}

// -- what the action and its preview say ----------------------------------------

std::string import_no_images_text() {
    return "No images are loaded yet. Load the imagery the ground truth was "
           "made on first (File > Add Directory...), then import it: its "
           "labels are matched to the loaded images by filename.";
}

std::string import_unreadable_text(const std::string& source_name,
                                   const std::string& why) {
    return "Could not read " + source_name +
           " as a ground truth or project file.\n\n" + why;
}

std::string import_no_labels_text(const std::string& source_name) {
    return source_name + " has no labels to import.";
}

std::string import_summary(const ImportPlan& plan,
                           const std::string& source_name) {
    const size_t total = plan.matches.size();
    const size_t found = plan.matched().size();
    std::vector<std::string> lines;
    lines.push_back("From " + source_name + ": " + std::to_string(found) +
                    " of " + std::to_string(total) + " images found here - " +
                    plural(plan.new_labels(), "new label") + " to add.");
    if (const size_t skipped = plan.duplicate_labels(); skipped != 0) {
        lines.push_back(plural(skipped, "label") +
                        " already in this project will be skipped.");
    }
    if (const size_t left_out = plan.left_out_labels(); left_out != 0) {
        lines.push_back(plural(left_out, "label") + " on " +
                        plural(total - found, "image") +
                        " that could not be matched will be left out (see "
                        "below).");
    }
    const bool any_not_loaded = std::any_of(
        plan.matches.begin(), plan.matches.end(), [](const ImageMatch& m) {
            return m.status == MatchStatus::NotLoaded;
        });
    if (any_not_loaded) {
        lines.push_back("For images not loaded here: load them, then import "
                        "this GT again - labels already imported are never "
                        "added twice.");
    }
    if (const size_t rescaled = plan.rescaled().size(); rescaled != 0) {
        std::string line = plural(rescaled, "image") + " here " +
                           (rescaled == 1 ? "is" : "are") +
                           " at another resolution than in the GT: each label "
                           "is put at the same place on the ground.";
        if (const size_t masks = plan.masks_left_out(); masks != 0) {
            line += " " + plural(masks, "mask") +
                    " painted at the GT's resolution will be left out, to be "
                    "redrawn.";
        }
        lines.push_back(std::move(line));
    }
    lines.push_back("Images are matched by filename and checked against the "
                    "coordinate system the GT recorded. One of another size "
                    "is taken to be the same imagery at another resolution - "
                    "check the sizes below are what you expect.");
    std::string summary;
    for (size_t i = 0; i < lines.size(); ++i) {
        if (i != 0) summary += "\n";
        summary += lines[i];
    }
    return summary;
}

std::vector<ImportRow> import_rows(const ImportPlan& plan) {
    std::vector<ImportRow> rows;
    rows.reserve(plan.matches.size());
    for (const ImageMatch& match : plan.matches) {
        ImportRow row;
        row.image = match.name();
        row.image_tooltip = "In the GT: " + match.gt_path;
        if (match.status == MatchStatus::Matched) {
            const size_t skipped = match.labels - match.new_labels;
            row.labels = std::to_string(match.new_labels) + " new";
            if (skipped != 0) {
                row.labels += ", " + std::to_string(skipped) + " already here";
            }
            row.where = *match.local_path;
            if (match.rescaled()) {
                row.where += "  -  " + size_text(*match.local_size) +
                             " here, " + size_text(*match.gt_size) +
                             " in the GT (x" + three_digits(match.scale()) +
                             ")";
                if (match.masks_left_out != 0) {
                    row.where +=
                        "; " + plural(match.masks_left_out, "mask") + " left out";
                }
            }
            row.result = match.rescaled() ? kFoundOtherResolution
                                          : match_status_text(match.status);
        } else {
            row.labels = std::to_string(match.labels);
            row.where = match.note;
            row.result = match_status_text(match.status);
        }
        rows.push_back(std::move(row));
    }
    return rows;
}

bool can_import(const ImportPlan& plan, const Project& current) {
    return plan.new_labels() != 0 || plan.image_updates(current) != 0;
}

std::string import_message(const ImportResult& result,
                           const std::string& source_name,
                           const std::string& duplicates_clause) {
    std::string message =
        "Imported " + plural(result.labels_added, "label") + " onto " +
        plural(result.images, "image") + " from " + source_name;
    if (result.duplicates != 0) {
        message += "; " + std::to_string(result.duplicates) + " already here";
    }
    message += duplicates_clause;
    if (result.left_out != 0) {
        message += "; " + std::to_string(result.left_out) +
                   " left out (images not loaded)";
    }
    if (result.rescaled_images != 0) {
        message += "; " + std::to_string(result.rescaled_images) +
                   " at another resolution here, placed by ground position";
    }
    if (result.masks_left_out != 0) {
        message += "; " + plural(result.masks_left_out, "mask") +
                   " left out, to be redrawn";
    }
    return message;
}

}  // namespace geolabeller
