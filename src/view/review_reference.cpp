#include "view/review_reference.h"

#include <algorithm>
#include <map>
#include <tuple>

#include "core/chip_source.h"
#include "core/python_text.h"
#include "core/review_ledger.h"

namespace geolabeller::view {

namespace {

// One example's place and class, as the strip tells two sets apart.
using ExampleKey = std::tuple<std::string, std::int64_t, std::int64_t, std::string>;

ExampleKey key_of(const LearnExample& e) {
    return {e.image_path, python_round_int(e.pixel_x), python_round_int(e.pixel_y),
            e.class_name};
}

std::string plural(std::int64_t n, const std::string& word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

// Python's a // b for whole numbers.
int floor_div(int a, int b) {
    const int q = a / b;
    return (a % b != 0 && (a < 0) != (b < 0)) ? q - 1 : q;
}

}  // namespace

std::string reference_origin_text(ExampleOrigin origin) {
    switch (origin) {
    case ExampleOrigin::Verdict:
        return "a verdict given here";
    case ExampleOrigin::Memory:
        return "reviewed in an earlier round";
    case ExampleOrigin::Label:
        return "a label in the project";
    }
    return std::string(origin_name(origin));
}

ReviewReference::ReviewReference(int columns, bool shown)
    : columns_(std::clamp(columns, 1, kReferenceMaxColumns)), shown_(shown) {}

std::optional<std::string> ReviewReference::chosen() const {
    if (index_ < 0 || index_ >= static_cast<int>(choices_.size())) return std::nullopt;
    return choices_[static_cast<size_t>(index_)].data;
}

std::string ReviewReference::tile_text(size_t index) const {
    const LearnExample& e = examples_.at(index);
    return e.image_path + "  (" + python_fixed(e.pixel_x, 0) + ", " +
           python_fixed(e.pixel_y, 0) + ")\n" + reference_origin_text(e.origin);
}

bool ReviewReference::has_picture(size_t index) const {
    return index < pictures_.size() && pictures_[index];
}

int ReviewReference::pictures() const {
    return static_cast<int>(std::count(pictures_.begin(), pictures_.end(), true));
}

int ReviewReference::tile_px(int viewport_width, int panel_width) const {
    const int width = viewport_width ? viewport_width
                                     : (panel_width ? panel_width : kReferenceFallbackWidth);
    return std::max(kReferenceMinTilePx,
                    floor_div(width - kReferenceSpacing * (columns_ - 1) - 2, columns_));
}

bool ReviewReference::set_columns(int value) {
    value = std::clamp(value, 1, kReferenceMaxColumns);
    if (value == columns_) return false;
    columns_ = value;           // the tiles move and resize, pictures kept
    return true;
}

void ReviewReference::set_classes(const std::vector<std::pair<std::string, int>>& counts) {
    // The classes with examples and how many, Ignore last; the choice
    // kept while its class is offered, else the first.
    const std::optional<std::string> current = chosen();
    std::vector<std::pair<std::string, int>> sorted = counts;
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
        const bool a_ignore = a.first == kIgnore;
        const bool b_ignore = b.first == kIgnore;
        if (a_ignore != b_ignore) return !a_ignore;
        return a.first < b.first;
    });
    choices_.clear();
    for (const auto& [name, n] : sorted) {
        choices_.push_back({learn_class_label(name) + " (" + std::to_string(n) + ")", name});
    }
    int found = -1;
    if (current) {
        for (size_t i = 0; i < choices_.size(); ++i) {
            if (choices_[i].data == current) {
                found = static_cast<int>(i);
                break;
            }
        }
    }
    index_ = choices_.empty() ? -1 : std::max(found, 0);
}

bool ReviewReference::set_examples(std::vector<LearnExample> examples,
                                   const std::string& text) {
    // True when the tiles were made anew (the set changed): their pictures
    // are to be asked for.
    bool same = examples.size() == examples_.size();
    for (size_t i = 0; same && i < examples.size(); ++i) {
        same = key_of(examples[i]) == key_of(examples_[i]);
    }
    if (same) {
        // The line as for a new set: given no words, the old ones stayed
        // (Python 3.0.0).
        count_ = !text.empty() ? text : (examples_.empty() ? kReferenceNoneYet : "");
        return false;
    }
    examples_ = std::move(examples);
    pictures_.assign(examples_.size(), false);
    count_ = !text.empty() ? text : (examples_.empty() ? kReferenceNoneYet : "");
    return true;
}

