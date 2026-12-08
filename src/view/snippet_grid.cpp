#include "view/snippet_grid.h"

#include <algorithm>

#include "core/numbers.h"
#include "core/python_text.h"

namespace geolabeller::view {

namespace {

std::string review_word(const std::string& status) {
    if (status == kReviewAccepted) return "accepted";
    if (status == kReviewRejected) return "rejected";
    if (status == kReviewRecheck) return "look again";
    return "";
}

std::string valid(const std::string& status) {
    return valid_review(Json(status));
}

}  // namespace

// -- from the strip and the window ------------------------------------------------

void SnippetGrid::strip_rebuilt(bool chosen_anew) {
    // A new choice (class, filter) starts at page one; new labels keep the
    // page now holding the first chip in view.
    page_ = chosen_anew ? 0 : page_of(cells_);
    order_.clear();
    was_.clear();
    for (const SnippetEntry& entry : strip_.entries()) {
        order_.push_back(entry.label_id);
        was_[entry.label_id] = {entry.class_name, entry.object_id};
    }
    if (!active_) {
        stale_ = true;
        return;
    }
    build();
}

void SnippetGrid::set_active(bool active) {
    active_ = active;
    if (!active_) flush_review();
    if (active_ && stale_) build();
}

void SnippetGrid::tick(double now) {
    if (pending_ && now >= pending_due_) flush_review();
}

// -- the page --------------------------------------------------------------------------

int SnippetGrid::page_count() const {
    const int listed = strip_.row_count();
    return std::max(1, (listed + kPageSize - 1) / kPageSize);
}

void SnippetGrid::step_page(int delta) {
    page_ = std::max(0, std::min(page_count() - 1, page_ + delta));
    build();
}

int SnippetGrid::page_of(const std::vector<LabelId>& ids) const {
    // The page now holding the first of ``ids`` the strip still lists -
    // known by what its row is listed under - else the first after them
    // in the order before the refill, or the nearest before; else the
    // page as it was.
    if (ids.empty()) return page_;
    std::unordered_map<std::string, int> listed;
    const auto& rows = strip_.rows();
    for (size_t i = 0; i < rows.size(); ++i) {
        listed[strip_.row_key(*strip_.entry(rows[i]))] = static_cast<int>(i);
    }
    const auto key_of = [this](LabelId id) {
        const auto found = was_.find(id);
        if (found == was_.end()) return "l" + std::to_string(id);
        return strip_.row_key(id, found->second.class_name,
                              found->second.object_id);
    };
    std::vector<std::string> candidates;
    for (LabelId id : ids) candidates.push_back(key_of(id));
    for (const std::string& candidate : candidates) {
        const auto found = listed.find(candidate);
        if (found != listed.end()) return found->second / kPageSize;
    }
    // None of the page's chips is listed: the order before the refill,
    // each row's key once, where the first of its labels stood.
    std::vector<std::string> before;
    std::unordered_map<std::string, size_t> seen;
    for (LabelId id : order_) {
        const std::string key = key_of(id);
        if (seen.emplace(key, before.size()).second) before.push_back(key);
    }
    const auto at = seen.find(candidates.back());
    if (at != seen.end()) {
        for (size_t i = at->second + 1; i < before.size(); ++i) {
            const auto found = listed.find(before[i]);
            if (found != listed.end()) return found->second / kPageSize;
        }
        for (size_t i = at->second; i-- > 0;) {
            const auto found = listed.find(before[i]);
            if (found != listed.end()) return found->second / kPageSize;
        }
    }
    return page_;
}

void SnippetGrid::build() {
    flush_review();
    stale_ = false;
    cells_.clear();
    cell_reviews_.clear();
    captions_.clear();
    const auto& rows = strip_.rows();
    const int pages = page_count();
    page_ = std::max(0, std::min(pages - 1, page_));
    const size_t start = static_cast<size_t>(page_) * kPageSize;
    for (size_t i = start; i < rows.size() && i < start + kPageSize; ++i) {
        cells_.push_back(rows[i]);
        const SnippetEntry* entry = strip_.entry(rows[i]);
        cell_reviews_[rows[i]] = entry != nullptr ? valid(entry->review) : "";
    }
    // Captions after the reviews: in Review mode they say the cell's.
    for (LabelId id : cells_) {
        const SnippetEntry* entry = strip_.entry(id);
        captions_[id] = entry != nullptr ? caption_text(*entry) : "";
    }
    page_text_ = rows.empty()
                     ? std::string("none")
                     : std::to_string(start + 1) + "-" +
                           std::to_string(start + cells_.size()) + " of " +
                           std::to_string(rows.size());
    can_go_back_ = page_ > 0;
    can_go_on_ = page_ < pages - 1;
    // The pick lives on the page: what is still on it stays picked.
    std::set<LabelId> kept;
    for (LabelId id : selected_) {
        if (cell_reviews_.count(id) != 0) kept.insert(id);
    }
    selected_ = std::move(kept);
    pick_before_click_.reset();
}

std::string SnippetGrid::caption(LabelId id) const {
    const auto found = captions_.find(id);
    return found == captions_.end() ? std::string() : found->second;
}

void SnippetGrid::refresh_caption(LabelId id) {
    const auto found = captions_.find(id);
    const SnippetEntry* entry = strip_.entry(id);
    if (found == captions_.end() || entry == nullptr) return;
    found->second = caption_text(*entry);
}

void SnippetGrid::set_orientation_shown(bool shown) {
    orientation_shown_ = shown;
    for (LabelId id : cells_) refresh_caption(id);
}

std::string SnippetGrid::caption_text(const SnippetEntry& entry) const {
    std::vector<std::string> parts;
    if (!strip_.shown_class()) {        // all classes, or an object
        parts.push_back(entry.class_name + " \xC2\xB7 " + entry.image_name);
    } else {
        parts.push_back(entry.image_name);
    }
    std::optional<double> rad = entry.orientation_px_rad;
    std::optional<double> deg = entry.orientation_deg;
    if (!orientation_shown_ || mode_ == kGridReview) rad = deg = std::nullopt;
    if (mode_ == kGridReview) {
        // What the cell wears - a click not stored yet included.
        const std::string word = review_word(cell_review(entry.label_id));
        if (!word.empty()) parts.push_back(word);
    }
    if (rad) {
        // + 0.0: a due-right drag's -0.0 reads as 0.
        std::string text = fixed(*rad + 0.0, 3);
        if (text.empty() || text[0] != '-') text = "+" + text;
        parts.push_back(text + " rad");
    }
    if (deg) parts.push_back(fixed(*deg, 1) + "\xC2\xB0 true");
    if (rad && entry.orientation_derived) parts.push_back("auto");
    std::string text;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) text += "   ";
        text += parts[i];
    }
    if (!entry.group.empty()) text += "\n" + entry.group;
    return text;
}

