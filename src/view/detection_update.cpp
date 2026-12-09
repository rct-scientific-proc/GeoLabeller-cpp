#include "view/detection_update.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <tuple>

#include "core/numbers.h"
#include "core/python_text.h"
#include "core/sha256.h"
#include "raster/resampled.h"

namespace geolabeller::view::detection {

namespace ts = raster::trainingset;

namespace {

// ``value`` with every object's keys in sorted order, all the way down:
// json.dumps(sort_keys=True) writes them so. Keys are UTF-8, whose byte
// order is Python's order of code points.
Json sorted_keys(const Json& value) {
    if (value.is_object()) {
        std::vector<std::string> keys;
        for (auto it = value.begin(); it != value.end(); ++it) {
            keys.push_back(it.key());
        }
        std::sort(keys.begin(), keys.end());
        Json out = Json::object();
        for (const std::string& key : keys) out[key] = sorted_keys(value.at(key));
        return out;
    }
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) out.push_back(sorted_keys(item));
        return out;
    }
    return value;
}

// repr() of a value inside a tuple or a list: a text in quotes, anything
// else as str() spells it (which quotes the texts inside a list).
std::string repr_of(const Json& value) {
    return value.is_string() ? python_repr(value.get_ref<const std::string&>())
                             : python_str(value);
}

std::string repr_of(double value) { return python_float_repr(value); }

// Python's sum() of floats (3.12 on): Neumaier's compensated sum, the
// first item added to 0 as it is.
double python_float_sum(const std::vector<double>& items) {
    if (items.empty()) return 0.0;
    double total = 0.0 + items[0];
    double c = 0.0;
    for (size_t i = 1; i < items.size(); ++i) {
        const double x = items[i];
        const double t = total + x;
        if (std::abs(total) >= std::abs(x)) {
            c += (total - t) + x;
        } else {
            c += (x - t) + total;
        }
        total = t;
    }
    if (c != 0.0 && std::isfinite(c)) total += c;
    return total;
}

bool close_to(double ax, double ay, double bx, double by) {
    return std::abs(ax - bx) <= kSamePlacePx && std::abs(ay - by) <= kSamePlacePx;
}

}  // namespace

// -- the facts ---------------------------------------------------------------------

Source ImageFacts::source(const std::set<std::string>* taught) const {
    Source out;
    out.path = path;
    out.name = name;
    out.group = group;
    out.width = width;
    out.height = height;
    out.scale = scale;
    out.display = display;
    for (const FactLabel& label : labels) {
        if (taught == nullptr || taught->count(label.class_name) > 0) {
            out.objects.push_back({label.x, label.y, label.class_name});
        } else {
            out.others.push_back({label.x, label.y});
        }
    }
    out.others.insert(out.others.end(), others.begin(), others.end());
    out.ignored = ignored;
    out.complete = complete;
    return out;
}

PerAxis ImageFacts::factors() const {
    const ResampledSize size = resampled_size(width, height, scale);
    return {static_cast<double>(size.width) / width,
            static_cast<double>(size.height) / height};
}

double ImageFacts::area() const {
    const ResampledSize size = resampled_size(width, height, scale);
    return static_cast<double>(size.width) * static_cast<double>(size.height);
}

void ImageFacts::near(std::vector<double>& xs, std::vector<double>& ys) const {
    xs.clear();
    ys.clear();
    for (const FactLabel& label : labels) {
        xs.push_back(label.x);
        ys.push_back(label.y);
    }
    for (const Place& place : others) {
        xs.push_back(place.x);
        ys.push_back(place.y);
    }
}

std::string image_mark_text(const ImageEntry& image, const PerAxis& scale,
                            const DisplaySettings* display) {
    Json payload = Json::object();
    payload["network"] = kNetwork;
    payload["display"] = display != nullptr ? display->to_json() : Json(nullptr);
    payload["scale"] = Json::array({round_decimal(scale.x, 9),
                                    round_decimal(scale.y, 9)});
    payload["size"] = Json::array({image.original_width, image.original_height});
    return dump_python(sorted_keys(payload), std::nullopt, true);
}

std::string image_mark(const ImageEntry& image, const PerAxis& scale,
                       const DisplaySettings* display) {
    return sha256_hex(image_mark_text(image, scale, display)).substr(0, 20);
}

