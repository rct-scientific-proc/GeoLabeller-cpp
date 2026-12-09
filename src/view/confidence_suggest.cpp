#include "view/confidence_suggest.h"

#include <algorithm>
#include <cmath>
#include <tuple>

#include "core/python_text.h"

namespace geolabeller::view {

namespace {

std::string plural(int n, const char* one, const char* many) {
    return n == 1 ? one : many;
}

}  // namespace

// -- a training done ------------------------------------------------------------------

void ConfidenceSuggest::take_outcome(
    const std::vector<ConfidenceView>& views,
    const std::map<LabelId, ConfidenceSuggestion>& suggestions,
    const Project& project, const std::string& note) {
    // The corrections stay, each with the suggestion and the view it had.
    std::map<LabelId, ConfidenceSuggestion> kept;
    std::map<LabelId, ConfidenceView> kept_views;
    for (const auto& [id, rating] : corrections_) {
        if (const auto at = suggestions_.find(id); at != suggestions_.end()) {
            kept.emplace(id, at->second);
        }
        if (const auto at = views_.find(id); at != views_.end()) {
            kept_views.emplace(id, at->second);
        }
    }
    for (const ConfidenceView& view : views) kept_views[view.label_id] = view;
    views_ = std::move(kept_views);
    for (const auto& [id, suggestion] : suggestions) kept[id] = suggestion;
    suggestions_ = std::move(kept);
    // The project may have been edited while the model trained: nothing
    // is suggested for what no longer stands.
    drop_stale(project);
    trained_ = true;
    note_ = note;
    fill_filters();
    page_ = 0;
    refilter();
}

// -- the boxes ------------------------------------------------------------------------------

void ConfidenceSuggest::fill_filters() {
    // For what there is now; what was chosen kept while it is still there.
    std::set<std::string> classes;
    for (const LabelId id : waiting()) {
        if (const auto at = views_.find(id); at != views_.end()) {
            classes.insert(at->second.class_name);
        }
    }
    std::vector<Choice> class_choices{{"All classes", ""}};
    for (const std::string& name : classes) class_choices.push_back({name, name});
    std::vector<Choice> show_choices{{"Every rating", ""}};
    for (int rating = kConfidenceHighest; rating >= kConfidenceLowest; --rating) {
        show_choices.push_back({"Rated " + std::to_string(rating), std::to_string(rating)});
    }
    show_choices.push_back({"Corrected by you", kYours});

    const auto keep = [](const std::vector<Choice>& old, int index,
                         const std::vector<Choice>& fresh) {
        if (index < 0 || index >= static_cast<int>(old.size())) return 0;
        const std::string& chosen = old[static_cast<size_t>(index)].data;
        for (size_t i = 0; i < fresh.size(); ++i) {
            if (fresh[i].data == chosen) return static_cast<int>(i);
        }
        return 0;
    };
    class_index_ = keep(class_choices_, class_index_, class_choices);
    class_choices_ = std::move(class_choices);
    show_index_ = keep(show_choices_, show_index_, show_choices);
    show_choices_ = std::move(show_choices);
}

void ConfidenceSuggest::set_class(int index) {
    if (index < 0 || index >= static_cast<int>(class_choices_.size())) return;
    if (index == class_index_) return;      // a box set to its own choice says nothing
    class_index_ = index;
    refilter();
}

void ConfidenceSuggest::set_show(int index) {
    if (index < 0 || index >= static_cast<int>(show_choices_.size())) return;
    if (index == show_index_) return;
    show_index_ = index;
    refilter();
}

void ConfidenceSuggest::set_order(Order order) {
    if (order == order_) return;
    order_ = order;
    refilter();
}

bool ConfidenceSuggest::passes(LabelId id) const {
    const auto at = views_.find(id);
    if (at == views_.end()) return false;
    const std::string& wanted = class_choices_.empty()
                                    ? std::string()
                                    : class_choices_[static_cast<size_t>(class_index_)].data;
    if (!wanted.empty() && at->second.class_name != wanted) return false;
    const std::string& show = show_choices_.empty()
                                  ? std::string()
                                  : show_choices_[static_cast<size_t>(show_index_)].data;
    if (show == kYours) return corrections_.count(id) != 0;
    if (!show.empty()) {
        const std::optional<int> rating = rating_of(id);
        return rating && std::to_string(*rating) == show;
    }
    return true;
}

void ConfidenceSuggest::refilter() {
    // The highest rating first; within a rating by how sure the model is
    // (a correction counts as sure), then by id.
    std::vector<LabelId> ids;
    for (const LabelId id : waiting()) {
        if (passes(id)) ids.push_back(id);
    }
    const bool least = order_ != Order::Surest;
    std::sort(ids.begin(), ids.end(), [&](LabelId a, LabelId b) {
        const double ca = least ? certainty(a) : -certainty(a);
        const double cb = least ? certainty(b) : -certainty(b);
        return std::make_tuple(-rating_of(a).value_or(0), ca, a) <
               std::make_tuple(-rating_of(b).value_or(0), cb, b);
    });
    shown_ = std::move(ids);
    turn_to(page_);
}

// -- what is shown --------------------------------------------------------------------------

int ConfidenceSuggest::page_count() const {
    const int count = static_cast<int>(shown_.size());
    return std::max(1, (count + page_size_ - 1) / page_size_);
}

void ConfidenceSuggest::turn_to(int page) {
    page_ = std::min(std::max(0, page), page_count() - 1);
    // The page made again: nothing on it picked.
    picked_.clear();
}

std::vector<LabelId> ConfidenceSuggest::page_ids() const {
    const size_t from = static_cast<size_t>(page_) * static_cast<size_t>(page_size_);
    const size_t to = std::min(shown_.size(), from + static_cast<size_t>(page_size_));
    if (from >= to) return {};
    return {shown_.begin() + static_cast<std::ptrdiff_t>(from),
            shown_.begin() + static_cast<std::ptrdiff_t>(to)};
}

std::string ConfidenceSuggest::page_text() const {
    return "Page " + std::to_string(page_ + 1) + " of " + std::to_string(page_count());
}

std::optional<int> ConfidenceSuggest::rating_of(LabelId id) const {
    if (const auto at = corrections_.find(id); at != corrections_.end()) return at->second;
    if (const auto at = suggestions_.find(id); at != suggestions_.end()) {
        return at->second.rating;
    }
    return std::nullopt;
}

double ConfidenceSuggest::certainty(LabelId id) const {
    const auto at = suggestions_.find(id);
    return at == suggestions_.end() ? 1.0 : at->second.certainty;
}

const ConfidenceView* ConfidenceSuggest::view_of(LabelId id) const {
    const auto at = views_.find(id);
    return at == views_.end() ? nullptr : &at->second;
}

std::array<std::uint8_t, 4> ConfidenceSuggest::tint_of(int rating) {
    switch (rating) {
        case 1: return {214, 84, 84, 150};
        case 2: return {224, 148, 72, 150};
        case 3: return {214, 196, 80, 150};
        case 4: return {150, 196, 96, 150};
        case 5: return {84, 170, 110, 150};
        default: return {120, 120, 120, 150};
    }
}

std::string ConfidenceSuggest::caption(LabelId id) const {
    const std::optional<int> rating = rating_of(id);
    if (!rating) return "";
    if (corrections_.count(id) != 0) return std::to_string(*rating) + "  yours";
    return std::to_string(*rating) + "?  " +
           python_fixed(suggestions_.at(id).certainty, 2);
}

std::string ConfidenceSuggest::tooltip(LabelId id) const {
    const ConfidenceView* view = view_of(id);
    const std::optional<int> rating = rating_of(id);
    if (view == nullptr || !rating) return "";
    std::string tip = "Label #" + std::to_string(id) + ", " + view->class_name;
    if (const auto at = suggestions_.find(id); at != suggestions_.end()) {
        tip += "\nSuggested: " + at->second.describe();
    }
    if (corrections_.count(id) != 0) tip += "\nYour rating: " + std::to_string(*rating);
    return tip;
}

// -- picks and corrections ---------------------------------------------------------------------

void ConfidenceSuggest::set_picked(const std::set<LabelId>& ids) {
    const std::vector<LabelId> page = page_ids();
    picked_.clear();
    for (const LabelId id : ids) {
        if (std::find(page.begin(), page.end(), id) != page.end()) picked_.insert(id);
    }
}

void ConfidenceSuggest::rate_picked(int rating) {
    if (rating < kConfidenceLowest || rating > kConfidenceHighest) return;
    for (const LabelId id : picked_) corrections_[id] = rating;
}

void ConfidenceSuggest::clear_picked() {
    bool bare = false;
    for (const LabelId id : picked_) {
        if (corrections_.erase(id) == 0) continue;
        if (suggestions_.count(id) == 0) {
            // Rated by the user, never suggested for (its class not
            // learned): with the rating gone, so is it.
            views_.erase(id);
            bare = true;
        }
    }
    if (bare) refilter();
}

void ConfidenceSuggest::forget_corrections() {
    // SuggestWindow.settle_corrections clears them and leaves the grid as
    // it is, captions and all, for the project about to be replaced; here
    // the grid says what holds, should the replacing not happen.
    if (corrections_.empty()) return;
    corrections_.clear();
    fill_filters();
    refilter();
}

// -- accepting -------------------------------------------------------------------------------------

void ConfidenceSuggest::set_accept_threshold(double value) {
    // QDoubleSpinBox: 0-1, two decimals.
    value = std::min(1.0, std::max(0.0, value));
    threshold_ = std::round(value * 100.0) / 100.0;
}

std::vector<LabelId> ConfidenceSuggest::sure_ids() const {
    std::vector<LabelId> ids;
    for (const LabelId id : shown_) {
        if (corrections_.count(id) != 0 || certainty(id) >= threshold_) ids.push_back(id);
    }
    return ids;
}

ConfidenceSuggest::Request ConfidenceSuggest::request(const std::vector<LabelId>& ids,
                                                      const Project& project) {
    sync(project);
    Request out;
    for (const LabelId id : ids) {
        if (views_.count(id) == 0) continue;
        const std::optional<int> rating = rating_of(id);
        if (!rating) continue;
        if (out.ratings.emplace(id, *rating).second && corrections_.count(id) != 0) {
            out.corrected.push_back(id);
        }
    }
    return out;
}

void ConfidenceSuggest::accepted(const std::vector<LabelId>& ids,
                                 std::optional<int> written) {
    for (const LabelId id : ids) {
        views_.erase(id);
        suggestions_.erase(id);
        corrections_.erase(id);
    }
    const int n = written.value_or(static_cast<int>(ids.size()));
    note_ = n != 0 ? std::to_string(n) + " rating" + plural(n, "", "s") +
                         " written to the project (Ctrl+Z in the main window "
                         "undoes them)."
                   : "Nothing written: those labels are rated already.";
    fill_filters();
    refilter();
}

// -- following the project --------------------------------------------------------------------------

bool ConfidenceSuggest::drop_stale(const Project& project) {
    std::vector<LabelId> gone;
    for (const auto& [id, view] : views_) {
        if (!confidence_still_open(project, view)) gone.push_back(id);
    }
    for (const LabelId id : gone) {
        views_.erase(id);
        suggestions_.erase(id);
        corrections_.erase(id);
    }
    return !gone.empty();
}

bool ConfidenceSuggest::sync(const Project& project) {
    if (!drop_stale(project)) return false;
    fill_filters();
    refilter();
    return true;
}

// -- what the window says ---------------------------------------------------------------------------

std::vector<LabelId> ConfidenceSuggest::waiting() const {
    std::set<LabelId> ids;
    for (const auto& [id, suggestion] : suggestions_) ids.insert(id);
    for (const auto& [id, rating] : corrections_) ids.insert(id);
    return {ids.begin(), ids.end()};
}

std::string ConfidenceSuggest::counts_text() const {
    const int waiting_count = static_cast<int>(waiting().size());
    if (waiting_count == 0) {
        return trained_ ? "Nothing left to accept." : "No suggestions yet: Train to get them.";
    }
    const int sure = static_cast<int>(sure_ids().size());
    std::string text = std::to_string(waiting_count) + " label" +
                       plural(waiting_count, "", "s") + " with a suggested rating, " +
                       std::to_string(shown_.size()) + " shown; " +
                       std::to_string(corrections_.size()) + " corrected by you; " +
                       std::to_string(sure) + " shown at or above " +
                       python_fixed(threshold_, 2);
    if (!picked_.empty()) text += "; " + std::to_string(picked_.size()) + " picked";
    return text + ".";
}

std::string ConfidenceSuggest::close_question() const {
    const int n = pending();
    return "You rated " + std::to_string(n) + plural(n, " snippet", " snippets") +
           " here that " + plural(n, "is", "are") + " not in the project yet.";
}

}  // namespace geolabeller::view