// -- picking for Change class ----------------------------------------------------------

void SnippetGrid::pick(LabelId id, bool ctrl, bool shift) {
    const auto at = std::find(cells_.begin(), cells_.end(), id);
    if (at == cells_.end()) return;
    pick_before_click_.reset();
    const auto anchor =
        anchor_ ? std::find(cells_.begin(), cells_.end(), *anchor_) : cells_.end();
    if (ctrl) {
        if (!selected_.erase(id)) selected_.insert(id);
    } else if (shift && anchor != cells_.end()) {
        auto first = std::min(anchor, at);
        auto last = std::max(anchor, at);
        selected_ = std::set<LabelId>(first, last + 1);
    } else {
        pick_before_click_ = PickBefore{id, selected_, anchor_};
        selected_ = {id};
    }
    anchor_ = id;
}

void SnippetGrid::select_all() {
    selected_ = std::set<LabelId>(cells_.begin(), cells_.end());
    pick_before_click_.reset();
}

bool SnippetGrid::select_none() {
    const bool had = !selected_.empty();
    selected_.clear();
    pick_before_click_.reset();
    return had;
}

std::vector<LabelId> SnippetGrid::selected() const {
    std::vector<LabelId> out;
    for (LabelId id : cells_) {
        if (selected_.count(id) != 0) out.push_back(id);
    }
    return out;
}

std::string SnippetGrid::selected_text() const {
    const size_t n = selected().size();
    if (n == 0) return "Nothing picked";
    return n > 1 ? std::to_string(n) + " picked" : "1 picked";
}

bool SnippetGrid::can_change_class() const {
    return !selected().empty() && !python_strip(class_text).empty();
}

