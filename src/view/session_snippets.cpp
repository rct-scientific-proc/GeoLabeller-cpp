// Session: the edits the Snippet Editor (and Model Review, and Suggest
// Confidence Ratings) make to labels. Each is the Python app's
// MainWindow handler of the same edit: the same undo step, by name and
// by what it holds, the same attribution stamp, the same status line.

#include <algorithm>

#include "core/identity.h"
#include "core/numbers.h"
#include "core/python_text.h"
#include "view/session.h"
#include "view/snippet_entry.h"

namespace geolabeller::view {

namespace {

// Python's f"{value:+.3f}".
std::string signed_fixed(double value, int digits) {
    std::string text = fixed(value, digits);
    if (text.empty() || (text[0] != '-' && text[0] != '+')) text = "+" + text;
    return text;
}

// A mask without who made it and when.
Json without_stamp(const Json& mask) {
    if (!mask.is_object()) return mask;
    Json out = mask;
    out.erase("by");
    out.erase("at");
    return out;
}

// Python compares dicts whatever the order of their keys; an
// ordered_json compares its members in order.
bool same_value(const Json& a, const Json& b) {
    return nlohmann::json(a) == nlohmann::json(b);
}

std::string reviewed_text(std::string_view status) {
    if (status == kReviewAccepted) return "accepted";
    if (status == kReviewRejected) return "rejected - left out of exports";
    if (status == kReviewRecheck) return "flagged to look at again";
    return "back to not reviewed";
}

}  // namespace

void Session::set_labels_class(const std::vector<LabelId>& wanted_ids,
                               std::string_view class_name,
                               std::string_view which) {
    // MainWindow._reclass_labels.
    const std::string wanted = python_strip(class_name);
    std::vector<LabelId> ids;
    for (const LabelId id : wanted_ids) {
        if (project_.find_label(id) &&
            std::find(ids.begin(), ids.end(), id) == ids.end()) {
            ids.push_back(id);
        }
    }
    if (ids.empty() || wanted.empty()) return;
    const bool new_class =
        std::find(project_.classes.begin(), project_.classes.end(), wanted) ==
        project_.classes.end();
    if (new_class && wanted == kReservedClass) {
        say(std::string("'") + kReservedClass +
                "' is reserved for the HDF5 export's negatives and cannot "
                "be a class.",
            6000);
        // An editor that showed the name before asking shows the labels'
        // real classes again.
        touch();
        return;
    }
    std::vector<LabelId> changed;
    for (const LabelId id : ids) {
        if (project_.find_label(id).label->class_name != wanted) {
            changed.push_back(id);
        }
    }
    if (changed.empty()) return;            // it already had that class
    EditScope scope;
    scope.labels = ids;
    if (new_class) scope.lists = {ProjectList::Classes};
    record("Change class", scope, [&] {
        if (new_class) project_.add_class(wanted);
        for (const LabelId id : changed) {
            Label& label = *project_.find_label(id).label;
            label.class_name = wanted;
            stamp(label, "class");
        }
    });
    if (new_class) refresh_class_box();
    say((new_class ? "New class '" + wanted + "'. " : std::string()) +
            "Class changed to " + wanted +
            (changed.size() > 1 ? " on " + std::to_string(changed.size()) +
                                      " labels " + std::string(which)
                                : std::string()),
        4000);
}

void Session::set_label_size(LabelId id, std::optional<double> length_m,
                             std::optional<double> width_m) {
    // MainWindow._on_size_changed.
    if (!project_.find_label(id)) return;
    EditScope scope;
    scope.labels = {id};
    scope.coalesce = history_.turn_token();
    record("Set size", scope, [&] {
        Label& label = *project_.find_label(id).label;
        if (label.length_m == length_m && label.width_m == width_m) return;
        label.length_m = length_m;
        label.width_m = width_m;
        stamp(label, "size");
    });
    const std::string prefix = "Label #" + std::to_string(id) + ": ";
    say(!length_m && !width_m ? prefix + "size cleared"
                              : prefix + size_text(length_m, width_m),
        3000);
}

void Session::set_label_masks(LabelId id, const Json& masks) {
    // MainWindow._on_masks_changed and _attributed_masks.
    if (!project_.find_label(id)) return;
    EditScope scope;
    scope.labels = {id};
    record("Paint mask", scope, [&] {
        Label& label = *project_.find_label(id).label;
        // Each old mask by its name (null for none). The last of two masks
        // of one name is the one remembered, as a dict built from the list
        // keeps it.
        const auto name_of = [](const Json& mask) {
            return mask.is_object() && mask.contains("name") ? mask["name"]
                                                             : Json();
        };
        std::vector<std::pair<Json, const Json*>> previous;
        if (label.masks.is_array()) {
            for (const Json& mask : label.masks) {
                const Json name = name_of(mask);
                const auto it = std::find_if(
                    previous.begin(), previous.end(),
                    [&](const auto& entry) { return entry.first == name; });
                if (it == previous.end()) {
                    previous.emplace_back(name, &mask);
                } else {
                    it->second = &mask;
                }
            }
        }
        const Json made = geolabeller::stamp(user());
        Json result = Json::array();
        if (masks.is_array()) {
            for (const Json& given : masks) {
                Json mask = without_stamp(given);
                const Json name = name_of(given);
                const auto it = std::find_if(
                    previous.begin(), previous.end(),
                    [&](const auto& entry) { return entry.first == name; });
                const Json* old = it == previous.end() ? nullptr : it->second;
                if (old != nullptr && same_value(without_stamp(*old), mask)) {
                    for (const char* key : {"by", "at"}) {
                        if (old->is_object() && old->contains(key)) {
                            mask[key] = (*old)[key];
                        }
                    }
                } else if (!made.is_null() && mask.is_object()) {
                    mask["by"] = made["by"];
                    mask["at"] = made["at"];
                }
                result.push_back(std::move(mask));
            }
        }
        if (same_value(result, label.masks)) return;
        label.masks = std::move(result);
        stamp(label, "masks");
    });
    const auto found = project_.find_label(id);
    const size_t n = found.label->masks.is_array() ? found.label->masks.size()
                                                   : 0;
    say("Label #" + std::to_string(id) + ": " + std::to_string(n) +
            (n != 1 ? " masks" : " mask") + " stored",
        3000);
}

void Session::set_label_orientation(LabelId id, std::optional<double> px_rad,
                                    std::optional<double> deg, bool derived) {
    // MainWindow._on_orientation_changed.
    if (!project_.find_label(id)) return;
    EditScope scope;
    scope.labels = {id};
    scope.coalesce = history_.turn_token();
    record("Set orientation", scope, [&] {
        Label& label = *project_.find_label(id).label;
        const bool now_derived = derived && px_rad.has_value();
        if (label.orientation_px_rad == px_rad &&
            label.orientation_deg == deg &&
            label.orientation_derived == now_derived) {
            return;
        }
        label.orientation_px_rad = px_rad;
        label.orientation_deg = deg;
        label.orientation_derived = now_derived;
        stamp(label, "orientation");
    });
    if (!px_rad) {
        say("Orientation cleared for label #" + std::to_string(id), 3000);
        return;
    }
    const std::string heading =
        deg ? ", " + fixed(*deg, 1) + "\xC2\xB0 true" : std::string();
    say("Label #" + std::to_string(id) + " oriented: " +
            signed_fixed(*px_rad, 3) + " rad" + heading +
            (derived ? " (from linked label)" : ""),
        4000);
}

void Session::set_label_review(LabelId id, std::string_view status) {
    // MainWindow._on_review_changed.
    if (!project_.find_label(id)) return;
    if (valid_review(Json(std::string(status))) != status) return;
    EditScope scope;
    scope.labels = {id};
    record("Review label", scope, [&] {
        Label& label = *project_.find_label(id).label;
        if (label.review == status) return;
        label.review = std::string(status);
        stamp(label, "review");
    });
    say("Label #" + std::to_string(id) + " " + reviewed_text(status), 3000);
}

void Session::set_labels_review(const std::vector<LabelId>& wanted_ids,
                                std::string_view status) {
    // MainWindow._on_reviews_changed: one step for a page of the Grid.
    if (valid_review(Json(std::string(status))) != status) return;
    std::vector<LabelId> ids;
    for (const LabelId id : wanted_ids) {
        if (project_.find_label(id)) ids.push_back(id);
    }
    if (ids.empty()) return;
    EditScope scope;
    scope.labels = ids;
    record("Review labels", scope, [&] {
        for (const LabelId id : ids) {
            Label& label = *project_.find_label(id).label;
            if (label.review == status) continue;
            label.review = std::string(status);
            stamp(label, "review");
        }
    });
    const size_t n = ids.size();
    say(std::to_string(n) + (n != 1 ? " labels " : " label ") +
            reviewed_text(status),
        3000);
}

void Session::set_label_confidence(LabelId id, int value) {
    // MainWindow._on_confidence_changed.
    if (!project_.find_label(id)) return;
    if (value != 0 && valid_confidence(Json(value)) != value) return;
    EditScope scope;
    scope.labels = {id};
    record("Rate confidence", scope, [&] {
        Label& label = *project_.find_label(id).label;
        // By hand now, whatever it was: learned from.
        if (label.attribution.is_object()) {
            label.attribution.erase(kSuggestedKey);
        }
        if (label.confidence == value) return;
        label.confidence = value;
        stamp(label, "confidence");
    });
    say(value == 0 ? "Confidence cleared for label #" + std::to_string(id)
                   : "Label #" + std::to_string(id) + " rated " +
                         std::to_string(value) + " of 5",
        3000);
}

void Session::set_labels_confidence(const std::vector<LabelId>& wanted_ids,
                                    int value) {
    // MainWindow._on_confidences_changed: every view of an object, one step.
    if (value != 0 && valid_confidence(Json(value)) != value) return;
    std::vector<LabelId> ids;
    for (const LabelId id : wanted_ids) {
        if (project_.find_label(id)) ids.push_back(id);
    }
    if (ids.empty()) return;
    EditScope scope;
    scope.labels = ids;
    record("Rate confidence", scope, [&] {
        for (const LabelId id : ids) {
            Label& label = *project_.find_label(id).label;
            if (label.attribution.is_object()) {
                label.attribution.erase(kSuggestedKey);
            }
            if (label.confidence == value) continue;
            label.confidence = value;
            stamp(label, "confidence");
        }
    });
    const size_t n = ids.size();
    const std::string counted = std::to_string(n) + (n == 1 ? " label" : " labels");
    say(value == 0 ? "Confidence cleared for " + counted
                   : counted + " rated " + std::to_string(value) + " of 5",
        3000);
}

int Session::accept_suggested_confidence(
    const std::vector<std::pair<LabelId, int>>& ratings,
    const std::vector<LabelId>& corrected) {
    // MainWindow._accept_suggested_confidence: only labels not rated yet.
    std::vector<std::pair<LabelId, int>> todo;
    for (const auto& [id, rating] : ratings) {
        const auto found = project_.find_label(id);
        if (found && rating != 0 && valid_confidence(Json(rating)) == rating &&
            found.label->confidence == 0) {
            todo.emplace_back(id, rating);
        }
    }
    if (!todo.empty()) {
        EditScope scope;
        for (const auto& [id, rating] : todo) scope.labels.push_back(id);
        record("Accept suggested confidence", scope, [&] {
            for (const auto& [id, rating] : todo) {
                Label& label = *project_.find_label(id).label;
                label.confidence = rating;
                stamp(label, "confidence");
                if (!label.attribution.is_object()) {
                    label.attribution = Json::object();
                }
                if (std::find(corrected.begin(), corrected.end(), id) !=
                    corrected.end()) {
                    label.attribution.erase(kSuggestedKey);
                } else {
                    label.attribution[kSuggestedKey] =
                        Json{{"by", "model"}, {"at", utc_now()}};
                }
            }
        });
    }
    const size_t n = todo.size();
    say(n != 0 ? std::to_string(n) + " confidence rating" +
                     (n == 1 ? "" : "s") + " accepted"
               : "No rating accepted: those labels are rated already",
        4000);
    return static_cast<int>(n);
}

void Session::move_label_in_image(LabelId id, double pixel_x,
                                  double pixel_y) {
    // MainWindow._on_label_position_changed, then _on_label_move_requested
    // on the label's own image.
    const auto found = project_.find_label(id);
    if (!found) return;
    // The ground there - or, for an image that says nothing of the ground,
    // the placeholder the label has.
    const auto ground = found.image->pixel_to_latlon(pixel_x, pixel_y);
    const std::optional<double> lat =
        ground ? std::optional<double>(ground->lat) : found.label->lat;
    const std::optional<double> lon =
        ground ? std::optional<double>(ground->lon) : found.label->lon;
    const std::string name = found.image->name;
    const std::string group = found.image->group;
    EditScope scope;
    scope.labels = {id};
    record("Move label", scope, [&] {
        project_.move_label(id, pixel_x, pixel_y, lon, lat, {}, name, group);
        if (const auto moved = project_.find_label(id)) {
            stamp(*moved.label, "position");
        }
    });
    say("Moved label #" + std::to_string(id), 5000);
}

void Session::add_mask_name(const std::vector<std::string>& names) {
    // MainWindow._on_mask_names_changed.
    EditScope scope;
    scope.lists = {ProjectList::MaskNames};
    record("Add mask name", scope, [&] { project_.mask_names = names; });
}

void Session::add_class(std::string_view name) {
    // MainWindow._add_class_from_review.
    const std::string cleaned = clean_user_name(name);
    if (cleaned.empty() ||
        std::find(project_.classes.begin(), project_.classes.end(),
                  cleaned) != project_.classes.end()) {
        return;
    }
    EditScope scope;
    scope.lists = {ProjectList::Classes};
    record("Add class", scope,
           [&] { project_.classes.push_back(cleaned); });
    refresh_class_box();
}

}  // namespace geolabeller::view
