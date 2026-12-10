#include "view/detection_session.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <stdexcept>

#include "core/detection_scores.h"
#include "core/display_settings.h"
#include "core/identity.h"
#include "core/numbers.h"
#include "core/project.h"
#include "core/snippet_spec.h"
#include "learn/detector_weights.h"
#include "learn/namer.h"
#include "learn/scan.h"

namespace geolabeller::detection {

namespace ts = raster::trainingset;
namespace upd = view::detection;

namespace {

void say(const LearnProgress& progress, const std::string& text,
         std::int64_t done, std::int64_t total) {
    if (progress) progress(text, done, total);
}

double seconds_since(std::chrono::steady_clock::time_point began) {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                         began)
        .count();
}

// A head as the scan and the second look ask it: its probabilities of rows
// of descriptions, normalised by its own mean and spread (Detector.
// probabilities). The head is made once, not at each ask.
learn::HeadProbabilities head_function(const HeadWeights& weights) {
    auto head = std::make_shared<const learn::DetectorHead>(learn::head_of(weights));
    auto mean = std::make_shared<const std::vector<float>>(weights.mean);
    auto spread = std::make_shared<const std::vector<float>>(weights.std);
    const auto inputs = static_cast<size_t>(std::max(weights.inputs, 0));
    return [head, mean, spread, inputs](const std::vector<float>& rows, size_t n) {
        // Rows of another width would be read past their end.
        if (rows.size() != n * inputs) {
            throw std::invalid_argument("the detector takes " + std::to_string(inputs) +
                                        " numbers a place, and was given " +
                                        std::to_string(n ? rows.size() / n : rows.size()));
        }
        return learn::head_probabilities(*head, *mean, *spread, rows.data(), n);
    };
}

// np.argmax of one row: the first of the largest, the first NaN when
// there is one.
size_t argmax(const float* row, size_t n) {
    size_t best = 0;
    for (size_t k = 0; k < n; ++k) {
        if (std::isnan(row[k])) return k;
        if (row[k] > row[best]) best = k;
    }
    return best;
}

// The rows of X (``columns`` a row) at ``rows``, one after another.
std::vector<float> gather(const std::vector<float>& X, size_t columns,
                          const std::vector<size_t>& rows) {
    std::vector<float> out;
    out.reserve(rows.size() * columns);
    for (const size_t r : rows) {
        const auto first = X.begin() + static_cast<std::ptrdiff_t>(r * columns);
        out.insert(out.end(), first, first + static_cast<std::ptrdiff_t>(columns));
    }
    return out;
}

// np.random.default_rng(): seeded from the system's entropy.
NumpyGenerator unseeded() {
    std::random_device device;
    const std::uint64_t high = device();
    const std::uint64_t low = device();
    return NumpyGenerator((high << 32) ^ low);
}

// _update: plan_update with an unseeded generator, then apply_update.
upd::Applied update_set(const learn::Trunk& trunk, ts::TrainingSet& training_set,
                        const upd::Facts& facts, const Settings& settings,
                        const LearnProgress& progress, const LearnStop& stop) {
    NumpyGenerator rng = unseeded();
    say(progress, "Comparing the training set with the labels", 0, 1);
    const upd::Plan plan =
        upd::plan_update(training_set.table(), facts, settings.pixels,
                         settings.ratio, settings.shares(), rng);
    return upd::apply_update(trunk, training_set, plan, facts, progress, stop);
}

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

std::string training_signature(const upd::Facts& facts, const Settings& settings,
                               const std::vector<std::string>& classes) {
    Json split = Json::array();
    for (const std::int64_t share : settings.split) split.push_back(share);
    Json names = Json::array();
    for (const std::string& name : classes) names.push_back(name);
    Json extra = Json::array();
    extra.push_back(settings.metres);
    extra.push_back(settings.pixels);
    extra.push_back(split);
    extra.push_back(settings.ratio);
    extra.push_back(settings.batch);
    extra.push_back(settings.epochs);
    extra.push_back(settings.mining);
    extra.push_back(settings.second_look);
    extra.push_back(settings.views);
    extra.push_back(names);
    return upd::signature(facts, extra);
}

// -- training ---------------------------------------------------------------------

UpdateResult update_job(const learn::Trunk& trunk, const upd::Facts& facts,
                        const Settings& settings, const std::string& set_path,
                        const LearnProgress& progress, const LearnStop& stop) {
    const auto began = std::chrono::steady_clock::now();
    UpdateResult out;
    {
        ts::TrainingSet training_set(set_path, settings.metres, settings.pixels);
        out.applied = update_set(trunk, training_set, facts, settings, progress, stop);
        training_set.close();
    }
    out.held = ts::describe_file(set_path);
    out.seconds = seconds_since(began);
    return out;
}

TrainResult train_job(const learn::Trunk& trunk, const upd::Facts& facts,
                      const std::vector<std::string>& order,
                      const Settings& settings, const std::string& set_path,
                      const std::string& signature,
                      const LearnProgress& progress, const LearnStop& stop) {
    const auto began = std::chrono::steady_clock::now();
    const SnippetSpec spec = settings.spec();
    if (settings.seed < 0) {
        // numpy's SeedSequence's words.
        throw LearnRefused("expected non-negative integer");
    }
    NumpyGenerator rng(static_cast<std::uint64_t>(settings.seed));
    TrainResult out;
    ts::TrainingSet training_set(set_path, settings.metres, settings.pixels);
    out.applied = update_set(trunk, training_set, facts, settings, progress, stop);
    ts::Table table = training_set.table();
    const std::vector<std::string> classes = taught_in(table, settings, order);
    if (classes.empty()) {
        throw LearnRefused("no class has " + std::to_string(kMinLabels) +
                           " labels in the training set to learn from");
    }
    FitDetector fit = fit_detector(training_set, table, classes, settings, rng,
                                   progress, stop);
    for (std::int64_t round = 0; round < settings.mining; ++round) {
        say(progress,
            "Looking for its mistakes (round " + std::to_string(round + 1) +
                " of " + std::to_string(settings.mining) + ")",
            0, 1);
        const std::int64_t added = mine(trunk, fit.weights, training_set, facts,
                                        settings, rng, progress, stop);
        out.mined.push_back(added);
        if (added == 0) break;
        table = training_set.table();
        fit = fit_detector(training_set, table, classes, settings, rng, progress,
                           stop);
    }
    const Chosen& chosen = fit.chosen;
    Json scores = Json::object();
    std::vector<size_t> test;
    std::vector<std::int64_t> test_y;
    for (size_t i = 0; i < chosen.split.size(); ++i) {
        if (chosen.split[i] != ts::kTest) continue;
        test.push_back(i);
        test_y.push_back(chosen.y[i]);
    }
    if (test.empty()) {
        scores["detector"] = nullptr;
    } else {
        const std::vector<float> X = gather(fit.X, ts::kFeatures, test);
        const std::vector<float> probs =
            learn::probabilities(fit.weights, X.data(), test.size());
        scores["detector"] = detector_scores(probs, classes.size() + 1, test_y,
                                             classes, settings.threshold);
    }
    std::optional<NamerWeights> namer;
    if (settings.second_look) {
        FitNamer looked = fit_namer(trunk, training_set, table, classes, settings,
                                    rng, progress, stop);
        namer = std::move(looked.namer);
        scores["namer"] = std::move(looked.scores);
    }
    training_set.close();
    out.held = ts::describe_file(set_path);

    Json mined = Json::array();
    for (const std::int64_t n : out.mined) mined.push_back(n);
    fit.report["mined"] = mined;
    fit.report["split"] = chosen.counts();
    std::int64_t labels = 0;
    std::set<std::int32_t> images;
    for (size_t i = 0; i < chosen.rows.size(); ++i) {
        if (chosen.y[i] > 0) ++labels;
        images.insert(table.sources.at(static_cast<size_t>(chosen.rows[i])));
    }
    Json counts = Json::object();
    counts["labels"] = labels;
    counts["hard_negatives"] = static_cast<std::int64_t>(chosen.rows.size()) - labels;
    counts["images"] = static_cast<std::int64_t>(images.size());
    counts["split"] = chosen.counts();

    DetectorModel& model = out.model;
    model.metres = spec.metres;
    model.pixels = spec.pixels;
    model.classes = classes;
    model.detector = std::move(fit.weights);
    model.report = std::move(fit.report);
    model.namer = std::move(namer);
    model.settings = settings.to_dict();
    model.signature = signature;
    model.check = nullptr;
    model.counts = std::move(counts);
    model.trained_at = utc_now();
    model.scores = std::move(scores);
    model.training_set = set_path;
    out.seconds = seconds_since(began);
    return out;
}

FitDetector fit_detector(const ts::TrainingSet& training_set, const ts::Table& table,
                         const std::vector<std::string>& classes,
                         const Settings& settings, NumpyGenerator& rng,
                         const LearnProgress& progress, const LearnStop& stop) {
    FitDetector out;
    out.chosen = choose_rows(table, classes, settings.ratio, rng);
    const Chosen& chosen = out.chosen;
    if (std::find(chosen.split.begin(), chosen.split.end(), ts::kTrain) ==
        chosen.split.end()) {
        throw LearnRefused(std::string(learn::kNothingToLearn));
    }
    // A head that never sees ground with nothing on it calls everything an
    // object, and its test-split scores look perfect: refused instead.
    bool ground = false;
    for (size_t i = 0; i < chosen.split.size() && !ground; ++i) {
        ground = chosen.split[i] == ts::kTrain && chosen.y[i] == 0;
    }
    if (!ground) throw LearnRefused(std::string(kNoGroundToLearn));
    say(progress, "Reading the training set", 0, 1);
    out.X = training_set.features(chosen.rows);
    std::vector<int> y, split;
    for (const std::int64_t k : chosen.y) y.push_back(static_cast<int>(k));
    for (const std::int64_t s : chosen.split) split.push_back(static_cast<int>(s));
    learn::FocalFitOptions options;
    options.batch = static_cast<int>(settings.batch);
    options.max_epochs = static_cast<int>(settings.epochs);
    options.seed = static_cast<std::uint64_t>(settings.seed);
    const learn::Fitted fitted =
        learn::fit_focal(out.X, ts::kFeatures, y, split,
                         static_cast<int>(classes.size()) + 1, options, progress, stop);
    out.weights = learn::weights_of(fitted);
    std::int64_t labels = 0;
    for (const std::int64_t k : chosen.y) labels += k > 0 ? 1 : 0;
    out.report["epochs"] = fitted.epochs;
    out.report["best_epoch"] = fitted.best_epoch;
    out.report["validation_loss"] = round_decimal(fitted.loss, 5);
    out.report["labels"] = labels;
    out.report["hard_negatives"] = static_cast<std::int64_t>(chosen.y.size()) - labels;
    return out;
}

std::vector<MiningTile> mining_tiles(const std::vector<const upd::ImageFacts*>& images,
                                     NumpyGenerator& rng, double area) {
    std::vector<MiningTile> every;
    for (const upd::ImageFacts* f : images) {
        const ResampledSize size = resampled_size(f->width, f->height, f->scale);
        for (const std::array<int, 4>& rect : learn::tile_rects(size.width, size.height)) {
            every.push_back({f, rect});
        }
    }
    // rng.permutation(len(every)): arange, then shuffled.
    std::vector<std::int64_t> order(every.size());
    std::iota(order.begin(), order.end(), std::int64_t{0});
    rng.shuffle(order);
    std::vector<std::int64_t> taken;
    double total = 0.0;
    for (const std::int64_t k : order) {
        if (total >= area) break;
        const std::array<int, 4>& rect = every[static_cast<size_t>(k)].rect;
        taken.push_back(k);
        total += static_cast<double>(rect[2] - rect[0]) *
                 static_cast<double>(rect[3] - rect[1]);
    }
    std::sort(taken.begin(), taken.end());
    std::vector<MiningTile> out;
    out.reserve(taken.size());
    for (const std::int64_t k : taken) out.push_back(every[static_cast<size_t>(k)]);
    return out;
}

std::vector<Mistake> surest_mistakes(std::vector<Mistake> pool, const PerAxis& reach,
                                     size_t most) {
    std::stable_sort(pool.begin(), pool.end(), [](const Mistake& a, const Mistake& b) {
        return a.score > b.score;
    });
    std::vector<Mistake> kept;
    kept.reserve(std::min(most, pool.size()));
    for (Mistake& m : pool) {
        if (kept.size() >= most) break;
        // Within the ellipse of a surer one kept (far_px's rule: far is
        // beyond it).
        const bool near = std::any_of(kept.begin(), kept.end(), [&](const Mistake& k) {
            const double dx = (m.x - k.x) / reach.x;
            const double dy = (m.y - k.y) / reach.y;
            return dx * dx + dy * dy <= 1.0;
        });
        if (!near) kept.push_back(std::move(m));
    }
    return kept;
}

std::int64_t mine(const learn::Trunk& trunk, const HeadWeights& detector,
                  ts::TrainingSet& training_set, const upd::Facts& facts,
                  const Settings& settings, NumpyGenerator& rng,
                  const LearnProgress& progress, const LearnStop& stop,
                  double area) {
    std::vector<const upd::ImageFacts*> complete;
    for (const upd::ImageFacts& f : facts.images) {
        if (f.complete) complete.push_back(&f);
    }
    const std::vector<MiningTile> tiles = mining_tiles(complete, rng, area);
    const auto total = static_cast<std::int64_t>(tiles.size());
    // The hard negatives already there that are not background: path ->
    // places.
    std::map<std::string, std::vector<std::pair<double, double>>> held;
    {
        const ts::Table table = training_set.table();
        for (size_t r = 0; r < table.size(); ++r) {
            if (table.removed[r]) continue;
            if (table.kinds[r] != ts::kMistake && table.kinds[r] != ts::kIgnored) continue;
            held[table.source_paths.at(static_cast<size_t>(table.sources[r]))]
                .emplace_back(table.xs[r], table.ys[r]);
        }
    }
    const int size = settings.pixels;
    const double spacing = settings.pixels / 2.0;
    const double step = learn::default_step(size);
    const learn::HeadProbabilities head = head_function(detector);
    // Each image's tiles together, the images in the order first met.
    std::vector<std::pair<const upd::ImageFacts*, std::vector<std::array<int, 4>>>> by_image;
    std::map<const upd::ImageFacts*, size_t> at;
    for (const MiningTile& tile : tiles) {
        const auto [it, fresh] = at.emplace(tile.image, by_image.size());
        if (fresh) by_image.push_back({tile.image, {}});
        by_image[it->second].second.push_back(tile.rect);
    }
    std::int64_t added = 0;
    std::int64_t done = 0;
    for (const auto& [f, rects] : by_image) {
        std::vector<Mistake> kept;
        try {
            raster::Resampled resampled(f->path, f->scale, f->display);
            raster::ResampledReader picture(resampled);
            const learn::GridAxes axes =
                learn::grid_axes(picture.out_width(), picture.out_height(), step);
            const PerAxis reach = upd::keep_away_px(*f, settings.pixels);
            std::vector<double> nx, ny;
            f->near(nx, ny);
            std::vector<double> tx, ty;     // there: the hard negatives held
            if (const auto it = held.find(f->path); it != held.end()) {
                for (const auto& [x, y] : it->second) {
                    tx.push_back(x);
                    ty.push_back(y);
                }
            }
            for (const std::array<int, 4>& rect : rects) {
                if (stop && stop()) throw LearnCancelled();
                ++done;
                say(progress,
                    "Looking for mistakes on " + f->name + " (square " +
                        std::to_string(done) + " of " + std::to_string(total) + ")",
                    done - 1, total);
                const std::optional<learn::TileGrid> grid =
                    learn::tile_grid(trunk, picture, head, detector.outputs, size,
                                     rect, axes, true);
                if (!grid) continue;
                const std::vector<double> gx(
                    axes.xs.begin() + static_cast<std::ptrdiff_t>(grid->c0),
                    axes.xs.begin() + static_cast<std::ptrdiff_t>(grid->c1));
                const std::vector<double> gy(
                    axes.ys.begin() + static_cast<std::ptrdiff_t>(grid->r0),
                    axes.ys.begin() + static_cast<std::ptrdiff_t>(grid->r1));
                const std::vector<learn::Peak> found =
                    learn::peaks(gx, gy, grid->probs, kMinedFloor, spacing);
                if (found.empty()) continue;
                std::vector<double> rx, ry, px, py;
                for (const learn::Peak& q : found) {
                    rx.push_back(q.x);
                    ry.push_back(q.y);
                    px.push_back(q.x / resampled.fx());
                    py.push_back(q.y / resampled.fy());
                }
                std::vector<bool> far = upd::far_px(px, py, nx, ny, reach);
                if (!tx.empty()) {
                    const std::vector<bool> also = upd::far_px(px, py, tx, ty, reach);
                    for (size_t i = 0; i < far.size(); ++i) far[i] = far[i] && also[i];
                }
                std::vector<Mistake> pool = std::move(kept);
                const size_t before = pool.size();
                for (size_t i = 0; i < far.size(); ++i) {
                    if (!far[i]) continue;
                    Mistake m;
                    m.score = found[i].score;
                    m.rx = rx[i];
                    m.ry = ry[i];
                    m.x = px[i];
                    m.y = py[i];
                    pool.push_back(std::move(m));
                }
                if (pool.size() == before) {
                    kept = std::move(pool);
                    continue;
                }
                kept = surest_mistakes(std::move(pool), reach,
                                       static_cast<size_t>(kMinedPerImage));
                std::vector<double> kx, ky;
                for (const Mistake& m : kept) {
                    if (m.cut) continue;
                    kx.push_back(m.rx);
                    ky.push_back(m.ry);
                }
                if (kx.empty()) continue;
                const std::vector<std::uint8_t> cut = grid->tile.chips(size, kx, ky);
                const std::vector<float> pooled = grid->tile.pooled(size, kx, ky);
                const size_t chip = cut.size() / kx.size();
                const size_t width = pooled.size() / kx.size();
                size_t k = 0;
                for (Mistake& m : kept) {
                    if (m.cut) continue;
                    m.chip.assign(cut.begin() + static_cast<std::ptrdiff_t>(k * chip),
                                  cut.begin() + static_cast<std::ptrdiff_t>((k + 1) * chip));
                    m.described.assign(
                        pooled.begin() + static_cast<std::ptrdiff_t>(k * width),
                        pooled.begin() + static_cast<std::ptrdiff_t>((k + 1) * width));
                    m.cut = true;
                    ++k;
                }
            }
        } catch (const LearnCancelled&) {
            throw;
        } catch (const std::exception&) {
            continue;   // an unreadable image is passed by
        }
        if (kept.empty()) continue;
        // Top to bottom: an order two near-equal scores cannot swap.
        std::sort(kept.begin(), kept.end(), [](const Mistake& a, const Mistake& b) {
            return a.y != b.y ? a.y < b.y : a.x < b.x;
        });
        std::vector<ts::NewRow> rows;
        std::vector<std::uint8_t> chips;
        std::vector<float> described;
        for (const Mistake& m : kept) {
            ts::NewRow row;
            row.path = f->path;
            row.x = m.x;
            row.y = m.y;
            row.class_name = ts::kHardNegative;
            row.kind = ts::kMistake;
            rows.push_back(std::move(row));
            chips.insert(chips.end(), m.chip.begin(), m.chip.end());
            described.insert(described.end(), m.described.begin(), m.described.end());
        }
        std::vector<std::string> names;
        for (const ts::NewRow& row : rows) names.push_back(row.class_name);
        const std::vector<int> splits = ts::assign_splits(
            names, std::vector<std::string>(rows.size()),
            ts::split_counts(training_set.table()), {}, settings.shares(), rng);
        for (size_t i = 0; i < rows.size(); ++i) rows[i].split = splits[i];
        training_set.append(rows, chips, described, {{f->path, f->mark}});
        added += static_cast<std::int64_t>(rows.size());
    }
    say(progress, "Looking for mistakes", total, total);
    return added;
}

NamerInputs namer_inputs(const learn::Trunk& trunk, ts::TrainingSet& training_set,
                         const ts::Table& table, const std::vector<std::string>& classes,
                         const Settings& settings, NumpyGenerator& rng,
                         const LearnProgress& progress, const LearnStop& stop) {
    // {name: i}: a name given twice is its later place.
    std::map<std::string, std::int64_t> index;
    for (size_t i = 0; i < classes.size(); ++i) {
        index[classes[i]] = static_cast<std::int64_t>(i);
    }
    const std::set<std::int64_t> looked(table.looked.begin(), table.looked.end());
    std::vector<std::int64_t> chosen;
    for (const std::string& name : classes) {
        std::vector<std::int64_t> seen, fresh;
        for (size_t r = 0; r < table.size(); ++r) {
            if (table.removed[r] || table.kinds[r] != ts::kLabel) continue;
            if (table.classes.at(table.labels[r]) != name) continue;
            const auto row = static_cast<std::int64_t>(r);
            (looked.count(row) > 0 ? seen : fresh).push_back(row);
        }
        rng.shuffle(seen);
        rng.shuffle(fresh);
        seen.insert(seen.end(), fresh.begin(), fresh.end());
        if (seen.size() > static_cast<size_t>(kNamerPerClass)) {
            seen.resize(static_cast<size_t>(kNamerPerClass));
        }
        chosen.insert(chosen.end(), seen.begin(), seen.end());
    }
    std::sort(chosen.begin(), chosen.end());
    std::vector<std::int64_t> todo;
    for (const std::int64_t r : chosen) {
        if (looked.count(r) == 0) todo.push_back(r);
    }
    const int px = training_set.pixels();
    constexpr size_t kAll = static_cast<size_t>(ts::kViews);
    constexpr size_t kWide = static_cast<size_t>(ts::kFeatures);
    for (size_t start = 0; start < todo.size(); start += kLookBatch) {
        if (stop && stop()) throw LearnCancelled();
        say(progress, "Describing the labels' snippets for the second look",
            static_cast<std::int64_t>(start), static_cast<std::int64_t>(todo.size()));
        const std::vector<std::int64_t> part(
            todo.begin() + static_cast<std::ptrdiff_t>(start),
            todo.begin() + static_cast<std::ptrdiff_t>(
                               std::min(todo.size(), start + kLookBatch)));
        // Not ``stop``: the Python app describes a batch whole.
        const std::vector<std::vector<float>> views = learn::describe_views(
            trunk, training_set.images(part), part.size(), px, ts::kViews);
        std::vector<float> looks(part.size() * kAll * kWide);
        for (size_t i = 0; i < part.size(); ++i) {
            for (size_t v = 0; v < kAll; ++v) {
                std::copy_n(views[v].begin() + static_cast<std::ptrdiff_t>(i * kWide),
                            kWide,
                            looks.begin() + static_cast<std::ptrdiff_t>((i * kAll + v) * kWide));
            }
        }
        training_set.add_looks(part, looks);
    }
    const std::map<std::int64_t, std::vector<float>> looks = training_set.looks(chosen);
    NamerInputs out;
    for (const std::int64_t r : chosen) {
        if (looks.count(r) > 0) out.rows.push_back(r);
    }
    if (out.rows.empty()) return out;
    const auto v = static_cast<size_t>(settings.views);
    for (const std::int64_t r : out.rows) {
        out.y.push_back(index.at(table.classes.at(table.labels[static_cast<size_t>(r)])));
        out.split.push_back(table.split[static_cast<size_t>(r)]);
    }
    std::vector<std::int64_t> train_counts(classes.size(), 0);
    out.test_views.resize(v);
    for (size_t i = 0; i < out.rows.size(); ++i) {
        const std::vector<float>& all = looks.at(out.rows[i]);
        if (out.split[i] == ts::kTrain) ++train_counts.at(static_cast<size_t>(out.y[i]));
        if (out.split[i] == ts::kTest) {
            out.test_y.push_back(out.y[i]);
            for (size_t k = 0; k < v; ++k) {
                const auto first = all.begin() + static_cast<std::ptrdiff_t>(k * kWide);
                out.test_views[k].insert(out.test_views[k].end(), first,
                                         first + static_cast<std::ptrdiff_t>(kWide));
            }
            continue;
        }
        out.X.insert(out.X.end(), all.begin(),
                     all.begin() + static_cast<std::ptrdiff_t>(v * kWide));
        out.fit_y.insert(out.fit_y.end(), v, static_cast<int>(out.y[i]));
        out.fit_split.insert(out.fit_split.end(), v, static_cast<int>(out.split[i]));
    }
    out.alpha = learn::class_alphas(train_counts, learn::kBackgroundAlpha,
                                    learn::kClassBeta, false);
    return out;
}

FitNamer fit_namer(const learn::Trunk& trunk, ts::TrainingSet& training_set,
                   const ts::Table& table, const std::vector<std::string>& classes,
                   const Settings& settings, NumpyGenerator& rng,
                   const LearnProgress& progress, const LearnStop& stop) {
    const NamerInputs in = namer_inputs(trunk, training_set, table, classes, settings,
                                        rng, progress, stop);
    FitNamer out;
    if (in.rows.empty()) return out;
    learn::FocalFitOptions options;
    options.batch = static_cast<int>(settings.batch);
    options.max_epochs = static_cast<int>(settings.epochs);
    options.seed = static_cast<std::uint64_t>(settings.seed);
    options.alpha = in.alpha;
    const learn::Fitted fitted =
        learn::fit_focal(in.X, ts::kFeatures, in.fit_y, in.fit_split,
                         static_cast<int>(classes.size()), options, {}, stop);
    NamerWeights namer;
    namer.classes = classes;
    namer.head = learn::weights_of(fitted);
    namer.views = settings.views;
    namer.net_px = learn::kNetPx;
    if (!in.test_y.empty()) {
        const std::vector<float> probs = learn::averaged_probabilities(
            head_function(namer.head), in.test_views, in.test_y.size());
        out.scores = namer_scores(probs, classes.size(), in.test_y, classes);
    }
    out.namer = std::move(namer);
    return out;
}

// -- scanning ---------------------------------------------------------------------

void check_runnable(const DetectorModel& model) {
    const auto takes = [](const HeadWeights& head, const char* name) {
        if (head.inputs != learn::kTrunkFeatures) {
            throw std::invalid_argument(
                std::string("this detector's ") + name + " takes " +
                std::to_string(head.inputs) + " numbers a place, where the network describes "
                "one in " + std::to_string(learn::kTrunkFeatures) +
                ": it was made for another network");
        }
    };
    takes(model.detector, "head");
    if (model.namer) takes(model.namer->head, "second look");
}

ScanSources scan_sources(const Project& project,
                         const std::vector<const ImageEntry*>& images,
                         const SnippetSpec& spec, const Notes& notes) {
    ScanSources out;
    for (const ImageEntry* image : images) {
        if (!needs_scan(*image, notes)) continue;
        const std::optional<PerAxis> scale = scale_of(*image, spec);
        if (!scale) {
            ++out.no_ground;
            continue;
        }
        upd::Source source;
        source.path = image->path;
        source.name = image->name;
        source.group = image->group;
        source.width = image->original_width;
        source.height = image->original_height;
        source.scale = *scale;
        source.display = resolve(project.display_settings, image->group);
        out.sources.push_back(std::move(source));
    }
    return out;
}

void name_proposals(const learn::Trunk& trunk, const NamerWeights& namer,
                    raster::Resampled& resampled, std::vector<Proposal>& proposals,
                    int size) {
    if (proposals.empty()) return;
    std::vector<double> xs, ys;
    for (const Proposal& q : proposals) {
        xs.push_back(q.x);
        ys.push_back(q.y);
    }
    std::vector<std::uint8_t> chips;
    for (const raster::RgbImage& chip : resampled.chips(xs, ys, size)) {
        chips.insert(chips.end(), chip.rgb.begin(), chip.rgb.end());
    }
    const size_t n = proposals.size();
    const std::vector<std::vector<float>> described = learn::describe_views(
        trunk, chips, n, size, static_cast<int>(namer.views),
        static_cast<int>(namer.net_px));
    const std::vector<float> probs =
        learn::averaged_probabilities(head_function(namer.head), described, n);
    const auto outputs = static_cast<size_t>(namer.head.outputs);
    for (size_t i = 0; i < n; ++i) {
        const float* row = probs.data() + i * outputs;
        const size_t best = argmax(row, outputs);
        proposals[i].class_name = namer.classes.at(best);
        proposals[i].class_score = row[best];
    }
}

std::vector<Proposal> scan_one(const learn::Trunk& trunk, const DetectorModel& model,
                               const upd::Source& source, double threshold,
                               const LearnStop& stop,
                               const std::function<void(size_t, size_t)>& progress) {
    const SnippetSpec spec = model.spec();
    raster::Resampled resampled(source.path, source.scale, source.display);
    raster::ResampledReader picture(resampled);
    const std::vector<learn::Peak> peaks = learn::find_objects(
        trunk, picture, head_function(model.detector), model.detector.outputs,
        spec.pixels, threshold, 0.0, 0.0, stop, progress);
    std::vector<Proposal> found;
    found.reserve(peaks.size());
    for (const learn::Peak& peak : peaks) {
        found.push_back({peak.x, peak.y,
                         model.classes.at(static_cast<size_t>(peak.best)), peak.score,
                         peak.class_score});
    }
    if (model.namer && !found.empty()) {
        name_proposals(trunk, *model.namer, resampled, found, spec.pixels);
    }
    return found;
}

std::string ScanResult::summary() const {
    const size_t images = covered.size();
    std::string text = std::to_string(records.size()) + " proposal" +
                       (records.size() == 1 ? "" : "s") + " on " +
                       std::to_string(images) + " image" + (images == 1 ? "" : "s");
    if (!unreadable.empty()) {
        text += "; " + std::to_string(unreadable.size()) + " could not be read";
    }
    if (stopped) text += "; stopped early";
    return text;
}

ScanResult scan_job(const learn::Trunk& trunk, const std::vector<upd::Source>& sources,
                    const DetectorModel& model, double threshold,
                    const LearnProgress& progress, const LearnStop& stop) {
    const auto began = std::chrono::steady_clock::now();
    const SnippetSpec spec = model.spec();
    const auto all = static_cast<std::int64_t>(sources.size()) * 100;
    ScanResult result;
    for (size_t i = 0; i < sources.size(); ++i) {
        if (stop && stop()) {
            result.stopped = true;
            break;
        }
        const upd::Source& source = sources[i];
        const auto base = static_cast<std::int64_t>(i) * 100;
        const auto tiles = [&](size_t done, size_t total) {
            // int(100 * done / max(total, 1))
            const double part = static_cast<double>(100 * done) /
                                static_cast<double>(std::max<size_t>(total, 1));
            say(progress, "Looking at " + source.name,
                base + static_cast<std::int64_t>(part), all);
        };
        std::vector<Proposal> found;
        try {
            found = scan_one(trunk, model, source, threshold, stop, tiles);
        } catch (const LearnCancelled&) {
            result.stopped = true;
            break;
        } catch (const std::exception& error) {
            result.unreadable.emplace_back(source.name, error.what());
            continue;
        }
        const ProposalImage image{source.path, source.width, source.height};
        const double square = square_px(source.scale, spec);
        std::vector<Json> records;
        records.reserve(found.size());
        for (const Proposal& proposal : found) {
            records.push_back(record_of(proposal, image, square));
        }
        result.records.insert(result.records.end(), records.begin(), records.end());
        result.by_image[source.path] = std::move(records);
        result.covered.push_back(source.path);
    }
    say(progress, "Done", all, all);
    result.seconds = seconds_since(began);
    return result;
}

}  // namespace geolabeller::detection
