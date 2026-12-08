#include "core/duplicates.h"

#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

#include "core/canonical_path.h"
#include "core/hypot.h"

namespace geolabeller {

namespace {

// Python's a // b for floats (float_floor_div): not floor(a / b), which
// rounds 1.0 / 0.1 up to 10 where 1.0 // 0.1 is 9. The square a label
// falls in decides which of two labels as near is met first, so the
// squares are Python's.
double python_floordiv(double a, double b) {
    double mod = std::fmod(a, b);
    double div = (a - mod) / b;
    if (mod != 0.0 && (b < 0.0) != (mod < 0.0)) div -= 1.0;
    if (div != 0.0) {
        double whole = std::floor(div);
        if (div - whole > 0.5) whole += 1.0;
        return whole;
    }
    return std::copysign(0.0, a / b);
}

// A whole number of squares as an integer. Python's are unbounded; here
// one past any image a file could hold stays put, with room left to step
// to the square beside it.
std::int64_t square_index(double whole) {
    constexpr std::int64_t limit = 4'000'000'000'000'000'000;
    if (std::isnan(whole)) return 0;
    if (whole > static_cast<double>(limit)) return limit;
    if (whole < -static_cast<double>(limit)) return -limit;
    return static_cast<std::int64_t>(whole);
}

struct Square {
    std::int64_t column = 0;
    std::int64_t row = 0;
    bool operator==(const Square&) const = default;
};

struct SquareHash {
    size_t operator()(const Square& square) const noexcept {
        const std::uint64_t a = static_cast<std::uint64_t>(square.column);
        const std::uint64_t b = static_cast<std::uint64_t>(square.row);
        return static_cast<size_t>((a * 0x9E3779B97F4A7C15ull) ^
                                   (b + 0x7F4A7C159E3779B9ull + (a << 6) +
                                    (a >> 2)));
    }
};

Square square_of(double x, double y, double cell) {
    return {square_index(python_floordiv(x, cell)),
            square_index(python_floordiv(y, cell))};
}

bool placed(double x, double y) {
    return std::isfinite(x) && std::isfinite(y);
}

// The side of a grid square for a distance: max(distance, 1e-6) as Python
// works it out.
double cell_for(double distance) {
    return 1e-6 > distance ? 1e-6 : distance;
}

// The labels by the ``cell``-sized square each lies in. Everything within
// ``cell`` of a point is in the nine squares around its own, so a check
// costs the labels near the point, not the image's.
class Grid {
public:
    explicit Grid(double cell) : cell_(cell) {}

    // A label with no place on the image is near nothing, and is left out
    // (the Python app stops with an error on one).
    void add(const Label& label) {
        if (!placed(label.pixel_x, label.pixel_y)) return;
        squares_[square_of(label.pixel_x, label.pixel_y, cell_)].push_back(
            &label);
    }

