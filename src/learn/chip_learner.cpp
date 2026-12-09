#include "learn/chip_learner.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>

#include "core/python_text.h"

namespace geolabeller::learn {

void chip_view(const std::uint8_t* chip, int view, std::uint8_t* out) {
    constexpr int n = kChipPx;
    const int turn = (view / 2) % 4;
    const bool mirror = (view % 2) != 0;
    for (int i = 0; i < n; ++i) {
        for (int j0 = 0; j0 < n; ++j0) {
            const int j = mirror ? n - 1 - j0 : j0;
            int row = i;
            int col = j;
            switch (turn) {
                case 1: row = j; col = n - 1 - i; break;
                case 2: row = n - 1 - i; col = n - 1 - j; break;
                case 3: row = n - 1 - j; col = i; break;
                default: break;
            }
            const std::uint8_t* from = chip + (static_cast<size_t>(row) * n + col) * 3;
            std::uint8_t* to = out + (static_cast<size_t>(i) * n + j0) * 3;
            to[0] = from[0];
            to[1] = from[1];
            to[2] = from[2];
        }
    }
}

TrainingChoice choose_classes(const std::vector<LearnExample>& examples) {
    TrainingChoice choice;
    choice.counts = count_learn_classes(examples);
    for (const auto& [name, n] : choice.counts) {
        if (n >= kLearnMinPerClass) {
            choice.classes.push_back(name);
        } else {
            choice.left_out.emplace_back(name, n);
        }
    }
    std::sort(choice.classes.begin(), choice.classes.end());
    if (static_cast<int>(choice.classes.size()) < kLearnMinClasses) {
        throw LearnRefused(learn_readiness(examples));
    }
    const std::set<std::string> learned(choice.classes.begin(),
                                        choice.classes.end());
    for (size_t i = 0; i < examples.size(); ++i) {
        if (learned.contains(examples[i].class_name)) choice.used.push_back(i);
    }
    return choice;
}

void choose_kept(TrainingChoice& choice,
                 const std::vector<LearnExample>& examples,
                 const std::vector<bool>& readable, std::uint64_t seed) {
    const auto count_of = [&](const std::string& name) {
        for (const auto& [c, n] : choice.counts) {
            if (c == name) return n;
        }
        return 0;
    };
    std::vector<size_t> kept;               // positions in used
    std::map<std::string, int> read_count;
    for (size_t k = 0; k < choice.used.size(); ++k) {
        if (k < readable.size() && readable[k]) {
            kept.push_back(k);
            ++read_count[examples[choice.used[k]].class_name];
        }
    }
    // A class whose chips could not be read - an image missing, or all
    // nodata - is left out, not learned around: trained on the rest,
    // every suggestion would be the rest.
    std::vector<std::string> unreadable;
    for (const std::string& c : choice.classes) {
        if (read_count[c] < kLearnMinPerClass) unreadable.push_back(c);
    }
    if (!unreadable.empty()) {
        for (const std::string& c : unreadable) {
            choice.left_out.emplace_back(c, count_of(c));
        }
        std::erase_if(choice.classes, [&](const std::string& c) {
            return std::find(unreadable.begin(), unreadable.end(), c) !=
                   unreadable.end();
        });
        if (static_cast<int>(choice.classes.size()) < kLearnMinClasses) {
            std::vector<std::string> names;
            for (const auto& [c, _n] : choice.counts) names.push_back(c);
            std::sort(names.begin(), names.end());
            std::string text =
                "Not enough chips could be read to learn from: ";
            for (size_t i = 0; i < names.size(); ++i) {
                if (i) text += ", ";
                text += std::to_string(read_count[names[i]]) + " of " +
                        std::to_string(count_of(names[i])) + " " +
                        learn_class_label(names[i]);
            }
            throw LearnRefused(text + ".");
        }
        std::erase_if(kept, [&](size_t k) {
            return std::find(choice.classes.begin(), choice.classes.end(),
                             examples[choice.used[k]].class_name) ==
                   choice.classes.end();
        });
    }
    choice.kept.clear();
    choice.labels.clear();
    for (const size_t k : kept) {
        const size_t example = choice.used[k];
        choice.kept.push_back(example);
        const auto at = std::find(choice.classes.begin(), choice.classes.end(),
                                  examples[example].class_name);
        choice.labels.push_back(
            static_cast<int>(at - choice.classes.begin()));
    }
    // A tiny set is trained on whole: two chips held out say nothing, and
    // cost a fifth of what there is to learn from.
    const bool hold_out =
        static_cast<int>(choice.kept.size()) >= kLearnHoldOutFrom;
    NumpyGenerator rng(seed);
    choice.train.clear();
    choice.held_out.clear();
    const int n_classes = static_cast<int>(choice.classes.size());
    for (int c = 0; c < n_classes; ++c) {
        std::vector<size_t> idx;
        for (size_t p = 0; p < choice.labels.size(); ++p) {
            if (choice.labels[p] == c) idx.push_back(p);
        }
        rng.shuffle(idx);
        const size_t n_val =
            hold_out && static_cast<int>(idx.size()) >= kLearnMinPerClass
                ? static_cast<size_t>(python_round_int(
                      kLearnHoldOut * static_cast<double>(idx.size())))
                : 0;
        choice.held_out.insert(choice.held_out.end(), idx.begin(),
                               idx.begin() + static_cast<std::ptrdiff_t>(n_val));
        choice.train.insert(choice.train.end(),
                            idx.begin() + static_cast<std::ptrdiff_t>(n_val),
                            idx.end());
    }
    std::vector<std::int64_t> shares(static_cast<size_t>(n_classes), 0);
    for (const size_t p : choice.train) ++shares[static_cast<size_t>(choice.labels[p])];
    choice.class_weights.clear();
    for (int c = 0; c < n_classes; ++c) {
        const double share = static_cast<double>(
            n_classes * std::max<std::int64_t>(shares[static_cast<size_t>(c)], 1));
        choice.class_weights.push_back(static_cast<float>(
            static_cast<double>(choice.train.size()) / share));
    }
}

TrainingReport report_from(const TrainingChoice& choice,
                           const std::vector<int>& predicted, int best_epoch,
                           std::int64_t steps, std::vector<PassRecord> history,
                           double seconds) {
    TrainingReport report;
    report.classes = choice.classes;
    // Counter(classes[c] for c in y[train_idx]): classes as they first
    // come in the order trained.
    for (const size_t p : choice.train) {
        const std::string& name =
            choice.classes[static_cast<size_t>(choice.labels[p])];
        const auto found = std::find_if(
            report.counts.begin(), report.counts.end(),
            [&](const auto& entry) { return entry.first == name; });
        if (found == report.counts.end()) {
            report.counts.emplace_back(name, 1);
        } else {
            ++found->second;
        }
    }
    report.left_out = choice.left_out;
    report.held_out = static_cast<int>(choice.held_out.size());
    report.per_class.assign(choice.classes.size(), {0, 0});
    int right = 0;
    for (size_t v = 0; v < choice.held_out.size() && v < predicted.size();
         ++v) {
        const int truth = choice.labels[choice.held_out[v]];
        const int guess = predicted[v];
        ++report.confusion[{choice.classes[static_cast<size_t>(truth)],
                            choice.classes[static_cast<size_t>(guess)]}];
        auto& entry = report.per_class[static_cast<size_t>(truth)];
        ++entry.second;
        if (truth == guess) {
            ++entry.first;
            ++right;
        }
    }
    report.accuracy = choice.held_out.empty()
                          ? std::numeric_limits<double>::quiet_NaN()
                          : static_cast<double>(right) /
                                static_cast<double>(choice.held_out.size());
    report.epochs = best_epoch;
    report.seconds = seconds;
    report.steps = steps;
    report.history = std::move(history);
    return report;
}

namespace {

HeldOutScore score_held_out(const LinearHead& head,
                            const HeadTrainingData& data) {
    const size_t n = data.held_out_labels.size();
    std::vector<float> logits(n * static_cast<size_t>(head.classes));
    head.logits(data.held_out.data(), n, logits.data());
    HeldOutScore score;
    score.loss = weighted_cross_entropy(logits.data(),
                                        data.held_out_labels.data(), n,
                                        head.classes, data.class_weights);
    int right = 0;
    for (size_t i = 0; i < n; ++i) {
        if (argmax_row(logits.data() + i * static_cast<size_t>(head.classes),
                       head.classes) == data.held_out_labels[i]) {
            ++right;
        }
    }
    // (argmax == y).float().mean(): in 32 bits.
    score.accuracy = n ? static_cast<double>(static_cast<float>(right) /
                                             static_cast<float>(n))
                       : 0.0;
    return score;
}

void check_stop(const LearnStop& stop) {
    if (stop && stop()) throw LearnCancelled();
}

}  // namespace

FitOutcome fit_head(LinearHead& head, const HeadTrainingData& data,
                    int epochs, NumpyGenerator& rng,
                    const LearnProgress& progress, const LearnStop& stop,
                    std::vector<PassRecord>& history,
                    const HeldOutScorer& scorer) {
    const size_t inputs = static_cast<size_t>(head.inputs);
    const size_t n_items = data.labels.size();
    const size_t n_val = data.held_out_labels.size();
    // By steps: a pass over forty chips is one step, and twelve of them
    // taught nothing (2026-10-13). Enough passes for kLearnMinSteps, then
    // patience in steps too.
    const std::int64_t per_pass = std::max<std::int64_t>(
        1, static_cast<std::int64_t>((n_items + kLearnBatch - 1) / kLearnBatch));
    const std::int64_t passes = std::max<std::int64_t>(
        {1, epochs, (kLearnMinSteps + per_pass - 1) / per_pass});
    const std::int64_t total_steps = passes * per_pass;
    // A small held-out slice reports but does not choose: picking the
    // pass with the best loss on two chips kept the untrained first pass
    // over three hundred steps of learning.
    const bool has_val = n_val > 0;
    const bool select = has_val && static_cast<int>(n_val) >= kLearnSelectFrom;
    double best_loss = std::numeric_limits<double>::infinity();
    std::optional<LinearHead> best_state;
    FitOutcome out;
    std::int64_t best_step = 0;
    Adam adam(head);
    std::vector<size_t> order(n_items);
    std::vector<float> batch;
    std::vector<int> batch_labels;
    std::vector<std::uint8_t> keep;
    // Kept with probability 1 - kHeadDropout.
    const auto keep_below = static_cast<std::uint32_t>(
        (1.0 - kHeadDropout) * 4294967296.0);
    for (std::int64_t epoch = 0; epoch < passes; ++epoch) {
        std::iota(order.begin(), order.end(), size_t{0});
        rng.shuffle(order);
        double total = 0.0;
        for (size_t start = 0; start < n_items; start += kLearnBatch) {
            // Heard between steps (the Python app hears it between passes).
            check_stop(stop);
            const size_t end = std::min(n_items, start + kLearnBatch);
            const size_t n = end - start;
            batch.resize(n * inputs);
            batch_labels.resize(n);
            for (size_t r = 0; r < n; ++r) {
                const size_t item = order[start + r];
                std::copy_n(data.items.data() + item * inputs, inputs,
                            batch.data() + r * inputs);
                batch_labels[r] = data.labels[item];
            }
            keep.resize(n * inputs);
            for (std::uint8_t& k : keep) k = rng.next_u32() < keep_below;
            const float loss =
                head_train_step(head, adam, batch.data(), batch_labels.data(),
                                n, data.class_weights, keep.data());
            total += static_cast<double>(loss) * static_cast<double>(n);
            ++out.steps;
        }
        out.ran = static_cast<int>(epoch + 1);
        const double train_loss =
            total / static_cast<double>(std::max<size_t>(1, n_items));
        PassRecord entry{out.ran, out.steps, train_loss, std::nullopt,
                         std::nullopt};
        const std::string said = "Training: pass " + std::to_string(out.ran) +
                                 " of " + std::to_string(passes) + ", loss " +
                                 python_fixed(train_loss, 3);
        if (has_val) {
            const HeldOutScore score =
                scorer ? scorer(head, out.ran) : score_held_out(head, data);
            entry.val_loss = score.loss;
            entry.val_acc = score.accuracy;
            if (progress) {
                progress(said + ", held-out accuracy " +
                             python_percent(score.accuracy, 0),
                         out.steps, total_steps);
            }
            if (!select) {
                out.best_epoch = out.ran;
            } else if (score.loss < best_loss - 1e-4) {
                best_loss = score.loss;
                out.best_epoch = out.ran;
                best_step = out.steps;
                best_state = head;
            } else if (out.steps >= kLearnMinSteps &&
                       out.steps - best_step >= kLearnPatienceSteps) {
                history.push_back(entry);
                break;
            }
        } else {
            if (progress) progress(said, out.steps, total_steps);
            out.best_epoch = out.ran;
        }
        history.push_back(entry);
    }
    if (select && best_state) head = *best_state;
    return out;
}

ChipLearner::ChipLearner(int chip_size, ChipSource& source,
                         const FeatureNet& net, std::uint64_t seed)
    : chip_size_(chip_size), source_(source), net_(net), seed_(seed) {}

void ChipLearner::set_head(LinearHead head, std::vector<std::string> classes) {
    head_ = std::move(head);
    classes_ = std::move(classes);
}

ChipLearner::Key ChipLearner::key_of(const ChipPlace& place) {
    return {place.image_path, python_round_int(place.pixel_x),
            python_round_int(place.pixel_y)};
}

std::vector<const ChipBytes*> ChipLearner::chips_for(
    const std::vector<ChipPlace>& places, const LearnProgress& progress,
    const LearnStop& stop) {
    std::vector<ChipPlace> wanted;
    for (const ChipPlace& place : places) {
        if (!pixels_.contains(key_of(place))) wanted.push_back(place);
    }
    if (!wanted.empty()) {
        auto fetched = source_.fetch(wanted, chip_size_, progress, stop);
        for (size_t i = 0; i < wanted.size() && i < fetched.size(); ++i) {
            // Unreadable now: tried again next time.
            if (fetched[i]) pixels_[key_of(wanted[i])] = std::move(*fetched[i]);
        }
    }
    std::vector<const ChipBytes*> out;
    out.reserve(places.size());
    for (const ChipPlace& place : places) {
        const auto found = pixels_.find(key_of(place));
        out.push_back(found == pixels_.end() ? nullptr : &found->second);
    }
    return out;
}

std::vector<std::optional<ChipBytes>> ChipLearner::read(
    const std::vector<ChipPlace>& places, const LearnProgress& progress,
    const LearnStop& stop) {
    std::vector<std::optional<ChipBytes>> out;
    for (const ChipBytes* chip : chips_for(places, progress, stop)) {
        if (chip == nullptr) {
            out.emplace_back();
        } else {
            out.emplace_back(*chip);
        }
    }
    return out;
}

void ChipLearner::forget(const std::vector<ChipPlace>& places) {
    for (const ChipPlace& place : places) pixels_.erase(key_of(place));
}

std::vector<float> ChipLearner::features(
    const std::vector<const ChipBytes*>& chips, int view,
    const LearnProgress& progress, const LearnStop& stop,
    const std::string& what) const {
    const size_t n = chips.size();
    std::vector<float> out;
    out.reserve(n * kFeatureCount);
    if (progress) progress(what, 0, static_cast<std::int64_t>(n));
    std::vector<std::uint8_t> batch;
    for (size_t start = 0; start < n; start += kFeatureBatch) {
        check_stop(stop);
        const size_t end = std::min(n, start + kFeatureBatch);
        batch.resize((end - start) * kChipBytes);
        for (size_t i = start; i < end; ++i) {
            std::uint8_t* to = batch.data() + (i - start) * kChipBytes;
            if (view == 0) {
                std::copy_n(chips[i]->data(), kChipBytes, to);
            } else {
                chip_view(chips[i]->data(), view, to);
            }
        }
        const auto got = net_.features(batch, stop);
        if (!got) throw LearnCancelled();
        out.insert(out.end(), got->begin(), got->end());
        if (progress) {
            progress(what, static_cast<std::int64_t>(end),
                     static_cast<std::int64_t>(n));
        }
    }
    return out;
}

TrainingReport ChipLearner::train(const std::vector<LearnExample>& examples,
                                  const LearnProgress& progress,
                                  const LearnStop& stop, int epochs) {
    const auto started = std::chrono::steady_clock::now();
    TrainingChoice choice = choose_classes(examples);
    std::vector<ChipPlace> places;
    places.reserve(choice.used.size());
    for (const size_t i : choice.used) {
        places.push_back({examples[i].image_path, examples[i].pixel_x,
                          examples[i].pixel_y});
    }
    const std::vector<const ChipBytes*> pixels =
        chips_for(places, progress, stop);
    std::vector<bool> readable(pixels.size());
    for (size_t k = 0; k < pixels.size(); ++k) readable[k] = pixels[k] != nullptr;
    choose_kept(choice, examples, readable, seed_);

    // The chips, by position in kept.
    std::vector<const ChipBytes*> kept_chips;
    {
        std::map<size_t, size_t> used_position;
        for (size_t k = 0; k < choice.used.size(); ++k) {
            used_position[choice.used[k]] = k;
        }
        for (const size_t example : choice.kept) {
            kept_chips.push_back(pixels[used_position.at(example)]);
        }
    }
    std::vector<const ChipBytes*> train_chips;
    for (const size_t p : choice.train) train_chips.push_back(kept_chips[p]);
    std::vector<const ChipBytes*> held_chips;
    for (const size_t p : choice.held_out) held_chips.push_back(kept_chips[p]);

    // Features once, of kLearnViews views of each training chip and the
    // plain view of each held-out one: the head trains on those.
    HeadTrainingData data;
    for (int v = 0; v < kLearnViews; ++v) {
        const auto made = features(train_chips, v, progress, stop,
                                   "Features, view " + std::to_string(v + 1) +
                                       " of " + std::to_string(kLearnViews));
        data.items.insert(data.items.end(), made.begin(), made.end());
        for (const size_t p : choice.train) data.labels.push_back(choice.labels[p]);
    }
    if (!held_chips.empty()) {
        data.held_out =
            features(held_chips, 0, progress, stop, "Features, held out");
        for (const size_t p : choice.held_out) {
            data.held_out_labels.push_back(choice.labels[p]);
        }
    }
    data.class_weights = choice.class_weights;

    NumpyGenerator rng(seed_);
    LinearHead head = LinearHead::initial(
        kFeatureCount, static_cast<int>(choice.classes.size()), rng);
    std::vector<PassRecord> history;
    const FitOutcome fit =
        fit_head(head, data, epochs, rng, progress, stop, history);

    std::vector<int> predicted;
    if (!held_chips.empty()) {
        const size_t n = data.held_out_labels.size();
        std::vector<float> logits(n * choice.classes.size());
        head.logits(data.held_out.data(), n, logits.data());
        for (size_t i = 0; i < n; ++i) {
            predicted.push_back(argmax_row(
                logits.data() + i * choice.classes.size(),
                static_cast<int>(choice.classes.size())));
        }
    }
    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - started)
                               .count();
    TrainingReport report = report_from(choice, predicted, fit.best_epoch,
                                        fit.steps, std::move(history), seconds);
    head_ = std::move(head);
    classes_ = choice.classes;
    report_ = report;
    return report;
}

