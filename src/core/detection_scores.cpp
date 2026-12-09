#include "core/detection_scores.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>

#include "core/numbers.h"
#include "core/numpy_sum.h"
#include "core/python_text.h"

namespace geolabeller::detection {

namespace {

// The area under a precision-recall curve, as numpy works it out from the
// hits counted down a list in order: precision hits / seen, recall hits /
// ``total``, the precision made non-increasing from the end, the steps in
// recall times it, summed pairwise.
double area_under(const std::vector<std::int64_t>& hits, double total) {
    const size_t n = hits.size();
    std::vector<double> precision(n);
    std::vector<double> recall(n);
    for (size_t k = 0; k < n; ++k) {
        precision[k] = static_cast<double>(hits[k]) / static_cast<double>(k + 1);
        recall[k] = static_cast<double>(hits[k]) / total;
    }
    // np.maximum.accumulate(precision[::-1])[::-1]
    for (size_t k = n; k-- > 1;) {
        precision[k - 1] = std::max(precision[k - 1], precision[k]);
    }
    std::vector<double> area(n);
    double before = 0.0;
    for (size_t k = 0; k < n; ++k) {
        area[k] = (recall[k] - before) * precision[k];
        before = recall[k];
    }
    // float((...).sum()): the sum from numpy's identity, 0.0.
    return 0.0 + numpy_sum(area.data(), n);
}

// np.argmax of a row: the first of the largest, the first NaN if any.
size_t argmax(const float* row, size_t n) {
    size_t best = 0;
    for (size_t i = 0; i < n; ++i) {
        if (std::isnan(row[i])) return i;
        if (row[i] > row[best]) best = i;
    }
    return best;
}

void check_rows(std::span<const float> probs, size_t outputs, size_t rows) {
    if (outputs == 0 || probs.size() != rows * outputs) {
        throw std::invalid_argument(
            "the probabilities are not a row of outputs for each label");
    }
}

// d[key], or Python's KeyError.
const Json& item(const Json& object, const char* key) {
    if (!object.is_object() || !object.contains(key)) {
        throw std::out_of_range(std::string("'") + key + "'");
    }
    return object.at(key);
}

// A number as a format spec takes one: bools are 1 and 0.
double formattable(const Json& value, const char* key) {
    if (value.is_number() || value.is_boolean()) {
        return python_float_of(value).value_or(0.0);
    }
    throw std::invalid_argument(std::string("'") + key + "' is not a number");
}

// pct(): "-" for None, else f"{value:.0%}".
std::string percent(const Json& value, const char* key) {
    if (value.is_null()) return "-";
    return python_percent(formattable(value, key), 0);
}

}  // namespace

double average_precision(std::span<const float> scores,
                         const std::vector<bool>& truth) {
    if (scores.size() != truth.size()) {
        throw std::invalid_argument("a truth for every score");
    }
    const auto total = static_cast<std::int64_t>(
        std::count(truth.begin(), truth.end(), true));
    if (total == 0) return 0.0;
    // np.argsort(-scores, kind="stable"): NaN last.
    std::vector<size_t> order(scores.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        const float x = -scores[a];
        const float y = -scores[b];
        if (std::isnan(x)) return false;
        if (std::isnan(y)) return true;
        return x < y;
    });
    std::vector<std::int64_t> hits(order.size());
    std::int64_t running = 0;
    for (size_t k = 0; k < order.size(); ++k) {
        if (truth[order[k]]) ++running;
        hits[k] = running;
    }
    return area_under(hits, static_cast<double>(total));
}

Json score_ratio(std::int64_t a, std::int64_t b) {
    if (b == 0) return nullptr;
    return round_decimal(static_cast<double>(a) / static_cast<double>(b), 4);
}