void ReviewReference::refresh(const ReviewGrid& grid, const Project* project, bool force) {
    if (!shown_) return;
    if (!force && !dirty_) return;      // a cursor step gathers nothing
    dirty_ = false;
    static const Project none;
    const std::vector<LearnExample> examples =
        gather_learn_examples(project ? *project : none, grid.chips());
    set_classes(count_learn_classes(examples));
    const std::optional<std::string> class_name = chosen();
    // When each place was given its verdict here: the newest first.
    std::map<std::tuple<std::string, std::int64_t, std::int64_t>, std::uint64_t> when;
    for (const Chip& chip : grid.chips()) {
        if (!chip.verdict) continue;
        const auto seq = grid.verdict_seq().find(chip.key);
        when[{chip.image_path, python_round_int(chip.pixel_x), python_round_int(chip.pixel_y)}] =
            seq == grid.verdict_seq().end() ? 0 : seq->second;
    }
    const auto rank = [](ExampleOrigin origin) {
        return origin == ExampleOrigin::Verdict ? 0 : origin == ExampleOrigin::Memory ? 1 : 2;
    };
    const auto when_of = [&when](const LearnExample& e) -> std::uint64_t {
        const auto at = when.find(
            {e.image_path, python_round_int(e.pixel_x), python_round_int(e.pixel_y)});
        return at == when.end() ? 0 : at->second;
    };
    std::vector<LearnExample> wanted;
    for (const LearnExample& e : examples) {
        if (class_name && e.class_name == *class_name) wanted.push_back(e);
    }
    std::stable_sort(wanted.begin(), wanted.end(),
                     [&](const LearnExample& a, const LearnExample& b) {
                         const int ra = rank(a.origin);
                         const int rb = rank(b.origin);
                         if (ra != rb) return ra < rb;
                         return when_of(a) > when_of(b);
                     });
    std::vector<LearnExample> shown(
        wanted.begin(),
        wanted.begin() + std::min<size_t>(wanted.size(), kReferenceMaxShown));
    std::string text;
    if (class_name && !wanted.empty()) {
        std::int64_t here = 0, earlier = 0, labels = 0;
        for (const LearnExample& e : wanted) {
            if (e.origin == ExampleOrigin::Verdict) ++here;
            if (e.origin == ExampleOrigin::Memory) ++earlier;
            if (e.origin == ExampleOrigin::Label) ++labels;
        }
        std::vector<std::string> parts;
        if (here) parts.push_back(plural(here, "verdict") + " here");
        if (earlier) parts.push_back(std::to_string(earlier) + " from earlier rounds");
        if (labels) parts.push_back(plural(labels, "label"));
        text = std::to_string(wanted.size()) + " " + learn_class_label(*class_name);
        if (wanted.size() > shown.size()) {
            text += ", the first " + std::to_string(shown.size()) + " shown";
        }
        text += " - ";
        for (size_t i = 0; i < parts.size(); ++i) text += (i ? ", " : "") + parts[i];
        text += ".";
    }
    // The reads are of the examples gathered now: a set the same by its
    // keys keeps its tiles (and their places as first gathered), but a
    // place moved within its rounding is read where it is now.
    if (set_examples(shown, text) || force) {
        ++generation_;
        reads_.clear();
        const int chip_px = grid.options().chip_px;
        for (size_t i = 0; i < shown.size(); ++i) {
            const LearnExample& e = shown[i];
            reads_.push_back({generation_, static_cast<int>(i), e.image_path, e.pixel_x,
                              e.pixel_y, chip_px});
        }
    }
}

std::vector<ReferenceRead> ReviewReference::take_reads() {
    std::vector<ReferenceRead> out = std::move(reads_);
    reads_.clear();
    return out;
}

void ReviewReference::take_pixels(std::uint64_t generation, int index, bool ok) {
    if (generation != generation_ || !ok) return;
    if (index >= 0 && index < static_cast<int>(pictures_.size())) {
        pictures_[static_cast<size_t>(index)] = true;
    }
}

bool ReviewReference::choose(int index, const ReviewGrid& grid, const Project* project) {
    if (index < 0 || index >= static_cast<int>(choices_.size()) || index == index_) {
        return false;
    }
    index_ = index;
    refresh(grid, project, true);
    return true;
}

void ReviewReference::set_shown(bool on, const ReviewGrid& grid, const Project* project) {
    if (on == shown_) return;
    shown_ = on;
    if (on) refresh(grid, project, true);
}

void ReviewReference::shown_again(const ReviewGrid& grid, const Project* project) {
    if (grid.chips().empty()) return;
    if (pictures() < static_cast<int>(examples_.size())) refresh(grid, project, true);
}

void ReviewReference::follow(const ReviewGrid& grid, const Project* project) {
    if (grid.verdict_changes() != seen_changes_) dirty_ = true;
    const bool rebuilt = grid.rebuilds() != seen_rebuilds_;
    const bool refreshed = grid.refreshes() != seen_refreshes_;
    const int chip_px = grid.options().chip_px;
    const bool resized = seen_chip_px_ && *seen_chip_px_ != chip_px;
    seen_changes_ = grid.verdict_changes();
    seen_rebuilds_ = grid.rebuilds();
    seen_refreshes_ = grid.refreshes();
    seen_chip_px_ = chip_px;
    if (rebuilt || resized) {
        refresh(grid, project, true);
    } else if (refreshed) {
        refresh(grid, project, false);
    }
}

}  // namespace geolabeller::view
