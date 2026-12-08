#include "view/snippet_sections.h"

#include <algorithm>

#include "core/numbers.h"
#include "core/orientation_math.h"
#include "core/python_text.h"
#include "raster/display_read.h"
#include "view/snippet_grid.h"

namespace geolabeller::view {

namespace {

void changed(const SectionOut& out, LabelId id) {
    if (out.entry_changed) out.entry_changed(id);
}

std::vector<LabelId> ids_of(const std::vector<SnippetEntry*>& views) {
    std::vector<LabelId> ids;
    ids.reserve(views.size());
    for (const SnippetEntry* view : views) ids.push_back(view->label_id);
    return ids;
}

}  // namespace

// -- Notes ----------------------------------------------------------------------------

void NotesSection::show_entry(SnippetEntry* entry) {
    // A note still being typed belongs to the snippet it was typed on:
    // leaving the field stores it, but a note must not hang on the order
    // two events arrive in.
    if (description_typed) store_description();
    if (group_typed) store_group_id();
    id_ = entry != nullptr ? std::optional<LabelId>(entry->label_id)
                           : std::nullopt;
    fill();
}

void NotesSection::refresh(LabelId id) {
    if (held() != nullptr && held()->label_id == id) fill();
}

void NotesSection::fill() {
    // What is stored - leaving alone a field that already shows it, whose
    // place in the typing a refill would throw away.
    const std::string stored_description = held() ? held()->description : "";
    if (description != stored_description) {
        description = stored_description;
        description_typed = false;
    }
    const std::string stored_group = held() ? held()->group_id : "";
    if (group_id != stored_group) {
        group_id = stored_group;
        group_typed = false;
    }
}

void NotesSection::store_description() {
    if (held() == nullptr) return;
    const std::string text = python_strip(description);
    if (text == held()->description) return;
    held()->description = text;
    const LabelId id = held()->label_id;
    if (out_.description_changed) out_.description_changed(id, text);
    changed(out_, id);
}

void NotesSection::store_group_id() {
    if (held() == nullptr) return;
    const std::string text = python_strip(group_id);
    if (text == held()->group_id) return;
    held()->group_id = text;
    const LabelId id = held()->label_id;
    if (out_.group_id_changed) out_.group_id_changed(id, text);
    changed(out_, id);
}

// -- Orientation ---------------------------------------------------------------------

void OrientationSection::grid_line(LabelId id, double sx, double sy, double ex,
                                   double ey) {
    const SnippetEntry* entry = strip_.entry(id);
    if (entry == nullptr) return;
    double x0 = 0.0, y0 = 0.0;      // an unreadable file: the angle still holds
    const ImageEntry* image = geo_ ? geo_(entry->image_path) : nullptr;
    if (image != nullptr && image->original_width > 0 && image->original_height > 0) {
        const raster::Window frame =
            raster::snippet_frame(entry->pixel_x, entry->pixel_y, SnippetGrid::kCellPx,
                                  image->original_width, image->original_height);
        x0 = frame.x;
        y0 = frame.y;
    }
    orient_from_source_line(id, x0 + sx, y0 + sy, x0 + ex, y0 + ey);
}

void OrientationSection::orient_from_source_line(LabelId id, double col_start,
                                                 double row_start, double col_end,
                                                 double row_end) {
    SnippetEntry* entry = strip_.entry(id);
    if (entry == nullptr) return;
    const std::optional<double> rad =
        principal_angle_rad(col_start, row_start, col_end, row_end);
    if (!rad) return;
    const ImageEntry* image = geo_ ? geo_(entry->image_path) : nullptr;
    const std::optional<double> deg =
        image != nullptr
            ? true_heading_deg(col_start, row_start, col_end, row_end, *image)
            : std::nullopt;
    entry->orientation_px_rad = rad;
    entry->orientation_deg = deg;
    // Drawing by hand always wins, even over a carried heading.
    entry->orientation_derived = false;
    if (out_.orientation_changed) out_.orientation_changed(id, rad, deg, false);
    changed(out_, id);
    carry(*entry, deg);
}

void OrientationSection::carry(const SnippetEntry& source,
                               std::optional<double> deg) {
    // The ground heading is what linked labels share; each takes its own
    // pixel angle through its own image. A heading drawn by hand on a
    // linked label is never overwritten, and an image with no ground has
    // nothing to carry it through.
    if (!propagate || !deg || !source.linked) return;
    const std::string object_id = source.object_id;
    const LabelId source_id = source.label_id;
    for (SnippetEntry& entry : strip_.entries_for_edit()) {
        if (entry.object_id != object_id || entry.label_id == source_id) continue;
        if (entry.orientation_px_rad && !entry.orientation_derived) continue;
        const ImageEntry* image = geo_ ? geo_(entry.image_path) : nullptr;
        if (image == nullptr) continue;
        std::optional<LatLon> place;
        if (entry.lon && entry.lat) place = LatLon{*entry.lat, *entry.lon};
        const std::optional<double> rad = pixel_angle_from_heading(deg, place, *image);
        if (!rad) continue;
        entry.orientation_px_rad = rad;
        entry.orientation_deg = deg;
        entry.orientation_derived = true;
        if (out_.orientation_changed) {
            out_.orientation_changed(entry.label_id, rad, deg, true);
        }
        changed(out_, entry.label_id);
    }
}

void OrientationSection::clear(LabelId id) {
    SnippetEntry* entry = strip_.entry(id);
    if (entry == nullptr) return;
    entry->orientation_px_rad.reset();
    entry->orientation_deg.reset();
    entry->orientation_derived = false;
    if (out_.orientation_changed) {
        out_.orientation_changed(id, std::nullopt, std::nullopt, false);
    }
    changed(out_, id);
}

void OrientationSection::single_line(double sx, double sy, double ex, double ey,
                                     std::array<int, 2> corner) {
    if (held() == nullptr) return;
    orient_from_source_line(held()->label_id, corner[0] + sx, corner[1] + sy,
                            corner[0] + ex, corner[1] + ey);
}

void OrientationSection::clear_in_hand() {
    if (held() != nullptr) clear(held()->label_id);
}

std::string OrientationSection::readout() const {
    if (held() == nullptr) return "No snippet selected.";
    if (!held()->orientation_px_rad) return "No orientation yet.";
    // + 0.0: a due-right drag's -0.0 reads as 0.
    std::string text = fixed(*held()->orientation_px_rad + 0.0, 3);
    if (text.empty() || text[0] != '-') text = "+" + text;
    text += " rad   ";
    text += held()->orientation_deg
                ? fixed(*held()->orientation_deg, 1) + "\xC2\xB0 true"
                : std::string("no georeferencing: pixel angle only");
    if (held()->orientation_derived) {
        text += "\nPropagated from a linked label's heading.";
    }
    return text;
}

bool OrientationSection::can_clear() const {
    return held() != nullptr && held()->orientation_px_rad.has_value();
}

std::optional<LabelId> OrientationSection::in_hand() const {
    if (held() == nullptr) return std::nullopt;
    return held()->label_id;
}

std::optional<OrientationSection::Arrow> OrientationSection::arrow(
    std::array<int, 2> corner, bool shown) const {
    if (held() == nullptr || !held()->orientation_px_rad || !shown) return std::nullopt;
    return Arrow{*held()->orientation_px_rad, held()->orientation_derived,
                 held()->pixel_x - corner[0], held()->pixel_y - corner[1]};
}

// -- Size --------------------------------------------------------------------------------

namespace {

const char* target_name(SizeSection::Target target) {
    return target == SizeSection::Target::Length ? "Length" : "Width";
}

}  // namespace

const ImageEntry* SizeSection::image() const {
    if (held() == nullptr || !geo_) return nullptr;
    return geo_(held()->image_path);
}

void SizeSection::show_entry(SnippetEntry* entry, std::array<int, 2> corner) {
    id_ = entry != nullptr ? std::optional<LabelId>(entry->label_id)
                           : std::nullopt;
    corner_ = corner;
    // Pick up where this label was left: the width, once it has a length.
    if (entry != nullptr) {
        target_ = entry->length_m ? Target::Width : Target::Length;
    }
    live_.clear();
}

void SizeSection::refresh(LabelId id) {
    if (held() != nullptr && held()->label_id == id) live_.clear();
}

bool SizeSection::available() const {
    const ImageEntry* geo = image();
    return geo != nullptr && geo->affine.has_value();
}

void SizeSection::line_moved(double sx, double sy, double ex, double ey) {
    if (!(shown && available())) return;
    const std::optional<double> metres =
        ground_length_m(corner_[0] + sx, corner_[1] + sy, corner_[0] + ex,
                        corner_[1] + ey, *image());
    live_ = metres ? std::string(target_name(target_)) + ": " + fixed(*metres, 2) +
                         " m\xE2\x80\xA6"
                   : "";
}

void SizeSection::line_drawn(double sx, double sy, double ex, double ey) {
    if (!(shown && available())) return;
    const std::array<double, 4> line{corner_[0] + sx, corner_[1] + sy,
                                     corner_[0] + ex, corner_[1] + ey};
    const std::optional<double> metres =
        ground_length_m(line[0], line[1], line[2], line[3], *image());
    if (!metres) return;
    SnippetEntry& entry = *held();
    (target_ == Target::Length ? entry.length_m : entry.width_m) = metres;
    auto& drawn = drawn_[entry.label_id];
    const auto at = std::find_if(drawn.begin(), drawn.end(),
                                 [&](const auto& item) { return item.first == target_; });
    if (at != drawn.end()) {
        at->second = line;
    } else {
        drawn.emplace_back(target_, line);
    }
    // On to the width - and there it stays: a stray further drag corrects
    // the width rather than quietly replacing the length.
    target_ = Target::Width;
    commit(entry);
}

void SizeSection::clear() {
    if (!available()) return;
    SnippetEntry& entry = *held();
    if (!entry.length_m && !entry.width_m) return;
    entry.length_m.reset();
    entry.width_m.reset();
    drawn_.erase(entry.label_id);
    target_ = Target::Length;
    commit(entry);
}

void SizeSection::commit(SnippetEntry& entry) {
    // Out to the main window - to the labels of the same object as well,
    // when that is switched on.
    std::vector<SnippetEntry*> sized{&entry};
    if (share_with_linked && entry.linked) {
        for (SnippetEntry& other : strip_.entries_for_edit()) {
            if (other.label_id != entry.label_id && other.object_id == entry.object_id) {
                other.length_m = entry.length_m;
                other.width_m = entry.width_m;
                sized.push_back(&other);
            }
        }
    }
    live_.clear();
    for (const SnippetEntry* each : sized) {
        if (out_.size_changed) out_.size_changed(each->label_id, each->length_m, each->width_m);
        changed(out_, each->label_id);
    }
}

bool SizeSection::key(char letter) {
    if ((letter != 'L' && letter != 'W') || !available()) return false;
    target_ = letter == 'L' ? Target::Length : Target::Width;
    return true;
}

namespace {

std::string measured_text(const char* name, std::optional<double> value) {
    return std::string(name) + ": " +
           (value ? fixed(*value, 1) + " m" : std::string("not measured"));
}

}  // namespace

std::string SizeSection::length_text() const {
    return measured_text("Length", held() ? held()->length_m : std::nullopt);
}

std::string SizeSection::width_text() const {
    return measured_text("Width", held() ? held()->width_m : std::nullopt);
}

std::string SizeSection::note() const {
    if (held() != nullptr && !available()) {
        return "This image has no georeferencing, so there are no metres to "
               "measure.";
    }
    return "";
}

bool SizeSection::can_clear() const {
    return available() && (held()->length_m || held()->width_m);
}

std::vector<SizeSection::Line> SizeSection::lines() const {
    std::vector<Line> out;
    if (!shown || held() == nullptr) return out;
    const auto found = drawn_.find(held()->label_id);
    if (found == drawn_.end()) return out;
    for (const auto& [target, line] : found->second) {
        const std::optional<double> value =
            target == Target::Length ? held()->length_m : held()->width_m;
        if (!value) continue;
        out.push_back({line[0] - corner_[0], line[1] - corner_[1], line[2] - corner_[0],
                       line[3] - corner_[1],
                       std::string(target == Target::Length ? "L " : "W ") +
                           fixed(*value, 1) + " m"});
    }
    return out;
}

// -- Confidence ---------------------------------------------------------------------------

int ConfidenceSection::value() const {
    return held() == nullptr ? 0 : valid_confidence(Json(held()->confidence));
}

void ConfidenceSection::rate(int value) {
    if (held() == nullptr) return;
    if (value != 0 && valid_confidence(Json(value)) != value) return;
    const std::vector<SnippetEntry*> views = strip_.stands_for(held()->label_id);
    for (SnippetEntry* view : views) view->confidence = value;
    const std::vector<LabelId> ids = ids_of(views);
    if (ids.size() == 1) {
        if (out_.confidence_changed) out_.confidence_changed(ids[0], value);
        changed(out_, ids[0]);
    } else {
        if (out_.confidences_changed) out_.confidences_changed(ids, value);
        if (out_.entries_changed) out_.entries_changed(ids);
    }
}

bool ConfidenceSection::key(char letter) {
    if (letter < '0' || letter > '5') return false;
    const int rating = letter - '0';
    rate(rating);
    // Clearing is a second thought about this snippet, not the end of it -
    // and with nothing in hand there is nothing to leave.
    if (rating != 0 && held() != nullptr && advance && out_.advance_requested) {
        out_.advance_requested();
    }
    return true;
}

// -- Review ----------------------------------------------------------------------------------

std::string ReviewSection::status() const {
    return held() == nullptr ? "" : valid_review(Json(held()->review));
}

std::string ReviewSection::status_text() const {
    const std::string now = status();
    if (now == kReviewAccepted) return "Accepted";
    if (now == kReviewRejected) return "Rejected";
    if (now == kReviewRecheck) return "Look again";
    return "Not reviewed";
}

void ReviewSection::mark(const std::string& status) {
    if (held() == nullptr || valid_review(Json(status)) != status) return;
    const std::vector<SnippetEntry*> views = strip_.stands_for(held()->label_id);
    for (SnippetEntry* view : views) view->review = status;
    const std::vector<LabelId> ids = ids_of(views);
    if (ids.size() == 1) {
        if (out_.review_changed) out_.review_changed(ids[0], status);
        changed(out_, ids[0]);
    } else {
        if (out_.reviews_changed) out_.reviews_changed(ids, status);
        if (out_.entries_changed) out_.entries_changed(ids);
    }
}

std::vector<std::string> ReviewSection::removal_losses() const {
    std::vector<std::string> losses;
    if (held() == nullptr) return losses;
    const size_t masks = held()->masks.is_array() ? held()->masks.size() : 0;
    if (masks > 0) {
        losses.push_back("has " + std::to_string(masks) + " painted mask" +
                         (masks == 1 ? "" : "s"));
    }
    if (held()->linked) losses.push_back("is part of a linked object");
    return losses;
}

std::string ReviewSection::removal_question() const {
    if (held() == nullptr) return "";
    std::string joined;
    for (const std::string& loss : removal_losses()) {
        if (!joined.empty()) joined += " and ";
        joined += loss;
    }
    return "Label #" + std::to_string(held()->label_id) + " " + joined +
           ".\n\nRemove it from the project? Ctrl+Z puts it back.";
}

void ReviewSection::remove() {
    if (held() == nullptr) return;
    if (out_.remove_requested) out_.remove_requested(held()->label_id);
}

ReviewSection::KeyResult ReviewSection::key(char letter, bool delete_key) {
    if (delete_key) {
        if (held() == nullptr) return KeyResult::NotMine;
        if (!removal_losses().empty()) return KeyResult::AskRemove;
        remove();
        return KeyResult::Taken;
    }
    std::string status;
    if (letter == 'A') {
        status = kReviewAccepted;
    } else if (letter == 'X') {
        status = kReviewRejected;
    } else if (letter == 'F') {
        status = kReviewRecheck;
    } else {
        return KeyResult::NotMine;
    }
    mark(status);
    if (advance && out_.advance_requested) out_.advance_requested();
    return KeyResult::Taken;
}

// -- the five together ----------------------------------------------------------------

SnippetSections::SnippetSections(SnippetStrip& strip, SnippetGeoLookup geo)
    : strip_(strip),
      notes(strip, inner_),
      orientation(strip, inner_, geo),
      size(strip, inner_, geo),
      confidence(strip, inner_),
      review(strip, inner_) {
    inner_.orientation_changed = [this](LabelId id, std::optional<double> rad,
                                        std::optional<double> deg, bool derived) {
        if (out.orientation_changed) out.orientation_changed(id, rad, deg, derived);
    };
    inner_.size_changed = [this](LabelId id, std::optional<double> length,
                                 std::optional<double> width) {
        if (out.size_changed) out.size_changed(id, length, width);
    };
    inner_.confidence_changed = [this](LabelId id, int value) {
        if (out.confidence_changed) out.confidence_changed(id, value);
    };
    inner_.confidences_changed = [this](const std::vector<LabelId>& ids, int value) {
        if (out.confidences_changed) out.confidences_changed(ids, value);
    };
    inner_.review_changed = [this](LabelId id, const std::string& status) {
        if (out.review_changed) out.review_changed(id, status);
    };
    inner_.reviews_changed = [this](const std::vector<LabelId>& ids,
                                     const std::string& status) {
        if (out.reviews_changed) out.reviews_changed(ids, status);
    };
    inner_.remove_requested = [this](LabelId id) {
        if (out.remove_requested) out.remove_requested(id);
    };
    inner_.description_changed = [this](LabelId id, const std::string& text) {
        if (out.description_changed) out.description_changed(id, text);
    };
    inner_.group_id_changed = [this](LabelId id, const std::string& text) {
        if (out.group_id_changed) out.group_id_changed(id, text);
    };
    inner_.advance_requested = [this] {
        if (out.advance_requested) out.advance_requested();
    };
    inner_.entry_changed = [this](LabelId id) { edited({id}); };
    inner_.entries_changed = [this](const std::vector<LabelId>& ids) { edited(ids); };
}

void SnippetSections::show_entry(SnippetEntry* entry, std::array<int, 2> corner) {
    notes.show_entry(entry);
    orientation.show_entry(entry);
    size.show_entry(entry, corner);
    confidence.show_entry(entry);
    review.show_entry(entry);
}

void SnippetSections::edited(const std::vector<LabelId>& ids) {
    // Recount the list once, then let every section show the label again.
    if (ids.size() == 1) {
        strip_.refresh(ids[0]);
    } else {
        strip_.refresh_many(ids);
    }
    for (LabelId id : ids) {
        notes.refresh(id);
        size.refresh(id);
    }
    if (after_edit) after_edit(ids);
}

SnippetSections::KeyResult SnippetSections::key(char letter, bool delete_key,
                                                bool size_on, bool confidence_on,
                                                bool review_on) {
    if (size_on && !delete_key && size.key(letter)) return KeyResult::Taken;
    if (confidence_on && !delete_key && confidence.key(letter)) return KeyResult::Taken;
    if (review_on) {
        switch (review.key(letter, delete_key)) {
            case ReviewSection::KeyResult::Taken:
                return KeyResult::Taken;
            case ReviewSection::KeyResult::AskRemove:
                return KeyResult::AskRemove;
            case ReviewSection::KeyResult::NotMine:
                break;
        }
    }
    return KeyResult::NotMine;
}

}  // namespace geolabeller::view