std::vector<std::optional<ClassSuggestion>> ChipLearner::suggest(
    const std::vector<ChipPlace>& places, const LearnProgress& progress,
    const LearnStop& stop) {
    if (!head_) throw std::logic_error("Train first.");
    const std::vector<const ChipBytes*> pixels =
        chips_for(places, progress, stop);
    std::vector<std::optional<ClassSuggestion>> results(places.size());
    std::vector<size_t> kept;
    std::vector<const ChipBytes*> chips;
    for (size_t i = 0; i < pixels.size(); ++i) {
        if (pixels[i] != nullptr) {
            kept.push_back(i);
            chips.push_back(pixels[i]);
        }
    }
    if (kept.empty()) return results;
    const std::vector<float> made =
        features(chips, 0, progress, stop, "Suggesting");
    const size_t n_classes = classes_.size();
    std::vector<float> probabilities(kept.size() * n_classes);
    head_->logits(made.data(), kept.size(), probabilities.data());
    softmax_rows(probabilities.data(), kept.size(), static_cast<int>(n_classes));
    for (size_t row = 0; row < kept.size(); ++row) {
        const float* p = probabilities.data() + row * n_classes;
        const int best = argmax_row(p, static_cast<int>(n_classes));
        ClassSuggestion s;
        s.class_name = classes_[static_cast<size_t>(best)];
        s.confidence = p[best];
        for (size_t c = 0; c < n_classes; ++c) {
            s.probabilities.emplace_back(classes_[c], p[c]);
        }
        results[kept[row]] = std::move(s);
    }
    if (progress) {
        progress("Suggesting", static_cast<std::int64_t>(kept.size()),
                 static_cast<std::int64_t>(kept.size()));
    }
    // This call's chips, not a running total: Model Review's suggest-again
    // on another file reports that file alone. A caller that suggests in
    // batches totals them itself, as ConfidenceTrainer does.
    if (report_) report_->suggested = static_cast<std::int64_t>(kept.size());
    return results;
}

}  // namespace geolabeller::learn