bool is_complete(const ImageEntry& image, const std::set<LabelId>& imported) {
    if (image.hard_negative_source) return true;
    return std::any_of(image.labels.begin(), image.labels.end(),
                       [&](const Label& label) {
                           return imported.count(label.id) == 0;
                       });
}

std::map<std::string, const ImageFacts*> Facts::by_path() const {
    std::map<std::string, const ImageFacts*> out;
    for (const ImageFacts& f : images) out[f.path] = &f;
    return out;
}

std::vector<std::pair<std::string, std::int64_t>> Facts::label_counts() const {
    std::vector<std::pair<std::string, std::int64_t>> out;
    for (const ImageFacts& f : images) {
        for (const FactLabel& label : f.labels) {
            auto found = std::find_if(out.begin(), out.end(), [&](const auto& entry) {
                return entry.first == label.class_name;
            });
            if (found == out.end()) {
                out.emplace_back(label.class_name, 1);
            } else {
                ++found->second;
            }
        }
    }
    return out;
}

Facts project_facts(const Project& project, const SnippetSpec& spec,
                    const geolabeller::detection::Notes& notes) {
    Facts out;
    for (const auto& entry : project.images()) {
        const ImageEntry& image = *entry;
        const auto ignored = notes.ignored.find(image.path);
        const bool has_ignored =
            ignored != notes.ignored.end() && !ignored->second.empty();
        if (image.labels.empty() && !image.hard_negative_source && !has_ignored) {
            continue;
        }
        const std::optional<PerAxis> scale = scale_of(image, spec);
        if (!scale) {
            ++out.no_ground;
            continue;
        }
        // The group's settings, as the Python app's display_settings.
        // for_image answers for a project image.
        const DisplaySettings& display =
            resolve(project.display_settings, image.group);
        ImageFacts facts;
        facts.path = image.path;
        facts.name = image.name;
        facts.group = image.group;
        facts.width = image.original_width;
        facts.height = image.original_height;
        facts.scale = *scale;
        facts.display = display;
        facts.mark = image_mark(image, *scale, &display);
        facts.complete = is_complete(image, notes.imported);
        if (has_ignored) {
            for (const auto& [x, y] : ignored->second) facts.ignored.push_back({x, y});
        }
        for (const Label& label : image.labels) {
            // A label of the class the H5 export reserves (which an import
            // can still bring) is kept away from but not learnt as a class:
            // in the file it would be a hard negative marked as a label.
            if (label.review == kReviewRejected || label.class_name.empty() ||
                label.class_name == ts::kHardNegative) {
                facts.others.push_back({label.pixel_x, label.pixel_y});
            } else {
                facts.labels.push_back({label.id, label.object_id, label.pixel_x,
                                        label.pixel_y, label.class_name});
            }
        }
        out.images.push_back(std::move(facts));
    }
    std::stable_sort(out.images.begin(), out.images.end(),
                     [](const ImageFacts& a, const ImageFacts& b) {
                         return a.path < b.path;
                     });
    return out;
}

