#include "view/review_grid.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "core/class_order.h"
#include "core/identity.h"
#include "core/python_lower.h"
#include "core/python_text.h"
#include "core/review_labelled.h"
#include "core/review_rules.h"

namespace geolabeller::view {

namespace {

// The Show: list's first entries (VERDICT_FILTERS) and its standings
// (STANDING_FILTERS): each standing lists exactly those chips, whatever
// the Show boxes say.
const std::vector<std::pair<const char*, const char*>> kVerdictFilters = {
    {"All", "all"}, {"To look at", "todo"}, {"Labelled", "labelled"},
    {"Ignored", "ignored"}};
const std::vector<std::pair<const char*, const char*>> kStandingFilters = {
    {"Reviewed before", "reviewed"}, {"Changed", "changed"},
    {"Already in project", "already"}};
constexpr const char* kLabelledPrefix = "labelled:";

bool is_standing(const std::optional<std::string>& data) {
    if (!data) return false;
    for (const auto& [text, value] : kStandingFilters) {
        if (*data == value) return true;
    }
    return false;
}

std::string plural(std::int64_t n, const char* word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

// QDoubleSpinBox::setValue: held to the range, then rounded to the
// box's decimals as its text would show them.
double spin_value(double value, double low, double high) {
    value = std::min(std::max(value, low), high);
    return std::strtod(python_fixed(value, 2).c_str(), nullptr);
}

int int_spin(int value, int low, int high) {
    return std::min(std::max(value, low), high);
}

// text[:n] by code points, as Python slices a str.
std::string first_code_points(const std::string& text, size_t n) {
    const std::u32string points = code_points(text);
    if (points.size() <= n) return text;
    return utf8(std::u32string_view(points).substr(0, n));
}

const Project& empty_project() {
    static const Project none;
    return none;
}

}  // namespace

std::string review_key_hint(int index) {
    if (index < 9) return std::to_string(index + 1);
    if (index < 18) return "⇧" + std::to_string(index - 8);
    return " ";
}

std::string review_name_of(const std::string& class_name) {
    return class_name == kIgnore ? std::string("Ignore") : class_name;
}

std::string ReviewSuggestion::describe() const {
    std::string text = review_name_of(class_name) + " " + python_fixed(confidence, 2);
    std::vector<std::pair<std::string, double>> rest;
    for (const auto& [name, p] : probabilities) {
        if (name != class_name) rest.emplace_back(name, p);
    }
    // sorted(key=-p): stable, the dict's order among equals.
    std::stable_sort(rest.begin(), rest.end(), [](const auto& a, const auto& b) {
        return -a.second < -b.second;
    });
    if (!rest.empty()) {
        text += " (";
        for (size_t i = 0; i < rest.size(); ++i) {
            if (i) text += ", ";
            text += review_name_of(rest[i].first) + " " + python_fixed(rest[i].second, 2);
        }
        text += ")";
    }
    return text;
}

// -- the grid ------------------------------------------------------------------------

ReviewGrid::ReviewGrid(Settings& settings, ReviewOptions options)
    : settings_(settings), options_(options) {
    // What _restore_settings gives the boxes: each held to its range.
    options_.per_page = int_spin(options_.per_page, 6, 600);
    options_.columns = int_spin(options_.columns, 1, 16);
    options_.chip_px = int_spin(options_.chip_px, 32, 2048);
    options_.labelled_px = int_spin(options_.labelled_px, 1, 500);
    options_.score_floor = spin_value(options_.score_floor, 0.0, 1.0);
    options_.accept_floor = spin_value(options_.accept_floor, 0.5, 0.99);
    for (const auto& [text, data] : kVerdictFilters) {
        show_.push_back({text, std::string(data)});
    }
    fill_suggested_filter();
    show_counts();
}

const Project& ReviewGrid::current_project() const {
    const Project* found = project ? project() : nullptr;
    return found != nullptr ? *found : empty_project();
}

Chip* ReviewGrid::find(ChipKey key) {
    const auto found = by_key_.find(key);
    return found == by_key_.end() ? nullptr : &chips_[found->second];
}

const Chip* ReviewGrid::find(ChipKey key) const {
    const auto found = by_key_.find(key);
    return found == by_key_.end() ? nullptr : &chips_[found->second];
}

const Chip* ReviewGrid::chip(ChipKey key) const { return find(key); }

ReviewCell* ReviewGrid::find_cell(ChipKey key) {
    for (ReviewCell& cell : cells_) {
        if (cell.key == key) return &cell;
    }
    return nullptr;
}

const ReviewCell* ReviewGrid::cell(ChipKey key) const {
    for (const ReviewCell& cell : cells_) {
        if (cell.key == key) return &cell;
    }
    return nullptr;
}

void ReviewGrid::index_chips() {
    by_key_.clear();
    for (size_t i = 0; i < chips_.size(); ++i) by_key_[chips_[i].key] = i;
}

std::vector<ChipKey> ReviewGrid::take_reloads() {
    std::vector<ChipKey> out;
    out.swap(reloads_);
    return out;
}

ReviewScroll ReviewGrid::take_scroll() {
    ReviewScroll out = scroll_;
    scroll_ = {};
    return out;
}

// -- data in ---------------------------------------------------------------------------

void ReviewGrid::set_classes(std::vector<std::string> names, std::vector<Colour> colours) {
    const bool renamed = names != project_classes_;
    project_classes_ = std::move(names);
    colours_ = std::move(colours);
    colour_by_name_.clear();
    if (!colours_.empty()) {
        for (size_t i = 0; i < project_classes_.size(); ++i) {
            colour_by_name_[project_classes_[i]] = colours_[i % colours_.size()];
        }
    }
    apply_order();
    const bool known = active_ && std::find(classes_.begin(), classes_.end(), *active_) !=
                                      classes_.end();
    if (!known && active_ != kIgnore) {
        active_ = classes_.empty() ? std::nullopt : std::optional<std::string>(classes_[0]);
    }
    show_active();
    // A verdict naming a class the project no longer has is taken back:
    // importing it would quietly put the class back.
    std::int64_t orphaned = 0;
    for (Chip& chip : chips_) {
        if (chip.verdict && *chip.verdict != kIgnore &&
            std::find(classes_.begin(), classes_.end(), *chip.verdict) == classes_.end()) {
            chip.verdict.reset();
            ++orphaned;
        }
    }
    if (orphaned) {
        note_ = plural(orphaned, "verdict") + " of a class no longer in the project taken back.";
    }
    // Not at every call (Python 3.0.0): an import calls this between its
    // notes and its rebuild, and the strip asked for its pictures twice.
    if (renamed || orphaned) ++verdict_changes_;
    refresh_cells();
    show_counts();
}

void ReviewGrid::apply_order() {
    // The user's order where they dragged a class into place, the
    // project's for the rest; the keys go by it, the colours by the
    // project's places. The New label box is filled anew: its first entry
    // current, as a box filled from empty has it.
    classes_ = ordered_classes(project_classes_, load_class_order(settings_));
    label_index_ = classes_.empty() ? -1 : 0;
    std::vector<Colour> colours;
    if (!colours_.empty()) {
        for (const std::string& name : classes_) colours.push_back(colour_by_name_.at(name));
    }
    panel_set_classes(classes_, std::move(colours));
}

void ReviewGrid::show_active() {
    if (active_) {
        const auto at = std::find(classes_.begin(), classes_.end(), *active_);
        if (at != classes_.end()) label_index_ = static_cast<int>(at - classes_.begin());
    }
    ignore_checked_ = active_ == kIgnore;
    panel_active_ = active_;
}

void ReviewGrid::open(std::vector<Chip> chips, std::string source, bool has_file) {
    source_ = std::move(source);
    chips_ = std::move(chips);
    has_file_ = has_file;
    borrowed_.clear();
    stale_ = false;
    index_chips();
    selected_.clear();
    anchor_.reset();
    cursor_.reset();
    last_click_.reset();
    undo_.clear();
    redo_.clear();
    page_start_ = 0;
    scroll_ = {true, std::nullopt};
    listed_.clear();                // the grid's list is this file's
    set_detail(std::nullopt);
    verdict_seq_.clear();
    ++verdict_changes_;
    suggestions_.clear();
    fill_suggested_filter();
    refresh_earlier(true);          // which also fills the grid
}

void ReviewGrid::refresh_earlier(bool rebuild_page) {
    const Project& here = current_project();
    const std::vector<ChipKey> old_keys = listed_;
    SeatSettings seat;
    seat.reach = default_distance(settings_);
    seat.chip_px = options_.chip_px;
    const EarlierRefresh found = geolabeller::refresh_earlier(
        chips_, here, borrowed_, seat, static_cast<double>(options_.labelled_px));
    if (found.gone) {
        index_chips();
        note_ = found.note;
    }
    if (!suggestions_.empty()) {
        std::erase_if(suggestions_, [this](const auto& item) {
            return by_key_.count(item.first) == 0;
        });
        fill_suggested_filter();
    }
    ++verdict_changes_;
    const std::vector<ChipKey> fresh = listed_chips();
    if (rebuild_page || found.gone || found.near_changed || found.standing_changed ||
        fresh != old_keys) {
        if (!old_keys.empty() && fresh != old_keys) {
            // The page begins at the first chip it showed that is still
            // listed, as Next does - never further on, so chips that came
            // back (an import undone) are on it. With none of its chips
            // left it stays put, and the rebuild settles on the last page.
            std::unordered_map<ChipKey, int> place;
            for (size_t i = 0; i < fresh.size(); ++i) {
                place.emplace(fresh[i], static_cast<int>(i));
            }
            for (size_t i = static_cast<size_t>(page_start_); i < old_keys.size(); ++i) {
                const auto at = place.find(old_keys[i]);
                if (at != place.end()) {
                    page_start_ = std::min(page_start_, at->second);
                    break;
                }
            }
        }
        fill_filter();
        rebuild();
    } else {
        for (ChipKey key : found.moved) {
            // Seated where its label went (moved on the map): its picture
            // read again around it.
            if (Chip* moved = find(key)) reload(*moved);
        }
        refresh_cells();
        show_counts();
    }
}

void ReviewGrid::refresh_labels(bool visible) {
    if (visible) {
        refresh_earlier(false);
    } else {
        stale_ = true;
    }
}

bool ReviewGrid::shown() {
    if (!stale_) return false;
    stale_ = false;
    refresh_earlier(true);
    return true;
}

void ReviewGrid::note(std::string text) {
    note_ = std::move(text);
    show_counts();
}

bool ReviewGrid::write_outcomes(ReviewNotes& notes) {
    if (!has_file_ || notes.empty()) return false;
    place_labels(notes, chips_, borrowed_, current_project());
    return write_notes ? write_notes(notes) : false;
}

bool ReviewGrid::record_outcomes(const std::vector<std::pair<ChipKey, Verdict>>& notes) {
    take_outcomes(chips_, notes, borrowed_);
    ReviewNotes written;
    for (const auto& [key, verdict] : notes) written.emplace_back(key, verdict);
    return write_outcomes(written);
}

void ReviewGrid::rename_verdicts(const std::string& old_name, const std::string& new_name) {
    ReviewNotes renamed = geolabeller::rename_verdicts(chips_, old_name, new_name);
    if (!renamed.empty()) write_outcomes(renamed);
    if (!suggestions_.empty()) {
        // The model's suggestions say the new name too, else Accept would
        // give a class the project no longer has.
        for (auto& [key, suggestion] : suggestions_) {
            if (suggestion.class_name == old_name) suggestion.class_name = new_name;
            std::vector<std::pair<std::string, double>> probabilities;
            for (const auto& [name, p] : suggestion.probabilities) {
                const std::string& named = name == old_name ? new_name : name;
                const auto at = std::find_if(probabilities.begin(), probabilities.end(),
                                             [&](const auto& item) { return item.first == named; });
                if (at != probabilities.end()) {
                    at->second = p;     // a dict: the later value, the first place
                } else {
                    probabilities.emplace_back(named, p);
                }
            }
            suggestion.probabilities = std::move(probabilities);
        }
        fill_suggested_filter();
    }
    const std::vector<std::string> order = load_class_order(settings_);
    if (std::find(order.begin(), order.end(), old_name) != order.end()) {
        save_class_order(settings_, with_rename(order, old_name, new_name));
    }
}

void ReviewGrid::take_suggestions(std::vector<std::pair<ChipKey, ReviewSuggestion>> suggestions) {
    suggestions_.clear();
    for (auto& [key, suggestion] : suggestions) {
        if (by_key_.count(key) != 0) suggestions_.insert_or_assign(key, std::move(suggestion));
    }
    fill_suggested_filter();
    order_index_ = 1;       // the grid ordered by the suggestions
    turn_to(0);
}

// -- the boxes ---------------------------------------------------------------------------

const std::vector<ReviewChoice>& ReviewGrid::order_choices() const {
    static const std::vector<ReviewChoice> choices = {
        {"Model score", std::string("score")}, {"Suggestion", std::string("suggestion")}};
    return choices;
}

void ReviewGrid::set_per_page(int value) {
    value = int_spin(value, 6, 600);
    if (value == options_.per_page) return;
    options_.per_page = value;
    // The chip at the top of the page stays on it, the page beginning at
    // a multiple of the new size.
    page_start_ = (page_start_ / value) * value;
    rebuild();
}

void ReviewGrid::set_columns(int value) {
    value = int_spin(value, 1, 16);
    if (value == options_.columns) return;
    options_.columns = value;
    rebuild();
}

void ReviewGrid::set_chip_px(int value) {
    // The pictures are the window's to read again at the new size.
    options_.chip_px = int_spin(value, 32, 2048);
}

void ReviewGrid::set_labelled_px(int value) {
    value = int_spin(value, 1, 500);
    if (value == options_.labelled_px) return;
    options_.labelled_px = value;
    refresh_earlier(true);
}

void ReviewGrid::set_score_floor(double value) {
    value = spin_value(value, 0.0, 1.0);
    if (value == options_.score_floor) return;
    options_.score_floor = value;
    turn_to(0);
}

void ReviewGrid::set_accept_floor(double value) {
    options_.accept_floor = spin_value(value, 0.5, 0.99);
}

void ReviewGrid::set_show_reviewed(bool on) {
    if (on == options_.show_reviewed) return;
    options_.show_reviewed = on;
    fill_filter();          // its counts change with it
    turn_to(0);
}

void ReviewGrid::set_show_labelled(bool on) {
    if (on == options_.show_labelled) return;
    options_.show_labelled = on;
    fill_filter();
    turn_to(0);
}

void ReviewGrid::choose_predicted(int index) {
    if (index < 0 || index >= static_cast<int>(predicted_.size()) ||
        index == predicted_index_) {
        return;
    }
    predicted_index_ = index;
    turn_to(0);
}

void ReviewGrid::choose_show(int index) {
    if (index < 0 || index >= static_cast<int>(show_.size()) || index == show_index_) return;
    show_index_ = index;
    turn_to(0);
}

void ReviewGrid::choose_order(int index) {
    if (index < 0 || index >= static_cast<int>(order_choices().size()) ||
        index == order_index_) {
        return;
    }
    order_index_ = index;
    turn_to(0);
}

void ReviewGrid::choose_suggested(int index) {
    if (index < 0 || index >= static_cast<int>(suggested_.size()) ||
        index == suggested_index_) {
        return;
    }
    suggested_index_ = index;
    turn_to(0);
}

std::optional<std::string> ReviewGrid::predicted_data() const {
    if (predicted_index_ < 0 || predicted_index_ >= static_cast<int>(predicted_.size())) {
        return std::nullopt;
    }
    return predicted_[static_cast<size_t>(predicted_index_)].data;
}

std::optional<std::string> ReviewGrid::show_data() const {
    if (show_index_ < 0 || show_index_ >= static_cast<int>(show_.size())) return std::nullopt;
    return show_[static_cast<size_t>(show_index_)].data;
}

std::optional<std::string> ReviewGrid::suggested_data() const {
    if (suggested_index_ < 0 || suggested_index_ >= static_cast<int>(suggested_.size())) {
        return std::nullopt;
    }
    return suggested_[static_cast<size_t>(suggested_index_)].data;
}

std::optional<std::string> ReviewGrid::suggested_class(ChipKey key) const {
    const auto found = suggestions_.find(key);
    if (found == suggestions_.end()) return std::nullopt;
    return found->second.class_name;
}

double ReviewGrid::confidence(ChipKey key) const {
    const auto found = suggestions_.find(key);
    return found == suggestions_.end() ? -1.0 : found->second.confidence;
}

// -- what is listed ------------------------------------------------------------------------

bool ReviewGrid::kept(const Chip& chip) const {
    // Not reviewed before, nor labelled already, unless those are shown -
    // but one with a verdict in hand, whatever its standing, is always
    // listed.
    if (pending(chip)) return true;
    if (chip.reviewed_before() && !options_.show_reviewed) return false;
    if (chip.labelled_already() && !options_.show_labelled) return false;
    return true;
}

std::vector<ChipKey> ReviewGrid::listed_chips() {
    const std::optional<std::string> wanted = predicted_data();
    const std::optional<std::string> standing = show_data();
    const std::optional<std::string> suggested =
        suggestions_.empty() ? std::nullopt : suggested_data();
    const bool standing_only = is_standing(standing);
    std::vector<const Chip*> chosen;
    for (const Chip& chip : chips_) {
        if (wanted && chip.predicted != *wanted) continue;
        if (!standing_only && !kept(chip)) continue;
        if (!passes(chip, standing)) continue;
        if (suggested && suggested_class(chip.key) != suggested) continue;
        chosen.push_back(&chip);
    }
    // The score floor last, and counted: the status says how many it
    // hides. A hair under, for a floor typed as the score was written.
    const double floor = options_.score_floor - 1e-9;
    below_score_ = 0;
    std::vector<const Chip*> kept_chips;
    for (const Chip* chip : chosen) {
        if (chip->score < floor) ++below_score_;
        if (chip->score >= floor) kept_chips.push_back(chip);
    }
    if (!suggestions_.empty() && order_index_ == 1) {
        std::stable_sort(kept_chips.begin(), kept_chips.end(),
                         [this](const Chip* a, const Chip* b) {
                             const double ca = -confidence(a->key);
                             const double cb = -confidence(b->key);
                             if (ca != cb) return ca < cb;
                             if (-a->score != -b->score) return -a->score < -b->score;
                             return a->key < b->key;
                         });
    } else {
        std::stable_sort(kept_chips.begin(), kept_chips.end(),
                         [](const Chip* a, const Chip* b) {
                             if (-a->score != -b->score) return -a->score < -b->score;
                             return a->key < b->key;
                         });
    }
    std::vector<ChipKey> out;
    out.reserve(kept_chips.size());
    for (const Chip* chip : kept_chips) out.push_back(chip->key);
    return out;
}

void ReviewGrid::fill_filter() {
    const std::optional<std::string> current = predicted_data();
    std::int64_t pool = 0;
    std::map<std::string, std::int64_t> grouped;
    for (const Chip& chip : chips_) {
        if (!kept(chip)) continue;
        ++pool;
        ++grouped[chip.predicted];
    }
    predicted_.clear();
    predicted_.push_back({"All classes (" + std::to_string(pool) + ")", std::nullopt});
    for (const auto& [name, n] : grouped) {
        predicted_.push_back({name + " (" + std::to_string(n) + ")", name});
    }
    int index = 0;
    if (current) {
        index = -1;
        for (size_t i = 0; i < predicted_.size(); ++i) {
            if (predicted_[i].data == current) {
                index = static_cast<int>(i);
                break;
            }
        }
    }
    predicted_index_ = index >= 0 ? index : 0;
}

void ReviewGrid::fill_verdict_filter() {
    // The four; the standings with their counts, greyed at none; then one
    // per class with chips labelled that class - this session's verdicts,
    // and earlier rounds' when they are shown - the choice kept.
    const std::optional<std::string> current = show_data();
    std::map<std::string, std::int64_t> standings;
    for (const Chip& chip : chips_) {
        if (chip.reviewed_before()) {
            ++standings["reviewed"];
            if (chip.verdict) ++standings["changed"];
        }
        if (chip.labelled_already()) ++standings["already"];
    }
    std::vector<ReviewChoice> wanted;
    for (const auto& [text, data] : kStandingFilters) {
        const std::int64_t n = standings[data];
        wanted.push_back({std::string(text) + " (" + std::to_string(n) + ")",
                          std::string(data), n > 0 || current == data});
    }
    std::map<std::string, std::int64_t> counts;
    for (const Chip& chip : chips_) {
        std::optional<std::string> standing;
        if (chip.reviewed_before() && !options_.show_reviewed) {
            standing.reset();
        } else if (chip.verdict) {
            standing = chip.verdict;
        } else if (chip.reviewed_before()) {
            standing = chip.earlier->became;
        }
        if (standing && *standing != kIgnore) ++counts[*standing];
    }
    if (current && current->starts_with(kLabelledPrefix)) {
        // The choice stays while it is the choice: the list settles at a
        // page turn, not under the cursor.
        counts.try_emplace(current->substr(std::string_view(kLabelledPrefix).size()), 0);
    }
    std::vector<ReviewChoice> classes;
    for (const auto& [name, n] : counts) {
        classes.push_back({"Labelled " + name + " (" + std::to_string(n) + ")",
                           kLabelledPrefix + name, true});
    }
    std::vector<ReviewChoice> have;
    for (size_t i = kVerdictFilters.size(); i < show_.size(); ++i) {
        if (show_[i].data) have.push_back(show_[i]);
    }
    std::vector<ReviewChoice> all = wanted;
    all.insert(all.end(), classes.begin(), classes.end());
    if (have == all) return;
    show_.resize(kVerdictFilters.size());
    for (const std::vector<ReviewChoice>* group : {&wanted, &classes}) {
        if (!group->empty()) show_.push_back({"", std::nullopt, false, true});
        for (const ReviewChoice& choice : *group) show_.push_back(choice);
    }
    int index = -1;
    if (current) {
        for (size_t i = 0; i < show_.size(); ++i) {
            if (show_[i].data == current) {
                index = static_cast<int>(i);
                break;
            }
        }
    }
    show_index_ = index >= 0 ? index : 0;
}

void ReviewGrid::fill_suggested_filter() {
    const std::optional<std::string> current = suggested_data();
    std::map<std::string, std::int64_t> counts;
    for (const auto& [key, suggestion] : suggestions_) ++counts[suggestion.class_name];
    suggested_.clear();
    suggested_.push_back({"Any (" + std::to_string(suggestions_.size()) + ")", std::nullopt});
    for (const auto& [name, n] : counts) {
        suggested_.push_back({review_name_of(name) + " (" + std::to_string(n) + ")", name});
    }
    int index = 0;
    if (current) {
        index = -1;
        for (size_t i = 0; i < suggested_.size(); ++i) {
            if (suggested_[i].data == current) {
                index = static_cast<int>(i);
                break;
            }
        }
    }
    suggested_index_ = index >= 0 ? index : 0;
}

int ReviewGrid::page_count() const {
    const int per_page = std::max(1, options_.per_page);
    const int listed = static_cast<int>(listed_.size());
    return std::max(1, (listed + per_page - 1) / per_page);
}

bool ReviewGrid::step_page(int delta) {
    // The Show: list settles here: chips given verdicts since the page was
    // built may have left it. The page turned to then begins at the chip
    // that would have begun it, wherever that chip now stands.
    const int per_page = std::max(1, options_.per_page);
    const std::vector<ChipKey> old_keys = listed_;
    const std::vector<ChipKey> fresh = listed_chips();
    const bool has_next = page_start_ + per_page < static_cast<int>(old_keys.size());
    const bool has_prev = page_start_ > 0;
    int want = 0;
    if (delta > 0 && has_next) {
        want = page_start_ + per_page;
    } else if (delta < 0 && has_prev) {
        want = std::max(0, page_start_ - per_page);
    } else if (fresh == old_keys) {
        return false;           // no page there, nothing changed
    } else {
        want = page_start_;     // no page there: this one settles
    }
    if (fresh != old_keys) {
        std::unordered_map<ChipKey, int> place;
        for (size_t i = 0; i < fresh.size(); ++i) place.emplace(fresh[i], static_cast<int>(i));
        std::optional<int> landing;
        for (size_t i = static_cast<size_t>(want); i < old_keys.size(); ++i) {
            const auto at = place.find(old_keys[i]);
            if (at != place.end()) {
                landing = at->second;
                break;
            }
        }
        want = landing ? *landing
                       : std::max(0, static_cast<int>(fresh.size()) - per_page);
    }
    turn_to(want);
    return true;
}

void ReviewGrid::turn_to(int start) {
    // A fresh page, read from its top.
    page_start_ = start;
    scroll_ = {true, std::nullopt};
    rebuild();
}

void ReviewGrid::rebuild() {
    cells_.clear();
    listed_ = listed_chips();
    const int per_page = std::max(1, options_.per_page);
    const int total = static_cast<int>(listed_.size());
    int start = std::max(0, page_start_);
    if (start >= total) {
        // The list shrank under the page: the last page of it.
        start = std::max(0, (total - 1) / per_page * per_page);
    }
    page_start_ = start;
    page_ = start / per_page;
    const int end = std::min(total, start + per_page);
    visible_.assign(listed_.begin() + std::min(start, total), listed_.begin() + end);
    const std::set<ChipKey> keys(visible_.begin(), visible_.end());
    std::erase_if(selected_, [&keys](ChipKey key) { return keys.count(key) == 0; });
    if (anchor_ && keys.count(*anchor_) == 0) anchor_.reset();
    if (cursor_ && keys.count(*cursor_) == 0) cursor_.reset();
    page_text_ = listed_.empty()
                     ? std::string("none")
                     : std::to_string(start + 1) + "-" +
                           std::to_string(start + static_cast<int>(visible_.size())) +
                           " of " + std::to_string(total);
    can_go_back_ = start > 0;
    can_go_on_ = start + static_cast<int>(visible_.size()) < total;
    for (ChipKey key : visible_) {
        ReviewCell cell;
        cell.key = key;
        if (const Chip* chip = find(key)) set_tooltip(cell, *chip);
        cells_.push_back(std::move(cell));
    }
    if (detail_key_ && find(*detail_key_) == nullptr) {
        set_detail(std::nullopt);       // imported, or its image gone
    }
    refresh_cells();
    ++rebuilds_;
    show_counts();
}

void ReviewGrid::set_tooltip(ReviewCell& cell, const Chip& chip) const {
    std::string text = chip.image_name + "  (" + python_fixed(chip.pixel_x, 1) + ", " +
                       python_fixed(chip.pixel_y, 1) + ")\n" + called(chip);
    if (const auto found = suggestions_.find(chip.key); found != suggestions_.end()) {
        text += "\nsuggested: " + found->second.describe();
    }
    if (chip.rescaled) text += "\n(scaled from the size the file stated)";
    if (chip.moved()) {
        text += "\ncentre moved " + python_fixed(chip.offset(), 0) + " px from the file's (" +
                python_fixed(chip.source_x, 1) + ", " + python_fixed(chip.source_y, 1) + ")";
    }
    if (chip.labelled_already()) {
        text += "\nalready in project: ";
        for (size_t i = 0; i < chip.near.size() && i < 3; ++i) {
            if (i) text += ", ";
            text += chip.near[i].describe();
        }
        if (chip.verdict) {
            text += chip.as_new ? "\nas a new label beside it"
                                : "\nthe verdict goes onto that label";
        }
    }
    if (chip.reviewed_before()) {
        const Verdict& earlier = *chip.earlier;
        text += "\nearlier: " + review_name_of(earlier.became);
        if (!earlier.by.empty()) text += " by " + earlier.by;
        if (!earlier.at.empty()) text += " on " + first_code_points(earlier.at, 10);
        if (!earlier.source.empty()) text += " (" + earlier.source + ")";
        if (chip.verdict) text += "\nnow: " + review_name_of(*chip.verdict);
    }
    cell.hover_text = text;
    cell.tooltip = chip.description.empty() ? text : std::string();
}

std::optional<Colour> ReviewGrid::colour_of(const std::optional<std::string>& class_name) const {
    if (class_name == kIgnore) return kReviewIgnoreColour;
    if (class_name) {
        const auto found = colour_by_name_.find(*class_name);
        if (found != colour_by_name_.end()) return found->second;
    }
    if (class_name && !class_name->empty()) return kReviewTextColour;
    return std::nullopt;
}

void ReviewGrid::refresh_cells() {
    ++refreshes_;
    const bool every_class = !predicted_data().has_value();
    for (ChipKey key : visible_) {
        ReviewCell* cell = find_cell(key);
        const Chip* chip = find(key);
        if (cell == nullptr || chip == nullptr) continue;
        std::string text;
        std::optional<Colour> colour;
        if (chip->reviewed_before() && !chip->verdict) {
            const std::string& became = chip->earlier->became;
            text = "earlier: " + review_name_of(became);
            if (pending(*chip)) text += " (moved)";
            colour = colour_of(became);
        } else if (chip->labelled_already() && !chip->verdict) {
            const Near* near = chip->nearest();
            text = "in project: " + near->class_name + " " + python_fixed(near->distance, 0) +
                   "px";
            colour = kReviewLabelledColour;
        } else {
            text = chip->verdict ? review_name_of(*chip->verdict) : std::string();
            if (chip->reviewed_before()) {
                text += " (changed)";
            } else if (chip->labelled_already() && chip->verdict && *chip->verdict != kIgnore) {
                text += chip->as_new ? " (new)" : " (on label)";
            }
            colour = chip->verdict ? colour_of(chip->verdict) : std::nullopt;
        }
        std::string score = python_fixed(chip->score, 2);
        if (every_class) score += "  " + chip->predicted;   // the calls are mixed
        const auto suggestion = suggestions_.find(key);
        if (suggestion != suggestions_.end() && !chip->verdict && !chip->reviewed_before()) {
            // What the model learned here thinks, with a question mark.
            score = review_name_of(suggestion->second.class_name) + "? " +
                    python_fixed(suggestion->second.confidence, 2);
        }
        cell->score = std::move(score);
        cell->verdict = std::move(text);
        cell->colour = colour;
        cell->selected = selected_.count(key) != 0;
        cell->earlier = chip->reviewed_before() && !pending(*chip);
        cell->cursor = cursor_ == key;
        cell->labelled = chip->labelled_already();
    }
    fill_verdict_filter();
}

void ReviewGrid::show_counts() {
    const std::vector<ChipKey> verdicts = with_verdicts();
    std::int64_t labelled = 0;
    std::map<std::string, std::int64_t> by_verdict;
    std::int64_t changed = 0;
    std::int64_t moved = 0;
    for (ChipKey key : verdicts) {
        const Chip& chip = *find(key);
        const std::optional<std::string> verdict = effective_verdict(chip);
        if (verdict != kIgnore) ++labelled;
        ++by_verdict[verdict.value_or("")];
        if (chip.reviewed_before() && chip.verdict) ++changed;
        if (!chip.verdict) ++moved;
    }
    const auto n = static_cast<std::int64_t>(verdicts.size());
    const std::int64_t ignored = n - labelled;
    can_import_ = n > 0;
    import_text_ = n ? "Import " + std::to_string(n) + " to project" : "Import to project";
    panel_set_counts(by_verdict);
    if (chips_.empty()) {
        status_ = "Open a file of the model's mistakes to begin.";
        return;
    }
    std::int64_t earlier = 0;
    std::int64_t already = 0;
    for (const Chip& chip : chips_) {
        if (chip.reviewed_before()) ++earlier;
        if (chip.labelled_already()) ++already;
    }
    const auto listed = static_cast<std::int64_t>(listed_.size());
    std::int64_t left = 0;
    for (ChipKey key : listed_) {
        const Chip* chip = find(key);
        if (chip != nullptr && !chip->verdict && !chip->reviewed_before()) ++left;
    }
    std::string text = plural(listed, "chip") + " listed, " + std::to_string(visible_.size()) +
                       " on this page: " + std::to_string(left) + " to look at, " +
                       std::to_string(labelled) + " labelled, " + std::to_string(ignored) +
                       " to ignore";
    if (earlier) {
        text += "; " + std::to_string(earlier) + " reviewed before" +
                (options_.show_reviewed ? "" : ", hidden");
    }
    if (already) {
        text += "; " + std::to_string(already) + " already in project" +
                (options_.show_labelled ? "" : ", hidden");
    }
    if (changed) text += "; " + std::to_string(changed) + " changed from an earlier round";
    if (moved) text += "; " + std::to_string(moved) + " re-centred from an earlier round";
    if (below_score_) {
        text += "; " + std::to_string(below_score_) + " below the score " +
                python_fixed(options_.score_floor, 2);
    }
    if (!note_.empty()) {
        text += "  " + note_;
        note_.clear();
    }
    status_ = std::move(text);
}

std::vector<ChipKey> ReviewGrid::with_verdicts() const {
    std::vector<ChipKey> out;
    for (const Chip& chip : chips_) {
        if (pending(chip)) out.push_back(chip.key);
    }
    return out;
}

// -- the chip in hand and the centre --------------------------------------------------------

void ReviewGrid::set_detail(std::optional<ChipKey> key) {
    detail_key_ = key && find(*key) != nullptr ? key : std::nullopt;
}

void ReviewGrid::hover_rest(ChipKey key) {
    if (find_cell(key) != nullptr) set_detail(key);
}

void ReviewGrid::reload(Chip& chip) {
    // The chip's centre moved: its picture is read again around it, and
    // its tooltip says where it is now.
    if (ReviewCell* cell = find_cell(chip.key)) set_tooltip(*cell, chip);
    reloads_.push_back(chip.key);
}

void ReviewGrid::mark_near_one(Chip& chip) {
    // The labels within the distance again, at once, so a chip put onto a
    // label is labelled already before any import.
    std::optional<LabelId> own;
    if (chip.reviewed_before()) own = chip.earlier->label_id;
    chip.near = near_labels(current_project(), chip.image_path, chip.pixel_x, chip.pixel_y,
                            static_cast<double>(options_.labelled_px), own);
}

void ReviewGrid::recentre(ChipKey key, double x, double y) {
    Chip* chip = find(key);
    if (chip == nullptr || find_cell(key) == nullptr) return;
    remember({chip}, "a centre move");
    chip->recenter(x, y);
    mark_near_one(*chip);
    reload(*chip);
    refresh_cells();
    note_ = "Centre moved " + python_fixed(chip->offset(), 0) + " px.";
    show_counts();
}

std::vector<ChipKey> ReviewGrid::auto_centre_keys() const {
    std::vector<ChipKey> out;
    for (ChipKey key : visible_) {
        if (!selected_.empty() && selected_.count(key) == 0) continue;
        const Chip* chip = find(key);
        // A reviewed chip moves only when picked.
        if (chip == nullptr || (chip->reviewed_before() && selected_.empty())) continue;
        out.push_back(key);
    }
    return out;
}

void ReviewGrid::auto_centre(const std::function<ReviewCentreFound(const Chip&)>& find_centre) {
    std::int64_t unchanged = 0;
    std::int64_t waiting = 0;
    std::vector<std::pair<Chip*, std::array<double, 2>>> moves;
    for (ChipKey key : auto_centre_keys()) {
        Chip* chip = find(key);
        const ReviewCentreFound found = find_centre(*chip);
        if (found.waiting) {
            ++waiting;
            continue;
        }
        if (!found.centre) {
            ++unchanged;
            continue;
        }
        const auto [x, y] = *found.centre;
        if (std::abs(x - chip->pixel_x) < 0.5 && std::abs(y - chip->pixel_y) < 0.5) {
            ++unchanged;
            continue;
        }
        moves.push_back({chip, *found.centre});
    }
    if (!moves.empty()) {
        // One Ctrl+Z takes the whole run back.
        std::vector<Chip*> chips;
        for (const auto& [chip, centre] : moves) chips.push_back(chip);
        remember(chips, plural(static_cast<std::int64_t>(moves.size()), "centre move"));
        for (auto& [chip, centre] : moves) {
            chip->recenter(centre[0], centre[1]);
            mark_near_one(*chip);
            reload(*chip);
        }
    }
    const auto moved = static_cast<std::int64_t>(moves.size());
    std::string text = "Auto-center: " + plural(moved, "chip") + " moved";
    if (unchanged) text += "; " + std::to_string(unchanged) + " left, nothing clearer to move to";
    if (waiting) text += "; " + std::to_string(waiting) + " not yet drawn";
    note_ = text + ".";
    show_counts();
}

bool ReviewGrid::show_on_image() {
    if (!detail_key_ || find(*detail_key_) == nullptr) {
        note_ = "No chip in hand to show: move the cursor onto one, or click one.";
        show_counts();
        return false;
    }
    return true;
}

void ReviewGrid::set_as_new(bool on) {
    Chip* chip = detail_key_ ? find(*detail_key_) : nullptr;
    if (chip == nullptr || chip->as_new == on) return;
    chip->as_new = on;
    refresh_cells();
    show_counts();
}

// -- the local undo -------------------------------------------------------------------------

ReviewGrid::UndoEntry& ReviewGrid::remember(const std::vector<Chip*>& chips, std::string what) {
    UndoEntry entry;
    entry.id = next_entry_++;
    entry.what = std::move(what);
    for (const Chip* chip : chips) {
        entry.chips.push_back({chip->key, chip->verdict, chip->pixel_x, chip->pixel_y});
    }
    undo_.push_back(std::move(entry));
    if (undo_.size() > static_cast<size_t>(kReviewUndoLimit)) {
        undo_.erase(undo_.begin(), undo_.end() - kReviewUndoLimit);
    }
    redo_.clear();
    return undo_.back();
}

ReviewGrid::UndoEntry ReviewGrid::restore(const UndoEntry& entry) {
    UndoEntry replaced;
    replaced.id = next_entry_++;
    replaced.what = entry.what;
    for (const UndoChip& was : entry.chips) {
        Chip* chip = find(was.key);
        if (chip == nullptr) continue;
        replaced.chips.push_back({chip->key, chip->verdict, chip->pixel_x, chip->pixel_y});
        std::optional<std::string> verdict = was.verdict;
        if (verdict && *verdict != kIgnore &&
            std::find(classes_.begin(), classes_.end(), *verdict) == classes_.end()) {
            verdict.reset();        // a class the project lost
        }
        chip->verdict = verdict;
        if (was.x != chip->pixel_x || was.y != chip->pixel_y) {
            chip->recenter(was.x, was.y);
            mark_near_one(*chip);
            if (find_cell(chip->key) != nullptr) reload(*chip);
        }
    }
    ++verdict_changes_;
    refresh_cells();
    return replaced;
}

bool ReviewGrid::undo() {
    if (undo_.empty()) return false;
    UndoEntry entry = std::move(undo_.back());
    undo_.pop_back();
    redo_.push_back(restore(entry));
    last_click_.reset();
    note_ = "Taken back: " + entry.what + ".";
    show_counts();
    return true;
}

bool ReviewGrid::redo() {
    if (redo_.empty()) return false;
    UndoEntry entry = std::move(redo_.back());
    redo_.pop_back();
    undo_.push_back(restore(entry));
    note_ = "Done again: " + entry.what + ".";
    show_counts();
    return true;
}

std::optional<std::string> ReviewGrid::undo_what() const {
    if (undo_.empty()) return std::nullopt;
    return undo_.back().what;
}

std::optional<std::string> ReviewGrid::redo_what() const {
    if (redo_.empty()) return std::nullopt;
    return redo_.back().what;
}

// -- verdicts ---------------------------------------------------------------------------------

void ReviewGrid::set_active(const std::string& verdict) {
    if (verdict != kIgnore &&
        std::find(classes_.begin(), classes_.end(), verdict) == classes_.end()) {
        return;
    }
    active_ = verdict;
    show_active();
    if (!selected_.empty()) {
        give(std::vector<ChipKey>(selected_.begin(), selected_.end()), verdict, std::nullopt);
    } else if (cursor_) {
        label_cursor(verdict);
    }
}

std::optional<std::uint64_t> ReviewGrid::give(const std::vector<ChipKey>& keys,
                                              const std::string& verdict,
                                              std::optional<std::string> what) {
    // A chip reviewed in an earlier round takes a new verdict too; given
    // the class it already became, it has no change.
    std::vector<Chip*> chips;
    std::vector<std::optional<std::string>> wanted;
    for (ChipKey key : keys) {
        Chip* chip = find(key);
        if (chip == nullptr) continue;
        std::optional<std::string> fresh = verdict;
        if (chip->reviewed_before() && chip->earlier->became == verdict) fresh.reset();
        if (chip->verdict != fresh) {
            chips.push_back(chip);
            wanted.push_back(fresh);
        }
    }
    if (chips.empty()) return std::nullopt;
    if (!what) what = plural(static_cast<std::int64_t>(chips.size()), "verdict");
    const std::uint64_t entry = remember(chips, *what).id;
    for (size_t i = 0; i < chips.size(); ++i) {
        chips[i]->verdict = wanted[i];
        verdict_seq_[chips[i]->key] = next_tick();
    }
    ++verdict_changes_;
    refresh_cells();
    show_counts();
    return entry;
}

std::optional<std::uint64_t> ReviewGrid::apply_active(const std::vector<ChipKey>& keys) {
    if (keys.empty()) return std::nullopt;
    if (!active_) {
        note_ = "No class to give: the project has none. Add class... makes one; 0 is Ignore.";
        show_counts();
        return std::nullopt;
    }
    return give(keys, *active_, std::nullopt);
}

void ReviewGrid::clear_verdicts(const std::vector<ChipKey>& keys) {
    // The verdict back - and the centre, to where the project has it: its
    // label's, else the file's.
    std::vector<Chip*> chips;
    for (ChipKey key : keys) {
        Chip* chip = find(key);
        if (chip != nullptr && (chip->verdict || chip->moved_since_import())) {
            chips.push_back(chip);
        }
    }
    if (chips.empty()) return;
    remember(chips, plural(static_cast<std::int64_t>(chips.size()), "verdict") + " cleared");
    for (Chip* chip : chips) {
        chip->verdict.reset();
        if (chip->moved_since_import()) {
            chip->restore_centre();
            mark_near_one(*chip);
            reload(*chip);
        }
    }
    ++verdict_changes_;
    refresh_cells();
    show_counts();
}

void ReviewGrid::pick_label(int index) {
    if (index < 0 || index >= static_cast<int>(classes_.size())) return;
    label_index_ = index;
    set_active(classes_[static_cast<size_t>(index)]);
}

void ReviewGrid::click_ignore() {
    // A checkable button: a click turns it over, then says which way.
    ignore_checked_ = !ignore_checked_;
    ignore_clicked(ignore_checked_);
}

void ReviewGrid::ignore_clicked(bool checked) {
    if (checked) {
        set_active(kIgnore);
    } else if (!classes_.empty()) {
        set_active(label_index_ >= 0 ? classes_[static_cast<size_t>(label_index_)]
                                     : classes_[0]);
    } else {
        ignore_checked_ = true;
    }
}

void ReviewGrid::add_class(std::string_view typed) {
    const std::string name = clean_user_name(typed);
    if (name.empty()) return;
    if (name == kReservedClass &&
        std::find(classes_.begin(), classes_.end(), name) == classes_.end()) {
        // The HDF5 export's own class, refused as Edit Classes, Rename
        // Class and the Snippet Editor refuse it (Python 3.0.0).
        if (on_reserved_refused) on_reserved_refused();
        return;
    }
    if (std::find(classes_.begin(), classes_.end(), name) == classes_.end() &&
        on_class_requested) {
        on_class_requested(name);
    }
    if (std::find(classes_.begin(), classes_.end(), name) != classes_.end()) set_active(name);
}

void ReviewGrid::click(ChipKey key, bool ctrl, bool shift) {
    // A plain click labels the chip and a Shift-click the run from the
    // last click, and both leave nothing selected. Only a Ctrl-click builds
    // a selection. A click is the mouse's: the keyboard's cursor steps
    // aside.
    const std::vector<ChipKey>& order = visible_;
    const auto at = std::find(order.begin(), order.end(), key);
    if (at == order.end()) return;
    cursor_.reset();
    set_detail(key);
    if (ctrl) {
        if (selected_.count(key) != 0) {
            selected_.erase(key);
        } else {
            selected_.insert(key);
        }
        anchor_ = key;
        last_click_.reset();
        refresh_cells();
        return;
    }
    selected_.clear();
    std::optional<std::uint64_t> entry;
    const auto anchor_at = anchor_ ? std::find(order.begin(), order.end(), *anchor_)
                                   : order.end();
    if (shift && anchor_at != order.end()) {
        auto first = anchor_at;
        auto last = at;
        if (last < first) std::swap(first, last);
        const std::vector<ChipKey> run(first, last + 1);
        last_click_.reset();
        anchor_ = key;
        entry = apply_active(run);
    } else {
        // Should this turn out to be the first half of a double-click, the
        // verdict it gives is taken back (double_click).
        const std::optional<std::string> before = find(key)->verdict;
        anchor_ = key;
        entry = apply_active({key});
        last_click_ = LastClick{key, before, entry};
    }
    if (!entry) refresh_cells();    // no verdict given: the cursor and the
                                    // selection still moved
}

void ReviewGrid::right_click(ChipKey key) {
    set_detail(key);
    last_click_.reset();
    clear_verdicts({key});
}

void ReviewGrid::double_click(ChipKey key) {
    // A double-click is for the centre, not for labelling.
    Chip* chip = find(key);
    if (chip == nullptr || !last_click_ || last_click_->key != key) return;
    chip->verdict = last_click_->before;
    if (last_click_->entry && !undo_.empty() && undo_.back().id == *last_click_->entry) {
        undo_.pop_back();       // the half-click never happened
    }
    last_click_.reset();
    ++verdict_changes_;
    refresh_cells();
    show_counts();
}

void ReviewGrid::select_all() {
    selected_ = std::set<ChipKey>(visible_.begin(), visible_.end());
    refresh_cells();
}

void ReviewGrid::select_none() {
    selected_.clear();
    set_cursor(std::nullopt);
}

void ReviewGrid::set_cursor(std::optional<ChipKey> key) {
    if (key && find_cell(*key) == nullptr) key.reset();
    cursor_ = key;
    if (key) set_detail(key);
    refresh_cells();
    if (key) scroll_.key = key;
}

int ReviewGrid::cursor_start() const {
    // After the chip last clicked, else the first chip of the page.
    const auto at = anchor_ ? std::find(visible_.begin(), visible_.end(), *anchor_)
                            : visible_.end();
    if (at != visible_.end()) {
        return std::min(static_cast<int>(at - visible_.begin()) + 1,
                        static_cast<int>(visible_.size()) - 1);
    }
    return 0;
}

void ReviewGrid::move_cursor(int delta) {
    const std::vector<ChipKey> order = visible_;
    if (order.empty()) return;
    const auto at = cursor_ ? std::find(order.begin(), order.end(), *cursor_) : order.end();
    int index = 0;
    if (at == order.end()) {
        index = delta >= 0 ? cursor_start() : static_cast<int>(order.size()) - 1;
    } else {
        index = static_cast<int>(at - order.begin()) + delta;
    }
    if (index >= static_cast<int>(order.size())) {
        const bool turned = step_page(1);
        const std::vector<ChipKey> keys = visible_;
        if (turned && !keys.empty()) {
            set_cursor(keys.front());
        } else if (!keys.empty()) {
            set_cursor(keys.back());
            note_ = "The last chip of the last page.";
            show_counts();
        } else {
            set_cursor(std::nullopt);
            note_ = "Nothing left on this list.";
            show_counts();
        }
        return;
    }
    if (index < 0) {
        const bool turned = page_start_ > 0 && step_page(-1);
        const std::vector<ChipKey> keys = visible_;
        if (!keys.empty()) set_cursor(turned ? keys.back() : keys.front());
        return;
    }
    set_cursor(order[static_cast<size_t>(index)]);
}

void ReviewGrid::label_cursor(const std::string& verdict) {
    if (!cursor_) return;
    give({*cursor_}, verdict, std::nullopt);
    move_cursor(1);
}

void ReviewGrid::ignore_rest_of_page() {
    std::vector<ChipKey> rest;
    for (ChipKey key : visible_) {
        const Chip* chip = find(key);
        if (chip != nullptr && !chip->verdict && !chip->reviewed_before()) rest.push_back(key);
    }
    const auto n = static_cast<std::int64_t>(rest.size());
    if (!rest.empty()) {
        give(rest, kIgnore, "the rest of the page ignored (" + std::to_string(n) + ")");
    }
    const bool turned = step_page(1);
    const std::vector<ChipKey> keys = visible_;
    set_cursor(turned && !keys.empty() ? std::optional<ChipKey>(keys.front()) : std::nullopt);
    note_ = plural(n, "chip") + " ignored" + (turned && !keys.empty() ? ", next page" : "") + ".";
    show_counts();
}

std::vector<std::pair<Chip*, std::string>> ReviewGrid::suggested_pairs(
    const std::vector<ChipKey>& keys) {
    std::vector<std::pair<Chip*, std::string>> pairs;
    for (ChipKey key : keys) {
        Chip* chip = find(key);
        const auto suggestion = suggestions_.find(key);
        if (chip != nullptr && suggestion != suggestions_.end() && !chip->verdict &&
            !chip->reviewed_before()) {
            pairs.emplace_back(chip, suggestion->second.class_name);
        }
    }
    return pairs;
}

std::optional<std::uint64_t> ReviewGrid::give_each(
    const std::vector<std::pair<Chip*, std::string>>& pairs, std::string what) {
    // Each chip its own verdict, as one thing to take back; never a class
    // the project no longer has.
    std::vector<Chip*> chips;
    for (const auto& [chip, verdict] : pairs) {
        if (!chip->reviewed_before() && chip->verdict != verdict &&
            (verdict == kIgnore ||
             std::find(classes_.begin(), classes_.end(), verdict) != classes_.end())) {
            chips.push_back(chip);
        }
    }
    if (chips.empty()) return std::nullopt;
    const std::uint64_t entry = remember(chips, std::move(what)).id;
    for (Chip* chip : chips) {
        // The verdict a chip's last pair names (a dict of the pairs).
        for (const auto& [paired, verdict] : pairs) {
            if (paired == chip) chip->verdict = verdict;
        }
        verdict_seq_[chip->key] = next_tick();
    }
    ++verdict_changes_;
    refresh_cells();
    show_counts();
    return entry;
}

void ReviewGrid::accept_suggestions() {
    if (!selected_.empty()) {
        const auto pairs = suggested_pairs(std::vector<ChipKey>(selected_.begin(), selected_.end()));
        const auto n = static_cast<std::int64_t>(pairs.size());
        if (!give_each(pairs, plural(n, "suggestion") + " accepted")) {
            note_ = "No suggestion to accept on the picked chips.";
            show_counts();
        }
    } else if (cursor_) {
        const auto pairs = suggested_pairs({*cursor_});
        if (!pairs.empty()) give_each(pairs, "a suggestion accepted");
        move_cursor(1);
    } else {
        note_ = "Pick chips, or put the cursor on one, to accept the suggestion.";
        show_counts();
    }
}

void ReviewGrid::accept_page() {
    const double floor = options_.accept_floor;
    std::vector<std::pair<Chip*, std::string>> pairs;
    for (ChipKey key : visible_) {
        Chip* chip = find(key);
        const auto suggestion = suggestions_.find(key);
        if (chip != nullptr && suggestion != suggestions_.end() && !chip->verdict &&
            !chip->reviewed_before() && suggestion->second.confidence >= floor) {
            pairs.emplace_back(chip, suggestion->second.class_name);
        }
    }
    auto n = static_cast<std::int64_t>(pairs.size());
    if (!pairs.empty()) {
        const auto given = give_each(
            pairs, "the page's suggestions accepted (" + std::to_string(n) + ")");
        n = given ? static_cast<std::int64_t>(undo_.back().chips.size()) : 0;
    }
    note_ = plural(n, "suggestion") + " at or above " + python_fixed(floor, 2) +
            " accepted on this page.";
    show_counts();
}

// -- import -----------------------------------------------------------------------------------

std::string ReviewGrid::import_summary() const {
    const std::vector<ChipKey> keys = with_verdicts();
    std::map<std::string, std::int64_t> counts;
    std::int64_t ignored = 0;
    std::int64_t moved = 0;
    std::int64_t changed = 0;
    std::int64_t onto = 0;
    std::int64_t beside = 0;
    for (ChipKey key : keys) {
        const Chip& chip = *find(key);
        const std::optional<std::string> verdict = effective_verdict(chip);
        if (verdict == kIgnore) {
            ++ignored;
        } else {
            ++counts[verdict.value_or("")];
        }
        if (chip.moved_since_import()) ++moved;
        if (chip.reviewed_before() && chip.verdict) ++changed;
        const bool given = chip.verdict && *chip.verdict != kIgnore;
        if (chip.labelled_already() && given && !chip.as_new) ++onto;
        if (chip.labelled_already() && given && chip.as_new) ++beside;
    }
    std::vector<std::pair<std::string, std::int64_t>> parts(counts.begin(), counts.end());
    std::stable_sort(parts.begin(), parts.end(), [](const auto& a, const auto& b) {
        return a.second > b.second;     // the most first, then by name
    });
    std::string list;
    for (const auto& [name, n] : parts) {
        if (!list.empty()) list += ", ";
        list += std::to_string(n) + " " + name;
    }
    if (ignored) {
        if (!list.empty()) list += ", ";
        list += std::to_string(ignored) + " ignored";
    }
    const auto n = static_cast<std::int64_t>(keys.size());
    std::string text = "Import " + plural(n, "chip") + " from " + source_ + "?\n\n" + list + ".";
    if (moved) {
        text += "\n" + std::to_string(moved) +
                " re-centred: the label sits where the centre was put.";
    }
    if (changed) {
        text += "\n" + std::to_string(changed) +
                " reviewed before: the label changes class, goes for Ignore, or is made for "
                "a chip ignored before.";
    }
    if (onto) {
        text += "\n" + std::to_string(onto) +
                " already in project: the verdict goes onto the label there, which takes the "
                "class.";
    }
    if (beside) {
        text += "\n" + std::to_string(beside) +
                " already in project: a new label beside the one there.";
    }
    return text;
}

std::vector<ChipKey> ReviewGrid::begin_import() {
    // The verdicts and centres go into the project with the labels; from
    // here Ctrl+Z is the project's history.
    undo_.clear();
    redo_.clear();
    last_click_.reset();
    return with_verdicts();
}

// -- the Labels panel --------------------------------------------------------------------------

void ReviewGrid::panel_set_classes(std::vector<std::string> names, std::vector<Colour> colours) {
    panel_classes_ = std::move(names);
    panel_colours_ = std::move(colours);
    panel_rebuild();
}

void ReviewGrid::panel_set_counts(const std::map<std::string, std::int64_t>& counts) {
    std::map<std::string, std::int64_t> wanted;
    for (const auto& [verdict, n] : counts) {
        if (n) wanted[verdict] = n;
    }
    if (wanted != panel_counts_) {
        panel_counts_ = std::move(wanted);
        panel_rebuild();
    }
}

std::optional<Colour> ReviewGrid::panel_colour_of(const std::string& verdict) const {
    if (verdict == kIgnore) return kReviewIgnoreColour;
    const auto at = std::find(panel_classes_.begin(), panel_classes_.end(), verdict);
    if (at != panel_classes_.end() && !panel_colours_.empty()) {
        return panel_colours_[static_cast<size_t>(at - panel_classes_.begin()) %
                              panel_colours_.size()];
    }
    return std::nullopt;
}

void ReviewGrid::panel_rebuild() {
    const std::string needle = python_lower(python_strip(panel_filter_));
    panel_rows_.clear();
    // A drag while the list is shortened would order a part of it.
    panel_draggable_ = needle.empty();
    std::vector<std::array<std::string, 3>> entries = {{kIgnore, "Ignore", "0"}};
    for (size_t i = 0; i < panel_classes_.size(); ++i) {
        entries.push_back({panel_classes_[i], panel_classes_[i],
                           review_key_hint(static_cast<int>(i))});
    }
    for (const auto& [verdict, name, key] : entries) {
        if (!needle.empty() && python_lower(name).find(needle) == std::string::npos) continue;
        std::string text = key + "  " + name;
        const auto count = panel_counts_.find(verdict);
        if (count != panel_counts_.end() && count->second) {
            text += "  (" + std::to_string(count->second) + ")";
        }
        panel_rows_.push_back({verdict, std::move(text), panel_colour_of(verdict)});
    }
}

int ReviewGrid::panel_current() const {
    if (!panel_active_) return -1;
    for (size_t i = 0; i < panel_rows_.size(); ++i) {
        if (panel_rows_[i].verdict == *panel_active_) return static_cast<int>(i);
    }
    return -1;
}

void ReviewGrid::panel_click(int row) {
    if (row < 0 || row >= static_cast<int>(panel_rows_.size())) return;
    set_active(panel_rows_[static_cast<size_t>(row)].verdict);
}

void ReviewGrid::set_panel_filter(std::string text) {
    if (text == panel_filter_) return;
    panel_filter_ = std::move(text);
    panel_rebuild();
}

void ReviewGrid::panel_enter() {
    // The first class left, Ignore only when it is the only one; the
    // filter cleared either way, and with nothing left the keyboard simply
    // given back.
    std::optional<std::string> first;
    for (const ReviewPanelRow& row : panel_rows_) {
        if (row.verdict != kIgnore) {
            first = row.verdict;
            break;
        }
    }
    if (!first && !panel_rows_.empty()) first = panel_rows_.front().verdict;
    set_panel_filter("");
    if (first) set_active(*first);
}

void ReviewGrid::panel_escape() { set_panel_filter(""); }

bool ReviewGrid::panel_drop(int from, int to) {
    const int n = static_cast<int>(panel_rows_.size());
    if (!panel_draggable_ || from < 0 || from >= n || to < 0 || to >= n ||
        panel_rows_[static_cast<size_t>(from)].verdict == kIgnore) {
        return false;
    }
    std::vector<std::string> names;
    for (const ReviewPanelRow& row : panel_rows_) names.push_back(row.verdict);
    const std::string moved = names[static_cast<size_t>(from)];
    names.erase(names.begin() + from);
    names.insert(names.begin() + std::min(to, static_cast<int>(names.size())), moved);
    // A class dropped above Ignore: the panel puts Ignore back on top,
    // which the rows rebuilt from the classes' order do here.
    std::vector<std::string> classes;
    for (const std::string& name : names) {
        if (name != kIgnore) classes.push_back(name);
    }
    on_panel_reordered(classes);
    return true;
}

void ReviewGrid::on_panel_reordered(const std::vector<std::string>& names) {
    // The order is the user's from here, kept by name - other projects'
    // names behind, where they were - and the keys follow it.
    std::vector<std::string> order = names;
    for (const std::string& name : load_class_order(settings_)) {
        if (std::find(names.begin(), names.end(), name) == names.end()) order.push_back(name);
    }
    save_class_order(settings_, order);
    apply_order();
    show_active();
}

// -- keys -------------------------------------------------------------------------------------

ReviewKey ReviewGrid::key_pressed(const KeyPress& press) {
    const bool letter = press.key == SnippetKey::Character;
    const char c = letter ? press.character : 0;
    const bool enter = press.key == SnippetKey::Enter;
    if (press.ctrl && !press.shift && !press.alt) {
        if (c == 'O') return ReviewKey::OpenFile;
        if (c == 'S') return ReviewKey::Save;
        if (c == 'Z') return undo() ? ReviewKey::Done : ReviewKey::ProjectUndo;
        if (c == 'Y') return redo() ? ReviewKey::Done : ReviewKey::ProjectRedo;
        if (c == 'A') {
            select_all();
            return ReviewKey::Done;
        }
        if (enter) return with_verdicts().empty() ? ReviewKey::Done : ReviewKey::Import;
        return ReviewKey::Ignored;
    }
    if (press.ctrl && press.shift && !press.alt && c == 'Z') {
        return redo() ? ReviewKey::Done : ReviewKey::ProjectRedo;
    }
    if (press.shift && !press.ctrl && !press.alt && c >= '1' && c <= '9') {
        // The tenth to the eighteenth class.
        const auto index = static_cast<size_t>(8 + (c - '0'));
        if (index < classes_.size()) set_active(classes_[index]);
        return ReviewKey::Done;
    }
    if (press.ctrl || press.shift || press.alt) return ReviewKey::Ignored;
    if (c >= '1' && c <= '9') {
        const auto index = static_cast<size_t>(c - '1');
        if (index < classes_.size()) set_active(classes_[index]);
        return ReviewKey::Done;
    }
    if (c == '0') {
        set_active(kIgnore);
        return ReviewKey::Done;
    }
    switch (press.key) {
    case SnippetKey::Delete:
    case SnippetKey::Backspace:
        if (!selected_.empty()) {
            clear_verdicts(std::vector<ChipKey>(selected_.begin(), selected_.end()));
        } else if (cursor_) {
            clear_verdicts({*cursor_});
        }
        return ReviewKey::Done;
    case SnippetKey::Escape:
        select_none();
        return ReviewKey::Done;
    case SnippetKey::PageDown:
        step_page(1);
        return ReviewKey::Done;
    case SnippetKey::PageUp:
        step_page(-1);
        return ReviewKey::Done;
    case SnippetKey::Right:
        move_cursor(1);
        return ReviewKey::Done;
    case SnippetKey::Left:
        move_cursor(-1);
        return ReviewKey::Done;
    case SnippetKey::Down:
        move_cursor(std::max(1, options_.columns));
        return ReviewKey::Done;
    case SnippetKey::Up:
        move_cursor(-std::max(1, options_.columns));
        return ReviewKey::Done;
    case SnippetKey::Home:
        if (!visible_.empty()) set_cursor(visible_.front());
        return ReviewKey::Done;
    case SnippetKey::End:
        if (!visible_.empty()) set_cursor(visible_.back());
        return ReviewKey::Done;
    case SnippetKey::Space:
        move_cursor(1);     // on to the next chip, this one left as it is
        return ReviewKey::Done;
    case SnippetKey::Enter:
        // The active label onto the cursor's chip, and on - or, with no
        // cursor yet, the cursor's first step.
        if (!cursor_) {
            move_cursor(1);
        } else if (active_) {
            label_cursor(*active_);
        } else {
            apply_active({*cursor_});
        }
        return ReviewKey::Done;
    default:
        break;
    }
    if (c == 'I') {
        ignore_rest_of_page();
        return ReviewKey::Done;
    }
    if (c == 'M') return show_on_image() ? ReviewKey::ShowOnImage : ReviewKey::Done;
    if (c == 'R') return ReviewKey::Measure;
    if (c == 'S') {
        accept_suggestions();
        return ReviewKey::Done;
    }
    return ReviewKey::Ignored;
}

}  // namespace geolabeller::view
