#include "core/review_source.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "core/hypot.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/python_lower.h"
#include "core/python_text.h"
#include "core/relocate.h"

namespace geolabeller {

namespace {

// min(max(value, 0.0), high), as Python's max and min work it out: a NaN
// stays a NaN, and -0.0 stays -0.0.
double inside(double value, double high) {
    const double low = 0.0 > value ? 0.0 : value;
    return high < low ? high : low;
}

// _first: the value under the first of ``keys`` the record has, whatever
// it is; null when it has none of them.
template <size_t N>
const Json* first(const Json& record, const std::array<const char*, N>& keys) {
    for (const char* key : keys) {
        const auto found = record.find(key);
        if (found != record.end()) return &*found;
    }
    return nullptr;
}

// _number: float(value) when that is a finite number.
std::optional<double> number(const Json* value) {
    if (value == nullptr) return std::nullopt;
    const std::optional<double> n = python_float_of(*value);
    if (!n || !std::isfinite(*n)) return std::nullopt;
    return n;
}

// _whole: a number above zero, rounded half to even (round()); 0 for one
// that rounds to it.
std::optional<double> whole(const Json* value) {
    const std::optional<double> n = number(value);
    if (!n || *n <= 0) return std::nullopt;
    return std::nearbyint(*n);
}

// _text: a string with something in it, stripped; anything else is "".
std::string words(const Json* value) {
    if (value == nullptr || !value->is_string()) return {};
    return python_strip(value->get_ref<const std::string&>());
}

// _some: a few of the names, and how many more.
std::string some(const std::map<std::string, std::int64_t>& names,
                 size_t limit = 4) {
    std::string text;
    size_t shown = 0;
    for (const auto& [name, count] : names) {
        if (shown == limit) break;
        if (shown != 0) text += ", ";
        text += name;
        ++shown;
    }
    const size_t more = names.size() - shown;
    if (more > 0) text += ", and " + std::to_string(more) + " more";
    return text;
}

std::int64_t count_of(const std::map<std::string, std::int64_t>& counts) {
    std::int64_t sum = 0;
    for (const auto& [name, count] : counts) sum += count;
    return sum;
}

std::string plural(std::int64_t n, const char* word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

std::string forward_slashes(std::string_view text) {
    std::string out(text);
    std::replace(out.begin(), out.end(), '\\', '/');
    return out;
}

// The kind of exception Python raises for what python_json_load refused.
std::string json_error_type(const std::string& text) {
    if (text.starts_with("'utf-8' codec can't decode")) {
        return "UnicodeDecodeError";
    }
    if (text.starts_with("Exceeds the limit")) return "ValueError";
    return "JSONDecodeError";
}

}  // namespace

std::string windows_file_name(std::string_view text) {
    return parse_path_as(forward_slashes(text), true).name();
}

std::string Candidate::name() const { return windows_file_name(image); }

std::string Near::describe() const {
    return class_name + ", " + python_fixed(distance, 0) + " px off";
}

double Chip::offset() const {
    return python_hypot(pixel_x - source_x, pixel_y - source_y);
}

void Chip::recenter(double x, double y) {
    if (image_width != 0 && image_height != 0) {
        x = inside(x, image_width - 1e-6);
        y = inside(y, image_height - 1e-6);
    }
    pixel_x = x;
    pixel_y = y;
}

// -- the report ---------------------------------------------------------------

std::int64_t MatchReport::rejected() const {
    return count_of(no_image) + count_of(ambiguous) + count_of(unreadable);
}

std::int64_t MatchReport::dropped() const { return count_of(unknown_class); }

std::string MatchReport::summary() const {
    std::vector<std::string> parts;
    parts.push_back(plural(matched, "chip") + " matched");
    if (dropped() != 0) {
        std::string names;
        for (const auto& [name, count] : unknown_class) {
            if (!names.empty()) names += ", ";
            names += name;
        }
        parts.push_back(std::to_string(dropped()) +
                        " of a class the project does not have (" + names +
                        ")");
    }
    if (!no_image.empty()) {
        parts.push_back(std::to_string(count_of(no_image)) + " on " +
                        plural(static_cast<std::int64_t>(no_image.size()),
                               "image") +
                        " not in the project (" + some(no_image) + ")");
    }
    if (!ambiguous.empty()) {
        parts.push_back(std::to_string(count_of(ambiguous)) +
                        " on a name the project holds more than once (" +
                        some(ambiguous) + ")");
    }
    if (!unreadable.empty()) {
        parts.push_back(std::to_string(count_of(unreadable)) +
                        " on an image whose size could not be read (" +
                        some(unreadable) + ")");
    }
    if (duplicates != 0) {
        parts.push_back(std::to_string(duplicates) + " given twice, folded");
    }
    if (malformed != 0) parts.push_back(plural(malformed, "record") + " unreadable");
    std::string text;
    for (const std::string& part : parts) {
        if (!text.empty()) text += "; ";
        text += part;
    }
    return text;
}

// -- reading ---------------------------------------------------------------------

ParsedCandidates parse_candidates(const Json& data) {
    const Json* records = &data;
    if (data.is_object()) {
        records = nullptr;
        for (const char* key : kReviewListKeys) {
            const auto found = data.find(key);
            if (found != data.end() && found->is_array()) {
                records = &*found;
                break;
            }
        }
        if (records == nullptr) {
            throw ReviewFileError("ValueError",
                                  "not a list of chips, and no list inside");
        }
    }
    if (!records->is_array()) {
        throw ReviewFileError("ValueError", "not a list of chips");
    }
    ParsedCandidates parsed;
    std::int64_t index = -1;
    for (const Json& record : *records) {
        ++index;
        if (!record.is_object()) {
            ++parsed.malformed;
            continue;
        }
        const Json* image = first(record, kReviewImageKeys);
        const std::optional<double> x = number(first(record, kReviewXKeys));
        const std::optional<double> y = number(first(record, kReviewYKeys));
        const Json* predicted = first(record, kReviewClassKeys);
        const std::optional<double> score =
            number(first(record, kReviewScoreKeys));
        if (image == nullptr || !image->is_string() ||
            python_strip(image->get_ref<const std::string&>()).empty() || !x ||
            !y || predicted == nullptr || !predicted->is_string() ||
            python_strip(predicted->get_ref<const std::string&>()).empty()) {
            ++parsed.malformed;
            continue;
        }
        Candidate candidate;
        candidate.index = index;
        candidate.image = python_strip(image->get_ref<const std::string&>());
        candidate.x = *x;
        candidate.y = *y;
        candidate.image_width = whole(first(record, kReviewWidthKeys));
        candidate.image_height = whole(first(record, kReviewHeightKeys));
        candidate.predicted =
            python_strip(predicted->get_ref<const std::string&>());
        candidate.score = score.value_or(0.0);
        try {
            candidate.review = outcome_from_record(record);
        } catch (const PythonOverflowError& error) {
            throw ReviewFileError("OverflowError", error.what());
        }
        for (const char* key : kReviewDescriptionKeys) {
            const auto found = record.find(key);
            candidate.description =
                words(found == record.end() ? nullptr : &*found);
            if (!candidate.description.empty()) break;
        }
        parsed.candidates.push_back(std::move(candidate));
    }
    return parsed;
}

ParsedCandidates read_candidates(const std::filesystem::path& path) {
    return parse_candidates(load_review_file(path));
}

Json load_review_file(const std::filesystem::path& path) {
    const std::string shown = python_repr(to_utf8(path));
    std::error_code error;
    if (!std::filesystem::exists(path, error)) {
        throw ReviewFileError("FileNotFoundError",
                              "[Errno 2] No such file or directory: " + shown);
    }
    // A folder is Python's PermissionError on Windows. (An ifstream never
    // opened is not failed: a folder read as no text, a JSONDecodeError,
    // until 2026-12-09.)
    std::ifstream in;
    if (!std::filesystem::is_directory(path, error)) {
        in.open(path, std::ios::binary);
    }
    if (!in.is_open() || !in) {
        throw ReviewFileError("PermissionError",
                              "[Errno 13] Permission denied: " + shown);
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    if (in.bad()) {
        throw ReviewFileError("OSError", "The file could not be read: " + shown);
    }
    try {
        return python_json_load(buffer.str());
    } catch (const PythonJsonError& failed) {
        throw ReviewFileError(json_error_type(failed.what()), failed.what());
    }
}

// -- matching -----------------------------------------------------------------------

int review_tail_overlap(std::string_view local_path, std::string_view given) {
    const auto split = [](std::string_view text) {
        std::vector<std::string> parts;
        std::string part;
        for (const char c : forward_slashes(text)) {
            if (c == '/') {
                parts.push_back(std::move(part));
                part.clear();
            } else {
                part += c;
            }
        }
        parts.push_back(std::move(part));
        return parts;
    };
    const std::vector<std::string> local = split(local_path);
    const std::vector<std::string> other = split(given);
    // The folders only, from the file's inward: zip(reversed(a[:-1]), ...).
    int shared = 0;
    size_t a = local.size() - 1;
    size_t b = other.size() - 1;
    while (a > 0 && b > 0) {
        --a;
        --b;
        if (python_lower(local[a]) != python_lower(other[b])) break;
        ++shared;
    }
    return shared;
}

MatchedChips match_candidates(const std::vector<Candidate>& candidates,
                              Project& project, std::int64_t malformed,
                              const ReviewSizeReader& size_of) {
    MatchedChips out;
    MatchReport& report = out.report;
    report.total = static_cast<std::int64_t>(candidates.size());
    report.malformed = malformed;
    const std::unordered_set<std::string> classes(project.classes.begin(),
                                                  project.classes.end());
    std::unordered_map<std::string, std::vector<ImageEntry*>> by_name;
    for (const auto& image : project.images()) {
        by_name[image_key(image->path)].push_back(image.get());
    }
    // The same chip twice - a file concatenated, a run repeated - would be
    // two labels at one spot; the first stays, the rest are counted. By the
    // image as the record writes it: by its file name alone, a chip on each
    // of two same-named images in two groups was one chip given twice.
    using Same = std::tuple<std::string, std::string, double, double,
                            std::optional<double>, std::optional<double>>;
    std::set<Same> seen;
    for (const Candidate& candidate : candidates) {
        if (!classes.contains(candidate.predicted)) {
            ++report.unknown_class[candidate.predicted];
            continue;
        }
        Same same{python_lower(forward_slashes(candidate.image)),
                  candidate.predicted,
                  round_decimal(candidate.x, 1),
                  round_decimal(candidate.y, 1),
                  candidate.image_width,
                  candidate.image_height};
        if (!seen.insert(std::move(same)).second) {
            ++report.duplicates;
            continue;
        }
        std::vector<ImageEntry*> found;
        if (const auto named = by_name.find(image_key(candidate.image));
            named != by_name.end()) {
            found = named->second;
        }
        if (found.empty()) {
            ++report.no_image[candidate.name()];
            continue;
        }
        if (found.size() > 1) {
            std::vector<int> scores;
            int best = 0;
            for (const ImageEntry* image : found) {
                scores.push_back(review_tail_overlap(image->path, candidate.image));
                best = std::max(best, scores.back());
            }
            std::vector<ImageEntry*> kept;
            for (size_t i = 0; i < found.size(); ++i) {
                if (scores[i] == best) kept.push_back(found[i]);
            }
            if (kept.size() > 1 || best == 0) {
                ++report.ambiguous[candidate.name()];
                continue;
            }
            found = std::move(kept);
        }
        ImageEntry& image = *found.front();
        // _image_size: the recorded size, else the file's - remembered, as
        // Add Directory would have: the next read is free.
        if (image.original_width == 0 || image.original_height == 0) {
            const std::optional<std::pair<int, int>> size =
                size_of ? size_of(image.path) : std::nullopt;
            if (!size) {
                ++report.unreadable[candidate.name()];
                continue;
            }
            image.original_width = size->first;
            image.original_height = size->second;
        }
        const int width = image.original_width;
        const int height = image.original_height;
        double px = candidate.x;
        double py = candidate.y;
        bool rescaled = false;
        if (candidate.image_width && *candidate.image_width != 0 &&
            candidate.image_height && *candidate.image_height != 0 &&
            (*candidate.image_width != width ||
             *candidate.image_height != height)) {
            px = candidate.x * static_cast<double>(width) / *candidate.image_width;
            py = candidate.y * static_cast<double>(height) / *candidate.image_height;
            rescaled = true;
        }
        // Inside the image: 0 <= x < width is what every reader needs.
        px = inside(px, width - 1e-6);
        py = inside(py, height - 1e-6);

        Chip chip;
        chip.key = candidate.index;
        chip.image_path = image.path;
        chip.image_name = windows_file_name(image.path);
        chip.group = image.group;
        chip.pixel_x = px;
        chip.pixel_y = py;
        chip.predicted = candidate.predicted;
        chip.score = candidate.score;
        chip.rescaled = rescaled;
        chip.image_width = width;
        chip.image_height = height;
        chip.source_x = px;
        chip.source_y = py;
        chip.anchor_x = px;
        chip.anchor_y = py;
        chip.file_x = candidate.x;
        chip.file_y = candidate.y;
        chip.description = candidate.description;
        if (candidate.review) {
            // The file's note: the chip was reviewed before.
            const ReviewNote& note = *candidate.review;
            Verdict earlier;
            earlier.image = chip.image_name;
            earlier.pixel_x = px;
            earlier.pixel_y = py;
            earlier.predicted = candidate.predicted;
            earlier.score = candidate.score;
            earlier.became = note.became;
            earlier.label_id = note.label_id;
            earlier.by = note.by;
            earlier.at = note.at;
            earlier.group = chip.group;
            earlier.label_x = note.label_x;
            earlier.label_y = note.label_y;
            earlier.source = note.source;
            chip.earlier = std::move(earlier);
        }
        out.chips.push_back(std::move(chip));
        ++report.matched;
    }
    return out;
}

std::string called(const Chip& chip) {
    return "model: " + chip.predicted + " " + python_fixed(chip.score, 2);
}

std::vector<std::pair<std::string, std::vector<const Chip*>>> by_class(
    const std::vector<Chip>& chips) {
    std::vector<const Chip*> sorted;
    sorted.reserve(chips.size());
    for (const Chip& chip : chips) sorted.push_back(&chip);
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const Chip* a, const Chip* b) {
                         if (-a->score != -b->score) return -a->score < -b->score;
                         return a->key < b->key;
                     });
    std::vector<std::pair<std::string, std::vector<const Chip*>>> grouped;
    std::unordered_map<std::string, size_t> where;
    for (const Chip* chip : sorted) {
        const auto [at, fresh] = where.try_emplace(chip->predicted, grouped.size());
        if (fresh) grouped.emplace_back(chip->predicted, std::vector<const Chip*>{});
        grouped[at->second].second.push_back(chip);
    }
    return grouped;
}

}  // namespace geolabeller