std::string signature_text(const Facts& facts, const Json& extra) {
    if (!extra.is_array()) {
        throw std::invalid_argument("signature: extra must be a list");
    }
    // repr(tuple(extra)): "()", "(a,)", "(a, b)".
    std::string out = "(";
    for (size_t i = 0; i < extra.size(); ++i) {
        if (i > 0) out += ", ";
        out += repr_of(extra[i]);
    }
    if (extra.size() == 1) out += ",";
    out += ")";

    // Python's sorted() of tuples: element by element, the first that
    // differs deciding; equal ones keep their order.
    using Spot = std::tuple<double, double, std::string>;
    const auto spot_less = [](const Spot& a, const Spot& b) {
        if (std::get<0>(a) != std::get<0>(b)) return std::get<0>(a) < std::get<0>(b);
        if (std::get<1>(a) != std::get<1>(b)) return std::get<1>(a) < std::get<1>(b);
        return std::get<2>(a) < std::get<2>(b);
    };
    const auto places_repr = [&](const std::vector<Place>& places) {
        std::vector<Spot> spots;
        for (const Place& place : places) {
            spots.emplace_back(round_decimal(place.x, 1), round_decimal(place.y, 1),
                               std::string());
        }
        std::stable_sort(spots.begin(), spots.end(), spot_less);
        std::string text = "[";
        for (size_t i = 0; i < spots.size(); ++i) {
            if (i > 0) text += ", ";
            text += "(" + repr_of(std::get<0>(spots[i])) + ", " +
                    repr_of(std::get<1>(spots[i])) + ")";
        }
        return text + "]";
    };
    for (const ImageFacts& f : facts.images) {
        std::vector<Spot> labels;
        for (const FactLabel& label : f.labels) {
            labels.emplace_back(round_decimal(label.x, 1), round_decimal(label.y, 1),
                                label.class_name);
        }
        std::stable_sort(labels.begin(), labels.end(), spot_less);
        std::string text = "[";
        for (size_t i = 0; i < labels.size(); ++i) {
            if (i > 0) text += ", ";
            text += "(" + repr_of(std::get<0>(labels[i])) + ", " +
                    repr_of(std::get<1>(labels[i])) + ", " +
                    python_repr(std::get<2>(labels[i])) + ")";
        }
        text += "]";
        out += "(" + python_repr(f.path) + ", " + python_repr(f.mark) + ", " +
               (f.complete ? "True" : "False") + ", " + text + ", " +
               places_repr(f.others) + ", " + places_repr(f.ignored) + ")";
    }
    return out;
}

std::string signature(const Facts& facts, const Json& extra) {
    return sha256_hex(signature_text(facts, extra));
}

// -- the plan ---------------------------------------------------------------------

std::map<std::string, std::int64_t> Plan::counts() const {
    std::map<std::string, std::int64_t> out;
    out["remove"] = static_cast<std::int64_t>(remove.size());
    for (const int kind : {ts::kLabel, ts::kBackground, ts::kIgnored, ts::kMistake}) {
        out[ts::kind_name(kind)] = std::count_if(
            add.begin(), add.end(), [&](const ts::NewRow& row) { return row.kind == kind; });
    }
    return out;
}

std::vector<bool> far(const std::vector<double>& xs, const std::vector<double>& ys,
                      const std::vector<double>& near_x,
                      const std::vector<double>& near_y, double distance) {
    if (xs.size() != ys.size() || near_x.size() != near_y.size()) {
        throw std::invalid_argument("far: as many ys as xs");
    }
    std::vector<bool> out(xs.size(), true);
    if (near_x.empty() || xs.empty()) return out;
    const double limit = distance * distance;
    for (size_t i = 0; i < xs.size(); ++i) {
        // numpy's min over the near places: a NaN anywhere is the minimum.
        double nearest = std::numeric_limits<double>::infinity();
        for (size_t j = 0; j < near_x.size(); ++j) {
            const double dx = xs[i] - near_x[j];
            const double dy = ys[i] - near_y[j];
            const double d = dx * dx + dy * dy;
            if (std::isnan(d)) {
                nearest = d;
                break;
            }
            if (d < nearest) nearest = d;
        }
        out[i] = nearest > limit;
    }
    return out;
}

PerAxis keep_away_px(const ImageFacts& facts, int pixels) {
    const PerAxis f = facts.factors();
    return {kKeepAway * pixels / f.x, kKeepAway * pixels / f.y};
}

std::vector<bool> far_px(const std::vector<double>& xs, const std::vector<double>& ys,
                         const std::vector<double>& near_x,
                         const std::vector<double>& near_y, const PerAxis& reach) {
    const auto scaled = [](const std::vector<double>& values, double by) {
        std::vector<double> out(values.size());
        for (size_t i = 0; i < values.size(); ++i) out[i] = values[i] / by;
        return out;
    };
    return far(scaled(xs, reach.x), scaled(ys, reach.y), scaled(near_x, reach.x),
               scaled(near_y, reach.y), 1.0);
}