    // ``visit`` for each label in the nine squares around (x, y): columns
    // left to right, down each column, and a square's labels in the order
    // they were added.
    template <typename Visit>
    void around(double x, double y, Visit&& visit) const {
        if (!placed(x, y)) return;
        const Square centre = square_of(x, y, cell_);
        for (std::int64_t dx = -1; dx <= 1; ++dx) {
            for (std::int64_t dy = -1; dy <= 1; ++dy) {
                const auto found =
                    squares_.find({centre.column + dx, centre.row + dy});
                if (found == squares_.end()) continue;
                for (const Label* label : found->second) visit(*label);
            }
        }
    }

private:
    double cell_;
    std::unordered_map<Square, std::vector<const Label*>, SquareHash> squares_;
};

}  // namespace

std::string duplicate_policy_text(std::string_view name) {
    for (const DuplicatePolicy& policy : kDuplicatePolicies) {
        if (name == policy.name) return policy.text;
    }
    return std::string(name);
}

DuplicateOptions DuplicateOptions::checked() const {
    DuplicateOptions out;
    for (const DuplicatePolicy& known : kDuplicatePolicies) {
        if (policy == known.name) out.policy = policy;
    }
    if (!std::isnan(distance_px)) {
        // min(max(value, 0.0), 10000.0)
        double value = 0.0 > distance_px ? 0.0 : distance_px;
        if (kMaxDuplicateDistancePx < value) value = kMaxDuplicateDistancePx;
        out.distance_px = value;
    }
    return out;
}

std::string Overlap::image_name() const { return base_name(image_path); }

std::set<LabelId> nearby_ids(const Project& project,
                             std::span<const ImagePlace> places,
                             double distance) {
    std::set<LabelId> ids;
    if (std::isnan(distance)) return ids;
    // The places by the path they name, as spelled.
    std::vector<std::vector<const ImagePlace*>> wanted;
    std::unordered_map<std::string_view, size_t> slot_of;
    for (const ImagePlace& place : places) {
        const auto [found, added] =
            slot_of.try_emplace(place.image_path, wanted.size());
        if (added) wanted.emplace_back();
        wanted[found->second].push_back(&place);
    }
    const double cell = cell_for(distance);
    for (const std::vector<const ImagePlace*>& points : wanted) {
        const ImageEntry* image = project.image(points.front()->image_path);
        if (image == nullptr) continue;
        Grid grid(cell);
        for (const Label& label : image->labels) grid.add(label);
        for (const ImagePlace* point : points) {
            grid.around(point->x, point->y, [&](const Label& label) {
                if (python_hypot(label.pixel_x - point->x,
                                 label.pixel_y - point->y) <= distance) {
                    ids.insert(label.id);
                }
            });
        }
    }
    return ids;
}

std::vector<Overlap> find_overlaps(const Project& project,
                                   std::span<const LabelId> new_ids,
                                   double distance) {
    std::vector<Overlap> overlaps;
    if (std::isnan(distance)) return overlaps;
    const std::unordered_set<LabelId> fresh(new_ids.begin(), new_ids.end());
    const double cell = cell_for(distance);
    for (const auto& image : project.images()) {
        Grid olds(cell);
        bool any_old = false;
        for (const Label& label : image->labels) {
            if (fresh.contains(label.id)) continue;
            olds.add(label);
            any_old = true;
        }
        if (!any_old) continue;
        for (const Label& label : image->labels) {
            if (!fresh.contains(label.id)) continue;
            // The nearest; of two as near, the one met first.
            const Label* nearest = nullptr;
            double nearest_at = 0.0;
            olds.around(label.pixel_x, label.pixel_y, [&](const Label& old) {
                const double away = python_hypot(old.pixel_x - label.pixel_x,
                                                 old.pixel_y - label.pixel_y);
                if (nearest == nullptr || away < nearest_at) {
                    nearest = &old;
                    nearest_at = away;
                }
            });
            if (nearest == nullptr || !(nearest_at <= distance)) continue;
            overlaps.push_back(
                {image->path, nearest->id, label.id, nearest_at, kKeepBoth});
        }
    }
    return overlaps;
}

void decide_overlaps(std::vector<Overlap>& overlaps, std::string_view keep) {
    for (Overlap& overlap : overlaps) overlap.keep = std::string(keep);
}

RemovedDuplicates resolve_overlaps(Project& project,
                                   const std::vector<Overlap>& overlaps) {
    RemovedDuplicates removed;
    std::unordered_set<LabelId> old_gone;
    std::unordered_set<LabelId> new_gone;
    for (const Overlap& overlap : overlaps) {
        if (overlap.keep == kKeepOld) {
            if (!new_gone.insert(overlap.new_id).second) continue;
            project.remove_label(overlap.new_id);
            removed.removed_new.push_back(overlap.new_id);
        } else if (overlap.keep == kKeepNew) {
            if (!old_gone.insert(overlap.old_id).second) continue;
            project.remove_label(overlap.old_id);
            removed.removed_old.push_back(overlap.old_id);
        }
    }
    return removed;
}

std::string describe_duplicates(const std::vector<LabelId>& removed_old,
                                const std::vector<LabelId>& removed_new,
                                size_t pairs) {
    if (pairs == 0) return {};
    const auto plural = [](size_t n) { return n == 1 ? "" : "s"; };
    std::vector<std::string> parts;
    if (!removed_new.empty()) {
        const size_t n = removed_new.size();
        parts.push_back(std::to_string(n) + " duplicate" + plural(n) +
                        " dropped, keeping the labels already here");
    }
    if (!removed_old.empty()) {
        const size_t n = removed_old.size();
        parts.push_back(std::to_string(n) + " label" + plural(n) +
                        " already here replaced by the new");
    }
    const size_t removed = removed_new.size() + removed_old.size();
    if (pairs > removed) {
        const size_t kept = pairs - removed;
        parts.push_back(std::to_string(kept) + " possible duplicate" +
                        plural(kept) + " kept");
    }
    std::string clause = "; ";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) clause += "; ";
        clause += parts[i];
    }
    return clause;
}

SettledDuplicates settle_duplicates(Project& project,
                                    std::span<const LabelId> new_ids,
                                    const DuplicateOptions& options,
                                    const AskDuplicates& ask,
                                    const std::string& old_name,
                                    const std::string& new_name) {
    std::vector<Overlap> overlaps =
        find_overlaps(project, new_ids, options.distance_px);
    if (overlaps.empty()) return {};
    if (options.policy == kAskDuplicates) {
        if (!ask || !ask(overlaps, old_name, new_name)) {
            decide_overlaps(overlaps, kKeepBoth);
        }
    } else {
        decide_overlaps(overlaps, options.policy);
    }
    RemovedDuplicates removed = resolve_overlaps(project, overlaps);
    SettledDuplicates settled;
    settled.clause = describe_duplicates(removed.removed_old,
                                         removed.removed_new, overlaps.size());
    settled.removed_old = std::move(removed.removed_old);
    settled.removed_new = std::move(removed.removed_new);
    return settled;
}

}  // namespace geolabeller
