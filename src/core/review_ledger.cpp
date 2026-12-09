#include "core/review_ledger.h"

#include <algorithm>
#include <cmath>

#include "core/hypot.h"
#include "core/numbers.h"
#include "core/python_lower.h"
#include "core/python_text.h"
#include "core/relocate.h"

namespace geolabeller {

namespace {

const Json* member(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &*found;
}

// str(data.get(key) or ""): what a field holds as text, "" for anything
// Python counts as false.
std::string text_or_empty(const Json& object, const char* key) {
    const Json* value = member(object, key);
    if (value == nullptr || !python_truthy(*value)) return {};
    return python_str(*value);
}

}  // namespace

std::int64_t review_square(double whole) {
    constexpr std::int64_t limit = 4'000'000'000'000'000'000;
    if (std::isnan(whole)) return 0;
    if (whole > static_cast<double>(limit)) return limit;
    if (whole < -static_cast<double>(limit)) return -limit;
    return static_cast<std::int64_t>(whole);
}

// -- notes and verdicts ------------------------------------------------------

std::optional<ReviewNote> outcome_from_record(const Json& record) {
    if (!record.is_object()) return std::nullopt;
    const Json* note = member(record, kOutcomeKey);
    if (note == nullptr || !note->is_object()) return std::nullopt;
    const Json* became = member(*note, "became");
    if (became == nullptr || !became->is_string()) return std::nullopt;
    ReviewNote found;
    found.became = python_strip(became->get_ref<const std::string&>());
    if (found.became.empty()) return std::nullopt;
    const Json* label_id = member(*note, "label_id");
    if (label_id != nullptr && !label_id->is_null()) {
        found.label_id = python_int_of(*label_id);
    }
    found.by = text_or_empty(*note, "by");
    found.at = text_or_empty(*note, "at");
    found.source = text_or_empty(*note, "source");
    // float(note["label_x"]), float(note["label_y"]): both, or neither.
    const Json* label_x = member(*note, "label_x");
    const Json* label_y = member(*note, "label_y");
    if (label_x == nullptr || label_y == nullptr) return found;
    const std::optional<double> x = python_float_of(*label_x);
    if (!x) return found;
    const std::optional<double> y = python_float_of(*label_y);
    if (!y) return found;
    if (std::isfinite(*x) && std::isfinite(*y)) {
        found.label_x = *x;
        found.label_y = *y;
    }
    return found;
}

Json outcome_to_dict(const Verdict& verdict) {
    Json note = Json::object();
    note["became"] = verdict.became;
    if (verdict.label_id) {
        note["label_id"] = *verdict.label_id;
        if (verdict.label_x && verdict.label_y) {
            note["label_x"] = *verdict.label_x;
            note["label_y"] = *verdict.label_y;
        }
    }
    if (!verdict.by.empty()) {
        note["by"] = verdict.by;
        if (!verdict.at.empty()) note["at"] = verdict.at;
    }
    if (!verdict.source.empty()) note["source"] = verdict.source;
    return note;
}

std::string image_key(std::string_view name_or_path) {
    std::string text(name_or_path);
    std::replace(text.begin(), text.end(), '\\', '/');
    // PurePosixPath(text).name
    return python_lower(parse_path_as(text, false).name());
}

Json Verdict::to_dict() const {
    Json data = Json::object();
    data["image"] = image;
    data["x"] = pixel_x;
    data["y"] = pixel_y;
    data["predicted"] = predicted;
    data["score"] = score;
    data["became"] = became;
    if (!source.empty()) data["source"] = source;
    if (label_id) data["label_id"] = *label_id;
    if (!by.empty()) {
        data["by"] = by;
        if (!at.empty()) data["at"] = at;
    }
    if (!group.empty()) data["group"] = group;
    return data;
}

std::optional<Verdict> Verdict::from_dict(const Json& data) {
    if (!data.is_object()) return std::nullopt;
    // A missing field is a KeyError, and a value float() cannot read a
    // TypeError or a ValueError: no verdict, either way.
    const Json* image = member(data, "image");
    const Json* x = member(data, "x");
    const Json* y = member(data, "y");
    const Json* predicted = member(data, "predicted");
    const Json* became = member(data, "became");
    if (image == nullptr || x == nullptr) return std::nullopt;
    const std::optional<double> px = python_float_of(*x);
    if (!px || y == nullptr) return std::nullopt;
    const std::optional<double> py = python_float_of(*y);
    if (!py || predicted == nullptr || became == nullptr) return std::nullopt;

    Verdict verdict;
    verdict.image = python_str(*image);
    verdict.pixel_x = *px;
    verdict.pixel_y = *py;
    verdict.predicted = python_str(*predicted);
    verdict.became = python_str(*became);
    // A score is a detail; the verdict is not.
    double score = 0.0;
    if (const Json* given = member(data, "score")) {
        score = python_float_of(*given).value_or(0.0);
    }
    if (verdict.image.empty() || verdict.became.empty() ||
        !(std::isfinite(verdict.pixel_x) && std::isfinite(verdict.pixel_y))) {
        return std::nullopt;
    }
    const Json* label_id = member(data, "label_id");
    if (label_id != nullptr && !label_id->is_null()) {
        verdict.label_id = python_int_of(*label_id);
    }
    verdict.score = std::isfinite(score) ? score : 0.0;
    verdict.source = text_or_empty(data, "source");
    verdict.by = text_or_empty(data, "by");
    verdict.at = text_or_empty(data, "at");
    verdict.group = text_or_empty(data, "group");
    return verdict;
}

std::vector<Verdict> verdicts_from_project_data(const Json& data) {
    std::vector<Verdict> verdicts;
    if (!data.is_array()) return verdicts;
    for (const Json& item : data) {
        if (std::optional<Verdict> verdict = Verdict::from_dict(item)) {
            verdicts.push_back(std::move(*verdict));
        }
    }
    return verdicts;
}

// -- the index -----------------------------------------------------------------

bool LedgerGoodness::operator<(const LedgerGoodness& other) const {
    if (own != other.own) return own < other.own;
    if (other_class != other.other_class) return !other_class;
    return distance < other.distance;
}

size_t LedgerIndex::BucketHash::operator()(const Bucket& bucket) const noexcept {
    const size_t a = std::hash<std::string>()(bucket.image);
    const auto b = static_cast<std::uint64_t>(bucket.column);
    const auto c = static_cast<std::uint64_t>(bucket.row);
    return a ^ static_cast<size_t>(b * 0x9E3779B97F4A7C15ull) ^
           static_cast<size_t>((c + 0x7F4A7C159E3779B9ull) * 0xC2B2AE3D27D4EB4Full);
}

LedgerIndex::LedgerIndex(const std::vector<Verdict>& verdicts,
                         double tolerance)
    : verdicts_(&verdicts),
      tolerance_(tolerance),
      // max(tolerance, 1e-6), as Python works it out (NaN stays NaN).
      cell_(1e-6 > tolerance ? 1e-6 : tolerance),
      count_(verdicts.size()) {
    for (size_t i = 0; i < verdicts.size(); ++i) {
        const Verdict& verdict = verdicts[i];
        buckets_[{image_key(verdict.image),
                  review_square(python_floordiv(verdict.pixel_x, cell_)),
                  review_square(python_floordiv(verdict.pixel_y, cell_))}]
            .push_back(i);
    }
}

std::vector<LedgerMatch> LedgerIndex::candidates(
    std::string_view image, double pixel_x, double pixel_y,
    const std::optional<std::string>& predicted,
    const std::optional<std::string>& group) const {
    const std::string name = image_key(image);
    const std::int64_t column = review_square(python_floordiv(pixel_x, cell_));
    const std::int64_t row = review_square(python_floordiv(pixel_y, cell_));
    std::vector<LedgerMatch> found;
    for (std::int64_t dx = -1; dx <= 1; ++dx) {
        for (std::int64_t dy = -1; dy <= 1; ++dy) {
            const auto bucket = buckets_.find({name, column + dx, row + dy});
            if (bucket == buckets_.end()) continue;
            for (const size_t index : bucket->second) {
                const Verdict& verdict = (*verdicts_)[index];
                const double distance = python_hypot(verdict.pixel_x - pixel_x,
                                                     verdict.pixel_y - pixel_y);
                if (distance > tolerance_) continue;
                LedgerGoodness goodness;
                if (group && verdict.group == *group) {
                    goodness.own = 0;           // the chip's own group
                } else if (verdict.group.empty() || !group) {
                    goodness.own = 1;           // no group known: any group's
                } else {
                    goodness.own = 2;           // another group's
                }
                goodness.other_class = predicted && verdict.predicted != *predicted;
                goodness.distance = distance;
                found.push_back({goodness, index, &verdict});
            }
        }
    }
    std::stable_sort(found.begin(), found.end(),
                     [](const LedgerMatch& a, const LedgerMatch& b) {
                         return a.goodness < b.goodness;
                     });
    return found;
}

std::optional<LedgerMatch> LedgerIndex::rank(
    std::string_view image, double pixel_x, double pixel_y,
    const std::optional<std::string>& predicted,
    const std::optional<std::string>& group) const {
    std::vector<LedgerMatch> found =
        candidates(image, pixel_x, pixel_y, predicted, group);
    if (found.empty()) return std::nullopt;
    return found.front();
}

const Verdict* LedgerIndex::find(std::string_view image, double pixel_x,
                                 double pixel_y,
                                 const std::optional<std::string>& predicted,
                                 const std::optional<std::string>& group) const {
    const std::optional<LedgerMatch> best =
        rank(image, pixel_x, pixel_y, predicted, group);
    return best ? best->verdict : nullptr;
}

std::vector<size_t> LedgerIndex::within(
    std::string_view image, double pixel_x, double pixel_y, double radius,
    const std::optional<std::string>& group) const {
    const std::string name = image_key(image);
    // max(0.0, float(radius)): NaN is not above 0.0.
    if (!(radius > 0.0)) radius = 0.0;
    const std::int64_t column = review_square(python_floordiv(pixel_x, cell_));
    const std::int64_t row = review_square(python_floordiv(pixel_y, cell_));
    const std::int64_t reach =
        review_square(python_floordiv(radius, cell_)) + 1;
    const auto wanted = [&](const Verdict& verdict) {
        if (group && !verdict.group.empty() && verdict.group != *group) {
            return false;
        }
        return python_hypot(verdict.pixel_x - pixel_x,
                            verdict.pixel_y - pixel_y) <= radius;
    };
    std::vector<size_t> found;
    const double side = 2.0 * static_cast<double>(reach) + 1.0;
    if (side * side <= static_cast<double>(count_) + 9.0) {
        // Python's own way, bucket by bucket.
        for (std::int64_t dx = -reach; dx <= reach; ++dx) {
            for (std::int64_t dy = -reach; dy <= reach; ++dy) {
                const auto bucket = buckets_.find({name, column + dx, row + dy});
                if (bucket == buckets_.end()) continue;
                for (const size_t index : bucket->second) {
                    if (wanted((*verdicts_)[index])) found.push_back(index);
                }
            }
        }
        return found;
    }
    // A reach wider than there are entries: every entry looked at once, in
    // the same order - by bucket column, then row, then as given.
    struct Met {
        std::int64_t column;
        std::int64_t row;
        size_t index;
    };
    std::vector<Met> met;
    for (size_t index = 0; index < verdicts_->size(); ++index) {
        const Verdict& verdict = (*verdicts_)[index];
        if (image_key(verdict.image) != name) continue;
        const std::int64_t c = review_square(python_floordiv(verdict.pixel_x, cell_));
        const std::int64_t r = review_square(python_floordiv(verdict.pixel_y, cell_));
        if (c < column - reach || c > column + reach || r < row - reach ||
            r > row + reach) {
            continue;
        }
        if (wanted(verdict)) met.push_back({c, r, index});
    }
    std::sort(met.begin(), met.end(), [](const Met& a, const Met& b) {
        if (a.column != b.column) return a.column < b.column;
        if (a.row != b.row) return a.row < b.row;
        return a.index < b.index;
    });
    found.reserve(met.size());
    for (const Met& m : met) found.push_back(m.index);
    return found;
}

const Verdict* find_verdict(const std::vector<Verdict>& verdicts,
                            std::string_view image, double pixel_x,
                            double pixel_y, double tolerance,
                            const std::optional<std::string>& predicted,
                            const std::optional<std::string>& group) {
    return LedgerIndex(verdicts, tolerance)
        .find(image, pixel_x, pixel_y, predicted, group);
}

}  // namespace geolabeller