Plan plan_update(const ts::Table& table, const Facts& facts, int pixels, double ratio,
                 const std::array<double, 3>& shares, NumpyGenerator& rng) {
    const std::map<std::string, const ImageFacts*> by_path = facts.by_path();
    const size_t n = table.size();
    const std::vector<bool> active = table.active();
    std::vector<std::int64_t> remove;
    // Python zips the two lists: the shorter decides.
    std::vector<bool> source_ok;
    for (size_t s = 0;
         s < std::min(table.source_paths.size(), table.source_marks.size()); ++s) {
        const auto found = by_path.find(table.source_paths[s]);
        source_ok.push_back(found != by_path.end() &&
                            found->second->mark == table.source_marks[s]);
    }
    std::map<std::string, std::map<LabelId, const FactLabel*>> labels_of;
    for (const ImageFacts& f : facts.images) {
        auto& of = labels_of[f.path];
        of.clear();
        for (const FactLabel& label : f.labels) of[label.id] = &label;
    }
    std::set<std::pair<std::string, LabelId>> has_row;     // with a row kept
    std::map<std::string, std::vector<Place>> ignored_kept;
    std::map<std::string, std::int64_t> background_held;
    std::vector<double> nx;
    std::vector<double> ny;
    for (size_t r = 0; r < n; ++r) {
        if (!active[r]) continue;
        const auto s = static_cast<size_t>(table.sources.at(r));
        const std::string& path = table.source_paths.at(s);
        const int kind = table.kinds.at(r);
        const double x = table.xs.at(r);
        const double y = table.ys.at(r);
        bool keep = source_ok.at(s);
        if (keep) {
            const ImageFacts& f = *by_path.at(path);
            if (kind == ts::kLabel) {
                const auto& of = labels_of.at(path);
                const auto found = of.find(table.label_ids.at(r));
                const FactLabel* label = found == of.end() ? nullptr : found->second;
                // Linked or unlinked since: cut again, so the object's
                // views are split together.
                keep = label != nullptr && has_row.count({path, label->id}) == 0 &&
                       label->class_name == table.classes.at(table.labels.at(r)) &&
                       label->object_id == table.object_ids.at(r) &&
                       close_to(label->x, label->y, x, y);
                if (keep) has_row.insert({path, label->id});
            } else if (kind == ts::kIgnored) {
                keep = std::any_of(f.ignored.begin(), f.ignored.end(),
                                   [&](const Place& p) { return close_to(p.x, p.y, x, y); });
                if (keep) ignored_kept[path].push_back({x, y});
            } else {
                // Background or a mistake: on a fully labelled image, and
                // still away from every label.
                f.near(nx, ny);
                keep = f.complete && far_px({x}, {y}, nx, ny, keep_away_px(f, pixels))[0];
                if (keep && kind == ts::kBackground) ++background_held[path];
            }
        }
        if (!keep) remove.push_back(static_cast<std::int64_t>(r));
    }
    const std::int64_t kept =
        static_cast<std::int64_t>(std::count(active.begin(), active.end(), true)) -
        static_cast<std::int64_t>(remove.size());

    // The labels and ignored places without a row.
    std::vector<ts::NewRow> new_labels;
    std::vector<ts::NewRow> new_ignored;
    for (const ImageFacts& f : facts.images) {
        for (const FactLabel& label : f.labels) {
            if (has_row.count({f.path, label.id}) > 0) continue;
            ts::NewRow row;
            row.path = f.path;
            row.x = label.x;
            row.y = label.y;
            row.class_name = label.class_name;
            row.kind = ts::kLabel;
            row.label_id = label.id;
            row.object_id = label.object_id;
            new_labels.push_back(std::move(row));
        }
        const auto kept_here = ignored_kept.find(f.path);
        std::vector<Place> held =
            kept_here == ignored_kept.end() ? std::vector<Place>{} : kept_here->second;
        for (const Place& place : f.ignored) {
            const bool there = std::any_of(held.begin(), held.end(), [&](const Place& h) {
                return close_to(h.x, h.y, place.x, place.y);
            });
            if (there) continue;
            ts::NewRow row;
            row.path = f.path;
            row.x = place.x;
            row.y = place.y;
            row.class_name = ts::kHardNegative;
            row.kind = ts::kIgnored;
            new_ignored.push_back(std::move(row));
            held.push_back(place);
        }
    }

    // Background: ratio x the labels, shared out by area.
    const auto label_rows =
        static_cast<std::int64_t>(has_row.size() + new_labels.size());
    std::vector<const ImageFacts*> complete;
    std::vector<double> areas;
    for (const ImageFacts& f : facts.images) {
        if (!f.complete) continue;
        complete.push_back(&f);
        areas.push_back(f.area());
    }
    // math.ceil(max(0.0, ratio) * labels): a NaN ratio is none.
    const double at_least_none = ratio > 0.0 ? ratio : 0.0;
    const auto wanted = static_cast<std::int64_t>(
        std::ceil(at_least_none * static_cast<double>(label_rows)));
    std::vector<ts::NewRow> new_background;
    const double area = python_float_sum(areas);
    if (wanted != 0 && area > 0.0) {
        for (size_t i = 0; i < complete.size(); ++i) {
            const ImageFacts& f = *complete[i];
            // int(round(wanted * area / all)): a half to the even number.
            const auto share = static_cast<std::int64_t>(
                std::nearbyint(static_cast<double>(wanted) * areas[i] / area));
            const auto held = background_held.find(f.path);
            const std::int64_t shortfall =
                share - (held == background_held.end() ? 0 : held->second);
            if (shortfall > 0) {
                std::vector<ts::NewRow> places =
                    background_places(f, shortfall, pixels, rng);
                for (ts::NewRow& row : places) new_background.push_back(std::move(row));
            }
        }
    }

    // Splits: every class (the hard negatives one) near the shares.
    const ts::Table after = without(table, remove);
    const ts::SplitCounts from_table = ts::split_counts(after);
    const ts::ObjectSplits objects = ts::object_splits(after);
    Plan plan;
    plan.add = std::move(new_labels);
    for (ts::NewRow& row : new_ignored) plan.add.push_back(std::move(row));
    for (ts::NewRow& row : new_background) plan.add.push_back(std::move(row));
    std::vector<std::string> classes;
    std::vector<std::string> object_ids;
    for (const ts::NewRow& row : plan.add) {
        classes.push_back(row.class_name);
        object_ids.push_back(row.object_id);
    }
    const std::vector<int> splits =
        ts::assign_splits(classes, object_ids, from_table, objects, shares, rng);
    for (size_t i = 0; i < plan.add.size(); ++i) plan.add[i].split = splits[i];
    std::sort(remove.begin(), remove.end());
    plan.remove = std::move(remove);
    plan.keep = kept;
    return plan;
}