Json detector_scores(std::span<const float> probs, size_t outputs,
                     std::span<const std::int64_t> y,
                     const std::vector<std::string>& classes, double threshold) {
    const size_t n = y.size();
    check_rows(probs, outputs, n);
    // 1.0 - probs[:, 0] stays 32-bit; the Python float threshold is made
    // one too when it is compared with it.
    const auto at = static_cast<float>(threshold);
    std::vector<float> objectness(n);
    std::vector<std::int64_t> named(n, 1);
    std::vector<bool> found(n);
    std::vector<bool> is_object(n);
    for (size_t i = 0; i < n; ++i) {
        const float* row = probs.data() + i * outputs;
        objectness[i] = 1.0f - row[0];
        if (outputs > 1) {
            named[i] = static_cast<std::int64_t>(argmax(row + 1, outputs - 1)) + 1;
        }
        found[i] = objectness[i] >= at;
        is_object[i] = y[i] > 0;
    }
    std::int64_t labels = 0, hits = 0, said = 0, false_alarms = 0, named_right = 0;
    for (size_t i = 0; i < n; ++i) {
        labels += is_object[i] ? 1 : 0;
        said += found[i] ? 1 : 0;
        if (found[i] && is_object[i]) {
            ++hits;
            if (named[i] == y[i]) ++named_right;
        }
        if (found[i] && !is_object[i]) ++false_alarms;
    }
    const auto negatives = static_cast<std::int64_t>(n) - labels;
    Json out = Json::object();
    out["threshold"] = threshold;
    out["labels"] = labels;
    out["hard_negatives"] = negatives;
    out["recall"] = score_ratio(hits, labels);
    out["precision"] = score_ratio(hits, said);
    out["false_alarms"] = score_ratio(false_alarms, negatives);
    out["class_right"] = score_ratio(named_right, hits);
    out["average_precision"] =
        round_decimal(average_precision(objectness, is_object), 4);
    out["classes"] = Json::object();
    for (size_t c = 1; c <= classes.size(); ++c) {
        const auto k = static_cast<std::int64_t>(c);
        std::int64_t of_class = 0, said_class = 0, right = 0;
        for (size_t i = 0; i < n; ++i) {
            of_class += y[i] == k ? 1 : 0;
            const bool says = found[i] && named[i] == k;
            said_class += says ? 1 : 0;
            right += says && y[i] == k ? 1 : 0;
        }
        Json entry = Json::object();
        entry["labels"] = of_class;
        entry["recall"] = score_ratio(right, of_class);
        entry["precision"] = score_ratio(right, said_class);
        // A name given twice keeps its first place and its last scores.
        out["classes"][classes[c - 1]] = std::move(entry);
    }
    return out;
}

Json namer_scores(std::span<const float> probs, size_t outputs,
                  std::span<const std::int64_t> y,
                  const std::vector<std::string>& classes) {
    const size_t n = y.size();
    if (n > 0) check_rows(probs, outputs, n);
    std::vector<std::int64_t> named(n, 0);
    for (size_t i = 0; i < n; ++i) {
        named[i] = static_cast<std::int64_t>(argmax(probs.data() + i * outputs, outputs));
    }
    std::int64_t right = 0;
    for (size_t i = 0; i < n; ++i) right += named[i] == y[i] ? 1 : 0;
    Json out = Json::object();
    out["labels"] = static_cast<std::int64_t>(n);
    out["right"] = score_ratio(right, static_cast<std::int64_t>(n));
    out["classes"] = Json::object();
    for (size_t c = 0; c < classes.size(); ++c) {
        const auto k = static_cast<std::int64_t>(c);
        std::int64_t of_class = 0, class_right = 0;
        for (size_t i = 0; i < n; ++i) {
            of_class += y[i] == k ? 1 : 0;
            class_right += named[i] == k && y[i] == k ? 1 : 0;
        }
        Json entry = Json::object();
        entry["labels"] = of_class;
        entry["right"] = score_ratio(class_right, of_class);
        out["classes"][classes[c]] = std::move(entry);
    }
    return out;
}

