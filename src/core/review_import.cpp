#include "core/review_import.h"

#include <algorithm>
#include <set>
#include <unordered_map>

#include "core/python_text.h"

namespace geolabeller {

namespace {

std::string plural(std::int64_t n, const char* word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

// text.split(" - "), as Python splits: "" is one empty part.
std::vector<std::string> segments(const std::string& text) {
    static const std::string separator = " - ";
    std::vector<std::string> parts;
    size_t from = 0;
    for (;;) {
        const size_t at = text.find(separator, from);
        if (at == std::string::npos) break;
        parts.push_back(text.substr(from, at - from));
        from = at + separator.size();
    }
    parts.push_back(text.substr(from));
    return parts;
}

bool contains(const std::vector<LabelId>& ids, LabelId id) {
    return std::find(ids.begin(), ids.end(), id) != ids.end();
}

// result.outcomes[key] = note: a key already there keeps its place.
void set_outcome(std::vector<std::pair<std::int64_t, Verdict>>& outcomes,
                 std::int64_t key, Verdict note) {
    for (auto& [have, verdict] : outcomes) {
        if (have == key) {
            verdict = std::move(note);
            return;
        }
    }
    outcomes.emplace_back(key, std::move(note));
}

void add_class_if_new(Project& project, const std::string& name) {
    if (std::find(project.classes.begin(), project.classes.end(), name) ==
        project.classes.end()) {
        project.classes.push_back(name);
    }
}

// _reclass: the label takes the class, if it has not got it - and the
// chip's description, if it has not got that.
void reclass(Label& old, const std::string& verdict, Project& project,
             const Json& stamp, VerdictImport& result,
             const std::string& description) {
    add_class_if_new(project, verdict);
    if (old.class_name != verdict) {
        old.class_name = verdict;
        if (!stamp.is_null()) old.attribution["class"] = stamp;
        ++result.labels_changed;
        result.count_class(verdict);
    }
    describe_label(old, description);
}

}  // namespace

void VerdictImport::count_class(const std::string& name) {
    for (auto& [have, count] : classes) {
        if (have == name) {
            ++count;
            return;
        }
    }
    classes.emplace_back(name, 1);
}

std::string VerdictImport::summary(const std::string& source) const {
    std::vector<std::string> parts;
    std::string head = plural(labels_added, "label") + " from " + source;
    if (!classes.empty()) {
        // By count, most first; ties in the order counted (a stable sort).
        std::vector<std::pair<std::string, std::int64_t>> sorted = classes;
        std::stable_sort(sorted.begin(), sorted.end(),
                         [](const auto& a, const auto& b) {
                             return -a.second < -b.second;
                         });
        std::string listed;
        for (const auto& [name, n] : sorted) {
            if (!listed.empty()) listed += ", ";
            listed += std::to_string(n) + " " + name;
        }
        head += " (" + listed + ")";
    }
    parts.push_back(head);
    if (ignored != 0) parts.push_back(std::to_string(ignored) + " ignored");
    if (adopted != 0) {
        parts.push_back(std::to_string(adopted) + " onto label" +
                        (adopted == 1 ? "" : "s") + " already there");
    }
    if (as_new != 0) {
        parts.push_back(std::to_string(as_new) + " as new label" +
                        (as_new == 1 ? "" : "s") + " beside one");
    }
    if (labels_changed != 0) {
        parts.push_back(plural(labels_changed, "label") + " changed");
    }
    if (labels_removed != 0) {
        parts.push_back(std::to_string(labels_removed) + " removed");
    }
    if (labels_moved != 0) {
        parts.push_back(std::to_string(labels_moved) + " moved");
    }
    if (skipped != 0) {
        parts.push_back(std::to_string(skipped) + " skipped, their image gone");
    }
    std::string text;
    for (const std::string& part : parts) {
        if (!text.empty()) text += "; ";
        text += part;
    }
    return text;
}

std::string description_for(const Chip& chip, const std::string& source) {
    std::string text = called(chip);
    if (!source.empty()) text += ", " + source;
    if (!chip.description.empty()) text += " - " + chip.description;
    return text;
}

void describe_label(Label& label, const std::string& description) {
    const std::string wanted = python_strip(description);
    if (wanted.empty()) return;
    const std::string folded = python_casefold(wanted);
    for (const std::string& part : segments(label.description)) {
        if (python_casefold(python_strip(part)) == folded) return;
    }
    label.description =
        label.description.empty() ? wanted : label.description + " - " + wanted;
}

Verdict outcome_for(const Chip& chip, std::optional<LabelId> label_id,
                    const Json& stamp, const std::string& became) {
    Verdict note;
    note.image = chip.image_name;
    note.pixel_x = chip.source_x;
    note.pixel_y = chip.source_y;
    note.predicted = chip.predicted;
    note.score = chip.score;
    note.became = became;
    note.label_id = label_id;
    // stamp["by"] if stamp else "": a stamp is either null or both fields.
    if (stamp.is_object() && !stamp.empty()) {
        note.by = stamp.value("by", "");
        note.at = stamp.value("at", "");
    }
    note.group = chip.group;
    return note;
}

Label& label_for(Project& project, ImageEntry& image, const Chip& chip,
                 const std::string& source, const Json& stamp,
                 const std::string& verdict) {
    // No ground: 0.0 and 0.0, as the Python app gives the label.
    const std::optional<LatLon> ground =
        image.pixel_to_latlon(chip.pixel_x, chip.pixel_y);
    const double lat = ground ? ground->lat : 0.0;
    const double lon = ground ? ground->lon : 0.0;
    add_class_if_new(project, verdict);
    const std::string path = image.path;
    const std::string name = image.name;
    const std::string group = image.group;
    Label& label = project.add_label(verdict, chip.pixel_x, chip.pixel_y, lon,
                                     lat, name, group, path,
                                     description_for(chip, source));
    if (!stamp.is_null()) label.attribution["created"] = stamp;
    return label;
}

VerdictImport apply_verdicts(Project& project, const std::vector<Chip>& chips,
                            const std::string& source, const Json& stamp) {
    VerdictImport result;
    for (const Chip& chip : chips) {
        const Verdict* earlier = chip.reviewed_before() ? &*chip.earlier : nullptr;
        std::string verdict;
        if (!chip.verdict) {
            // Moved since the project last had it - the window's own test.
            // Against the file's centre, a chip put back on it was offered
            // for import and imported nothing.
            if (earlier == nullptr || !chip.moved_since_import() ||
                earlier->became == kIgnore) {
                continue;
            }
            verdict = earlier->became;      // only the centre moved
        } else {
            verdict = *chip.verdict;
        }
        ImageEntry* image = project.image(chip.image_path);
        if (image == nullptr) {
            ++result.skipped;
            continue;
        }
        std::optional<LabelId> label_id;
        if (earlier != nullptr) {
            Label* old = nullptr;
            if (earlier->label_id) {
                const Project::Found found = project.find_label(*earlier->label_id);
                // On another image of the same name: neither the label nor
                // the note is this chip's.
                if (found && found.image == image) old = found.label;
            }
            if (verdict == kIgnore) {
                if (old != nullptr) {
                    const LabelId id = old->id;
                    project.remove_label(id);
                    ++result.labels_removed;
                    result.removed_ids.push_back(id);
                }
                ++result.ignored;
            } else if (old != nullptr) {
                reclass(*old, verdict, project, stamp, result, chip.description);
                if (chip.moved_since_import() &&
                    (old->pixel_x != chip.pixel_x || old->pixel_y != chip.pixel_y)) {
                    old->pixel_x = chip.pixel_x;
                    old->pixel_y = chip.pixel_y;
                    if (const std::optional<LatLon> ground =
                            image->pixel_to_latlon(chip.pixel_x, chip.pixel_y)) {
                        old->lat = ground->lat;
                        old->lon = ground->lon;
                    }
                    if (!stamp.is_null()) old->attribution["position"] = stamp;
                    ++result.labels_moved;
                }
                label_id = old->id;
                result.label_ids.push_back(old->id);
                // Touched, changed or not: not one of the new.
                if (!contains(result.changed_ids, old->id)) {
                    result.changed_ids.push_back(old->id);
                }
            } else {
                const Label& label =
                    label_for(project, *image, chip, source, stamp, verdict);
                label_id = label.id;
                ++result.labels_added;
                result.count_class(verdict);
                result.label_ids.push_back(label.id);
            }
            set_outcome(result.outcomes, chip.key,
                        outcome_for(chip, label_id, stamp, verdict));
            continue;
        }
        if (verdict == kIgnore) {
            // On a chip labelled already the label stays as it is.
            ++result.ignored;
        } else if (chip.labelled_already() && !chip.as_new) {
            const Project::Found found =
                project.find_label(chip.nearest()->label_id);
            if (!found || found.image != image) {
                // Gone since the window looked: a new label after all.
                const Label& label =
                    label_for(project, *image, chip, source, stamp, verdict);
                label_id = label.id;
                ++result.labels_added;
                result.count_class(verdict);
                result.label_ids.push_back(label.id);
            } else {
                Label& old = *found.label;
                reclass(old, verdict, project, stamp, result, chip.description);
                label_id = old.id;
                ++result.adopted;
                result.label_ids.push_back(old.id);
                if (!contains(result.changed_ids, old.id)) {
                    result.changed_ids.push_back(old.id);
                }
            }
        } else {
            const Label& label =
                label_for(project, *image, chip, source, stamp, verdict);
            label_id = label.id;
            ++result.labels_added;
            result.count_class(verdict);
            result.label_ids.push_back(label.id);
            if (chip.labelled_already()) {
                ++result.as_new;
                result.as_new_ids.push_back(label.id);
            }
        }
        set_outcome(result.outcomes, chip.key,
                    outcome_for(chip, label_id, stamp, verdict));
    }
    return result;
}

std::int64_t name_kept_labels(VerdictImport& result, const Project& project,
                              const std::vector<Overlap>& overlaps,
                              const std::vector<LabelId>& removed_new) {
    const std::set<LabelId> removed(removed_new.begin(), removed_new.end());
    std::unordered_map<LabelId, LabelId> kept;
    for (const Overlap& overlap : overlaps) {
        if (removed.contains(overlap.new_id)) kept[overlap.new_id] = overlap.old_id;
    }
    std::int64_t changed = 0;
    for (auto& [key, note] : result.outcomes) {
        if (!note.label_id) continue;
        const auto found = kept.find(*note.label_id);
        if (found == kept.end() || project.image_of_label(found->second) == nullptr) {
            continue;
        }
        note.label_id = found->second;
        ++changed;
    }
    return changed;
}

}  // namespace geolabeller