ts::Table without(const ts::Table& table, const std::vector<std::int64_t>& remove) {
    ts::Table copy = table;
    for (const std::int64_t r : remove) copy.removed.at(static_cast<size_t>(r)) = true;
    return copy;
}

std::vector<ts::NewRow> background_places(const ImageFacts& f, std::int64_t count,
                                          int pixels, NumpyGenerator& rng) {
    const PerAxis factor = f.factors();
    const ResampledSize size = resampled_size(f.width, f.height, f.scale);
    const double side = static_cast<double>(kBackgroundSquare);
    std::vector<double> nx;
    std::vector<double> ny;
    f.near(nx, ny);
    const PerAxis reach = keep_away_px(f, pixels);
    std::vector<ts::NewRow> out;
    // int(math.ceil(count / PER_SQUARE)) * 3 + 3 squares at most.
    const auto squares = static_cast<std::int64_t>(std::ceil(
                             static_cast<double>(count) / kPerSquare)) * 3 + 3;
    std::vector<double> xs;
    std::vector<double> ys;
    for (std::int64_t square = 0; square < squares; ++square) {
        if (static_cast<std::int64_t>(out.size()) >= count) break;
        // The square's corner, then its places: across, then down, as
        // numpy draws them.
        const double sx0 = rng.uniform(0.0, std::max(0.0, size.width - side));
        const double sy0 = rng.uniform(0.0, std::max(0.0, size.height - side));
        const double sw = std::min(side, static_cast<double>(size.width));
        const double sh = std::min(side, static_cast<double>(size.height));
        const std::int64_t take = std::min<std::int64_t>(
            kPerSquare, count - static_cast<std::int64_t>(out.size()));
        xs.resize(static_cast<size_t>(take * 3));
        ys.resize(static_cast<size_t>(take * 3));
        for (double& x : xs) x = (sx0 + rng.uniform(0.0, sw)) / factor.x;
        for (double& y : ys) y = (sy0 + rng.uniform(0.0, sh)) / factor.y;
        const std::vector<bool> away = far_px(xs, ys, nx, ny, reach);
        std::int64_t taken = 0;
        for (size_t i = 0; i < xs.size() && taken < take; ++i) {
            if (!away[i]) continue;
            ts::NewRow row;
            row.path = f.path;
            row.x = xs[i];
            row.y = ys[i];
            row.class_name = ts::kHardNegative;
            row.kind = ts::kBackground;
            out.push_back(std::move(row));
            ++taken;
        }
    }
    return out;
}