std::string scores_summary(const Json& scores) {
    if (!scores.is_object() || !python_truthy(scores)) return "";
    const auto detector = scores.find("detector");
    if (detector == scores.end() || !python_truthy(*detector)) return "";
    const Json& d = *detector;
    std::string text = "On the test split (" + python_str(item(d, "labels")) +
                       " labels, " + python_str(item(d, "hard_negatives")) +
                       " hard negatives) at " +
                       python_fixed(formattable(item(d, "threshold"), "threshold"), 2) +
                       ": found " + percent(item(d, "recall"), "recall") +
                       " of the labels (precision " +
                       percent(item(d, "precision"), "precision") + ") and took " +
                       percent(item(d, "false_alarms"), "false_alarms") +
                       " of the hard negatives for objects; average precision " +
                       python_fixed(formattable(item(d, "average_precision"),
                                                "average_precision"),
                                    2) +
                       "; class right " + percent(item(d, "class_right"), "class_right");
    const auto namer = scores.find("namer");
    if (namer != scores.end() && python_truthy(*namer)) {
        const Json& n = *namer;
        const bool labelled = n.is_object() && n.contains("labels") &&
                              python_truthy(n.at("labels"));
        if (labelled) {
            text += " (" + percent(item(n, "right"), "right") + " with the second look)";
        }
    }
    return text;
}

// -- proposals against known objects -----------------------------------------------

Json MatchRecord::to_json() const {
    Json out = Json::object();
    out["image"] = image;
    out["score"] = score;
    out["hit"] = hit;
    out["class_right"] = class_right;
    out["class"] = class_name ? Json(*class_name) : Json(nullptr);
    out["decoy"] = decoy;
    return out;
}

std::vector<MatchRecord> match(const std::vector<Proposed>& proposals,
                               const std::vector<Known>& known) {
    std::map<std::string, std::vector<const Known*>> by_image;
    for (const Known& k : known) by_image[k.image].push_back(&k);
    std::set<std::string> names;
    for (const Proposed& p : proposals) names.insert(p.image);
    for (const auto& [name, objects] : by_image) names.insert(name);
    // (p.x - k.x) ** 2 + (p.y - k.y) ** 2, as Python's float power works it.
    const auto squared = [](const Proposed& p, const Known& k) {
        return std::pow(p.x - k.x, 2.0) + std::pow(p.y - k.y, 2.0);
    };
    std::vector<MatchRecord> records;
    for (const std::string& name : names) {
        std::vector<const Known*> objects;
        std::vector<const Known*> decoys;
        const auto here = by_image.find(name);
        if (here != by_image.end()) {
            for (const Known* k : here->second) {
                (k->decoy ? decoys : objects).push_back(k);
            }
        }
        std::vector<bool> found(objects.size(), false);
        std::vector<const Proposed*> mine;
        for (const Proposed& p : proposals) {
            if (p.image == name) mine.push_back(&p);
        }
        // sorted(..., key=lambda p: -p.score)
        std::stable_sort(mine.begin(), mine.end(),
                         [](const Proposed* a, const Proposed* b) {
                             return -a->score < -b->score;
                         });
        for (const Proposed* p : mine) {
            std::optional<size_t> best;
            double best_d = 0.0;
            for (size_t i = 0; i < objects.size(); ++i) {
                if (found[i]) continue;
                const double d = squared(*p, *objects[i]);
                if (d <= std::pow(objects[i]->radius, 2.0) && (!best || d < best_d)) {
                    best = i;
                    best_d = d;
                }
            }
            bool on_decoy = false;
            if (!best) {
                on_decoy = std::any_of(decoys.begin(), decoys.end(),
                                       [&](const Known* k) {
                                           return squared(*p, *k) <=
                                                  std::pow(k->radius, 2.0);
                                       });
            }
            if (best) found[*best] = true;
            MatchRecord record;
            record.image = name;
            record.score = p->score;
            record.hit = best.has_value();
            record.class_right =
                best.has_value() && objects[*best]->class_name == p->class_name;
            if (best) record.class_name = objects[*best]->class_name;
            record.decoy = on_decoy;
            records.push_back(std::move(record));
        }
    }
    return records;
}