void SnippetGrid::apply_class() {
    // A reject shown but not stored yet goes in first, so the undo order
    // is the order of the clicks.
    flush_review();
    const std::string name = python_strip(class_text);
    std::vector<LabelId> changed;
    for (LabelId id : selected()) {
        if (strip_.entry(id) == nullptr) continue;
        for (const SnippetEntry* view : strip_.stands_for(id)) {
            if (view->class_name != name) changed.push_back(view->label_id);
        }
    }
    if (name.empty() || changed.empty()) return;
    select_none();
    if (on_classes_requested) on_classes_requested(changed, name);
}

// -- modes and marks -------------------------------------------------------------------------

void SnippetGrid::set_mode(const std::string& mode) {
    const std::string chosen =
        mode == kGridReview && review_shown_ ? kGridReview : kGridOrient;
    flush_review();
    mode_ = chosen;
    for (LabelId id : cells_) refresh_caption(id);
}

void SnippetGrid::set_review_shown(bool shown) {
    review_shown_ = shown;
    if (!review_shown_ && mode_ == kGridReview) set_mode(kGridOrient);
}

bool SnippetGrid::key_pressed(char letter, bool escape) {
    if (letter == 'A' && mode_ == kGridReview) {
        accept_page();
        return true;
    }
    if (escape) return select_none();
    return false;
}

std::string SnippetGrid::cell_review(LabelId id) const {
    const auto found = cell_reviews_.find(id);
    return found == cell_reviews_.end() ? "" : found->second;
}

void SnippetGrid::show_review(LabelId id, std::optional<std::string> status) {
    const SnippetEntry* entry = strip_.entry(id);
    const auto cell = cell_reviews_.find(id);
    if (entry == nullptr || cell == cell_reviews_.end()) return;
    cell->second = valid(status ? *status : entry->review);
    refresh_caption(id);
}

void SnippetGrid::refresh_review(LabelId id) {
    if (pending_ && pending_->first == id) return;  // its own click, waiting
    show_review(id);
}

void SnippetGrid::review_clicked(LabelId id, const std::string& asked,
                                 double now) {
    flush_review();
    const SnippetEntry* entry = strip_.entry(id);
    if (entry == nullptr) return;
    const std::string status = valid(entry->review) == asked ? "" : asked;
    if (asked != kReviewRejected) {
        mark(id, status);
        return;
    }
    // A left click: shown now, stored once no double-click followed.
    pending_ = std::make_pair(id, status);
    pending_due_ = now + double_click_;
    show_review(id, status);
}

void SnippetGrid::open_requested(LabelId id) {
    if (pending_ && pending_->first == id) {
        pending_.reset();
        show_review(id);
    }
    auto before = std::move(pick_before_click_);
    pick_before_click_.reset();
    if (before && before->id == id) {
        selected_ = std::move(before->selected);
        anchor_ = before->anchor;
    }
    if (on_open_requested) on_open_requested(id);
}

void SnippetGrid::flush_review() {
    if (!pending_) return;
    const auto [id, status] = *pending_;
    pending_.reset();
    mark(id, status);
}

void SnippetGrid::mark(LabelId id, const std::string& status) {
    // On the cell's label - and, one per object, on every view of its
    // object, as one undo step.
    if (strip_.entry(id) == nullptr) return;    // gone while the click waited
    std::vector<LabelId> marked;
    for (SnippetEntry* view : strip_.stands_for(id)) {
        if (valid(view->review) != status) {
            view->review = status;
            marked.push_back(view->label_id);
        }
    }
    if (marked.size() == 1) {
        if (on_review_marked) on_review_marked(marked.front(), status);
    } else if (!marked.empty()) {
        if (on_reviews_marked) on_reviews_marked(marked, status);
    }
    show_review(id);
}

void SnippetGrid::accept_page() {
    // Only views that have no mark: a marked row is passed over whole, and
    // of an unmarked row's object the unmarked views are accepted.
    if (mode_ != kGridReview) return;
    flush_review();
    std::vector<LabelId> accepted;
    for (LabelId id : cells_) {
        const SnippetEntry* entry = strip_.entry(id);
        if (entry == nullptr || !valid(entry->review).empty()) continue;
        for (SnippetEntry* view : strip_.stands_for(id)) {
            if (valid(view->review).empty()) {
                view->review = kReviewAccepted;
                accepted.push_back(view->label_id);
            }
        }
    }
    if (!accepted.empty() && on_reviews_marked) {
        on_reviews_marked(accepted, kReviewAccepted);
    }
    if (page_ < page_count() - 1) {
        step_page(1);
    } else {
        for (LabelId id : accepted) show_review(id);
    }
}

}  // namespace geolabeller::view