// -- reading and writing ----------------------------------------------------------

Applied apply_update(const learn::Trunk& trunk, ts::TrainingSet& training_set,
                     const Plan& plan, const Facts& facts,
                     const LearnProgress& progress, const LearnStop& stop) {
    Applied out;
    training_set.set_removed(plan.remove);
    out.removed = static_cast<std::int64_t>(plan.remove.size());
    const std::map<std::string, const ImageFacts*> by_path = facts.by_path();
    // Each image's rows, the images in the order the plan first names them.
    std::vector<std::string> order;
    std::map<std::string, std::vector<ts::NewRow>> groups;
    for (const ts::NewRow& row : plan.add) {
        auto [found, made] = groups.try_emplace(row.path);
        if (made) order.push_back(row.path);
        found->second.push_back(row);
    }
    const auto total = static_cast<std::int64_t>(plan.add.size());
    std::int64_t done = 0;
    const int pixels = training_set.pixels();
    const size_t chip = static_cast<size_t>(pixels) * pixels * 3;
    for (const std::string& path : order) {
        const std::vector<ts::NewRow>& rows = groups.at(path);
        const ImageFacts& f = *by_path.at(path);
        const auto count = static_cast<std::int64_t>(rows.size());
        if (progress) {
            progress("Cutting " + std::to_string(count) + " snippet" +
                         (count == 1 ? "" : "s") + " of " + f.name,
                     done, total);
        }
        learn::Places read;
        try {
            read = read_rows(trunk, f, rows, pixels, stop);
        } catch (const LearnCancelled&) {
            throw;  // what is read is in the file already
        } catch (const std::exception& error) {
            // An unreadable image: passed over.
            out.unreadable.emplace_back(f.name, error.what());
            out.unread += count;
            done += count;
            continue;
        }
        std::vector<ts::NewRow> kept;
        std::vector<std::uint8_t> chips;
        std::vector<float> described;
        for (size_t i = 0; i < rows.size(); ++i) {
            if (!read.read[i]) continue;
            kept.push_back(rows[i]);
            chips.insert(chips.end(),
                         read.chips.begin() + static_cast<std::ptrdiff_t>(i * chip),
                         read.chips.begin() + static_cast<std::ptrdiff_t>((i + 1) * chip));
            const auto first = static_cast<std::ptrdiff_t>(i * learn::kTrunkFeatures);
            described.insert(described.end(), read.described.begin() + first,
                             read.described.begin() + first + learn::kTrunkFeatures);
        }
        out.unread += count - static_cast<std::int64_t>(kept.size());
        if (!kept.empty()) {
            training_set.append(kept, chips, described, {{path, f.mark}});
            for (const ts::NewRow& row : kept) ++out.added[ts::kind_name(row.kind)];
        }
        done += count;
    }
    if (progress) progress("The training set is up to date", total, total);
    return out;
}

learn::Places read_rows(const learn::Trunk& trunk, const ImageFacts& f,
                        const std::vector<ts::NewRow>& rows, int pixels,
                        const LearnStop& stop) {
    raster::Resampled resampled(f.path, f.scale, f.display);
    raster::ResampledReader picture(resampled);
    std::vector<double> rxs;
    std::vector<double> rys;
    for (const ts::NewRow& row : rows) {
        const PerAxis at = resampled.to_resampled(row.x, row.y);
        rxs.push_back(at.x);
        rys.push_back(at.y);
    }
    return learn::read_places(trunk, picture, rxs, rys, pixels, learn::kPlaceCore,
                              stop);
}

}  // namespace geolabeller::view::detection