Json Summary::to_json() const {
    Json out = Json::object();
    out["objects"] = objects;
    out["images"] = images;
    out["average_precision"] = average_precision;
    out["rows"] = Json::array();
    for (const ThresholdRow& row : rows) {
        Json entry = Json::object();
        entry["threshold"] = row.threshold;
        entry["proposals"] = row.proposals;
        entry["found"] = row.found;
        entry["recall"] = row.recall;
        entry["precision"] = row.precision;
        entry["false_per_image"] = row.false_per_image;
        entry["false_on_decoys"] = row.false_on_decoys;
        entry["class_right"] = row.class_right;
        out["rows"].push_back(std::move(entry));
    }
    return out;
}

Summary summary(const std::vector<MatchRecord>& records,
                const std::vector<Known>& known, std::int64_t images,
                const std::vector<double>& thresholds) {
    Summary out;
    out.objects = static_cast<std::int64_t>(
        std::count_if(known.begin(), known.end(),
                      [](const Known& k) { return !k.decoy; }));
    out.images = images;
    std::vector<const MatchRecord*> ordered;
    for (const MatchRecord& r : records) ordered.push_back(&r);
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const MatchRecord* a, const MatchRecord* b) {
                         return -a->score < -b->score;
                     });
    if (!ordered.empty()) {
        std::vector<std::int64_t> hits(ordered.size());
        std::int64_t running = 0;
        for (size_t k = 0; k < ordered.size(); ++k) {
            if (ordered[k]->hit) ++running;
            hits[k] = running;
        }
        out.average_precision = area_under(
            hits, static_cast<double>(std::max<std::int64_t>(out.objects, 1)));
    }
    const auto at_least_one = [](std::int64_t n) {
        return static_cast<double>(std::max<std::int64_t>(n, 1));
    };
    for (const double t : thresholds) {
        ThresholdRow row;
        row.threshold = t;
        std::int64_t found = 0, false_alarms = 0, decoys = 0, class_right = 0;
        for (const MatchRecord& r : records) {
            if (!(r.score >= t)) continue;
            ++row.proposals;
            if (r.hit) {
                ++found;
                class_right += r.class_right ? 1 : 0;
            } else {
                ++false_alarms;
                decoys += r.decoy ? 1 : 0;
            }
        }
        row.found = found;
        row.recall = static_cast<double>(found) / at_least_one(out.objects);
        row.precision = static_cast<double>(found) / at_least_one(row.proposals);
        row.false_per_image = static_cast<double>(false_alarms) / at_least_one(images);
        row.false_on_decoys = decoys;
        row.class_right = static_cast<double>(class_right) / at_least_one(found);
        out.rows.push_back(row);
    }
    return out;
}

std::vector<std::pair<std::string, double>> per_class_recall(
    const std::vector<MatchRecord>& records, const std::vector<Known>& known,
    double threshold) {
    std::map<std::string, std::int64_t> found;
    for (const MatchRecord& r : records) {
        if (r.hit && r.score >= threshold && r.class_name) ++found[*r.class_name];
    }
    std::map<std::string, std::int64_t> totals;
    for (const Known& k : known) {
        if (!k.decoy) ++totals[k.class_name];
    }
    std::vector<std::pair<std::string, double>> out;
    for (const auto& [name, n] : totals) {
        const auto hit = found.find(name);
        const std::int64_t count = hit == found.end() ? 0 : hit->second;
        out.emplace_back(name, static_cast<double>(count) / static_cast<double>(n));
    }
    return out;
}

}  // namespace geolabeller::detection
