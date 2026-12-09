#include "view/detection_session.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>

namespace geolabeller::detection {

namespace ts = raster::trainingset;

namespace {

// _some: ``count`` of ``rows`` (all of them when there are no more) -
// np.sort(rng.choice(rows, count, replace=False)).
std::vector<std::int64_t> some(const std::vector<std::int64_t>& rows,
                               std::int64_t count, NumpyGenerator& rng) {
    count = std::max<std::int64_t>(0, count);
    if (static_cast<std::int64_t>(rows.size()) <= count) return rows;
    std::vector<std::int64_t> out;
    out.reserve(static_cast<size_t>(count));
    for (const std::int64_t at : rng.choice_without_replacement(
             static_cast<std::int64_t>(rows.size()), count)) {
        out.push_back(rows[static_cast<size_t>(at)]);
    }
    std::sort(out.begin(), out.end());
    return out;
}

// Python's a // b for whole numbers: toward minus infinity.
std::int64_t floor_half(std::int64_t a) {
    return a >= 0 ? a / 2 : -((-a + 1) / 2);
}

// int(math.floor(value)), with Python's refusals.
std::int64_t floor_whole(double value) {
    if (std::isnan(value)) {
        throw std::invalid_argument("cannot convert float NaN to integer");
    }
    if (std::isinf(value)) {
        throw std::overflow_error("cannot convert float infinity to integer");
    }
    return static_cast<std::int64_t>(std::floor(value));
}

}  // namespace

Json Chosen::counts() const {
    Json out = Json::object();
    for (size_t s = 0; s < ts::kSplitNames.size(); ++s) {
        std::int64_t labels = 0;
        std::int64_t negatives = 0;
        for (size_t i = 0; i < split.size(); ++i) {
            if (split[i] != static_cast<std::int64_t>(s)) continue;
            labels += y[i] > 0 ? 1 : 0;
            negatives += y[i] == 0 ? 1 : 0;
        }
        Json entry = Json::object();
        entry["labels"] = labels;
        entry["hard_negatives"] = negatives;
        out[ts::kSplitNames[s]] = std::move(entry);
    }
    return out;
}

std::vector<std::string> taught_in(const ts::Table& table, const Settings& settings,
                                   const std::vector<std::string>& order) {
    std::map<std::string, std::int64_t> counts;
    for (size_t r = 0; r < table.size(); ++r) {
        if (table.removed[r] || table.kinds[r] != ts::kLabel) continue;
        ++counts[table.classes.at(table.labels[r])];
    }
    std::vector<std::string> names;
    const std::set<std::string> ordered(order.begin(), order.end());
    for (const std::string& name : order) {
        if (counts.count(name) > 0) names.push_back(name);
    }
    for (const auto& [name, count] : counts) {
        if (ordered.count(name) == 0) names.push_back(name);
    }
    std::vector<std::string> out;
    for (const std::string& name : names) {
        if (counts.at(name) < kMinLabels) continue;
        if (std::find(settings.left_out.begin(), settings.left_out.end(), name) !=
            settings.left_out.end()) {
            continue;
        }
        out.push_back(name);
    }
    return out;
}

Chosen choose_rows(const ts::Table& table, const std::vector<std::string>& classes,
                   double ratio, NumpyGenerator& rng) {
    // {name: i + 1}: a name given twice is its later place.
    std::map<std::string, std::int64_t> index;
    for (size_t i = 0; i < classes.size(); ++i) {
        index[classes[i]] = static_cast<std::int64_t>(i) + 1;
    }
    const size_t n = table.size();
    std::vector<std::int64_t> labels;
    for (size_t r = 0; r < n; ++r) {
        if (table.removed[r] || table.kinds[r] != ts::kLabel) continue;
        if (index.count(table.classes.at(table.labels[r])) > 0) {
            labels.push_back(static_cast<std::int64_t>(r));
        }
    }
    std::vector<std::int64_t> rows, ys, splits;
    for (std::int64_t s = 0; s < 3; ++s) {
        std::vector<std::int64_t> mine;
        for (const std::int64_t r : labels) {
            if (table.split[static_cast<size_t>(r)] == s) mine.push_back(r);
        }
        for (const std::int64_t r : mine) {
            rows.push_back(r);
            ys.push_back(index.at(table.classes.at(table.labels[static_cast<size_t>(r)])));
        }
        const std::int64_t cap =
            floor_whole(ratio * static_cast<double>(mine.size()));
        std::vector<std::int64_t> ignored, mistakes, background;
        for (size_t r = 0; r < n; ++r) {
            if (table.removed[r] || table.split[r] != s) continue;
            const auto row = static_cast<std::int64_t>(r);
            switch (table.kinds[r]) {
                case ts::kIgnored: ignored.push_back(row); break;
                case ts::kMistake: mistakes.push_back(row); break;
                case ts::kBackground: background.push_back(row); break;
                default: break;
            }
        }
        std::vector<std::int64_t> take = some(ignored, cap, rng);
        const std::int64_t left = cap - static_cast<std::int64_t>(take.size());
        const std::int64_t wanted = std::min<std::int64_t>(
            static_cast<std::int64_t>(mistakes.size()),
            std::max<std::int64_t>(floor_half(left),
                                   left - static_cast<std::int64_t>(background.size())));
        for (const std::int64_t r : some(mistakes, wanted, rng)) take.push_back(r);
        const std::vector<std::int64_t> ground =
            some(background, cap - static_cast<std::int64_t>(take.size()), rng);
        take.insert(take.end(), ground.begin(), ground.end());
        rows.insert(rows.end(), take.begin(), take.end());
        ys.insert(ys.end(), take.size(), 0);
        splits.insert(splits.end(), mine.size() + take.size(), s);
    }
    // np.argsort(rows, kind="stable")
    std::vector<size_t> order(rows.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](size_t a, size_t b) { return rows[a] < rows[b]; });
    Chosen out;
    out.classes = classes;
    for (const size_t i : order) {
        out.rows.push_back(rows[i]);
        out.y.push_back(ys[i]);
        out.split.push_back(splits[i]);
    }
    return out;
}

}  // namespace geolabeller::detection
