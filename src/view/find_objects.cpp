#include "view/find_objects.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <set>
#include <system_error>

#include "core/detection_scores.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "core/snippet_spec.h"

namespace geolabeller::view::findobjects {

namespace ts = raster::trainingset;
namespace du = view::detection;

namespace {

// A spin box's value: rounded to its decimals, then held to its range;
// NaN, which no box can show, is ``fallback``.
double spin(double value, double low, double high, int decimals, double fallback) {
    if (std::isnan(value)) return fallback;
    if (std::isfinite(value)) {
        const std::optional<double> rounded = python_float(fixed(value, decimals));
        if (rounded) value = *rounded;
    }
    return std::clamp(value, low, high);
}

int spin(std::int64_t value, int low, int high) {
    return static_cast<int>(std::clamp<std::int64_t>(value, low, high));
}

std::string plural(std::int64_t n, const char* word) {
    return std::to_string(n) + " " + word + (n == 1 ? "" : "s");
}

std::string file_name(const std::string& path) {
    return to_utf8(from_utf8(path).filename());
}

// The letters in ``text`` (UTF-8): what Python's len() counts.
std::size_t letters(const std::string& text) {
    return static_cast<std::size_t>(
        std::count_if(text.begin(), text.end(),
                      [](unsigned char c) { return (c & 0xC0) != 0x80; }));
}

// The first ``count`` letters of ``text`` (UTF-8), and its last.
std::string first_letters(const std::string& text, std::size_t count) {
    std::size_t at = 0;
    for (; at < text.size(); ++at) {
        if ((static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) continue;
        if (count == 0) break;
        --count;
    }
    return text.substr(0, at);
}

std::string last_letters(const std::string& text, std::size_t count) {
    std::size_t at = text.size();
    while (at > 0 && count > 0) {
        --at;
        if ((static_cast<unsigned char>(text[at]) & 0xC0) != 0x80) --count;
    }
    return text.substr(at);
}

constexpr const char* kDots = "\xE2\x80\xA6";     // one letter: an ellipsis

// describe_file, or nothing where it cannot say (a file it throws on is
// not a training set to use).
std::optional<ts::FileInfo> described(const std::string& path) {
    try {
        return ts::describe_file(path);
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

bool other_square(const ts::FileInfo& info, double metres, std::int64_t pixels) {
    return std::abs(info.metres - metres) > 1e-6 || info.pixels != pixels;
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return n % 2 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2.0;
}

}  // namespace

// -- the boxes ------------------------------------------------------------------------

void Fields::hold() {
    const Fields d;
    metres = spin(metres, 0.5, 100000.0, 1, d.metres);
    pixels = spin(pixels, 32, 512);
    if (std::none_of(std::begin(kViewChoices), std::end(kViewChoices),
                     [this](const ViewChoice& c) { return c.views == views; })) {
        views = kViewChoices[0].views;
    }
    train_share = spin(train_share, 1, 100);
    validate_share = spin(validate_share, 0, 100 - train_share);
    ratio = spin(ratio, 1.0, 100.0, 0, d.ratio);
    batch = spin(batch, 8, 4096);
    epochs = spin(epochs, 1, 1000);
    mining = spin(mining, 0, 5);
    threshold = spin(threshold, 0.05, 0.99, 2, d.threshold);
}

std::string Fields::test_text() const {
    return std::to_string(test_share()) + " % test";
}

std::string Fields::options_text() const {
    const char* dot = " \xC2\xB7 ";
    return "split " + std::to_string(train_share) + " / " + std::to_string(validate_share) +
           " / " + std::to_string(test_share()) + dot + fixed(ratio, 0) + "x negatives" + dot +
           "batch " + std::to_string(batch) + dot + plural(epochs, "epoch") + dot + "mining " +
           std::to_string(mining);
}

std::string Fields::square_text() const {
    return general(metres) + " m at " + std::to_string(pixels) + " px";
}

std::string Fields::look_text() const {
    return second_look ? plural(views, "view") : "Off";
}

// -- the settings kept --------------------------------------------------------------------

geolabeller::detection::Settings stored_settings(const Settings& app) {
    const std::string text = app.text(kSettingsKey);
    if (text.empty()) return {};
    try {
        return geolabeller::detection::Settings::from_dict(python_json_load(text));
    } catch (const std::exception&) {
        return {};
    }
}

void save_settings(Settings& app, const geolabeller::detection::Settings& settings) {
    app.set_text(kSettingsKey, dump_python(settings.to_dict(), std::nullopt, true));
}

Fields fields_of(const geolabeller::detection::Settings& stored) {
    Fields f;
    f.metres = stored.metres;
    f.pixels = static_cast<int>(std::clamp<std::int64_t>(stored.pixels, 0, 1 << 30));
    f.second_look = stored.second_look;
    f.views = static_cast<int>(stored.views);
    f.train_share = static_cast<int>(std::clamp<std::int64_t>(stored.split[0], 0, 1000));
    f.validate_share = static_cast<int>(std::clamp<std::int64_t>(stored.split[1], 0, 1000));
    f.ratio = stored.ratio;
    f.batch = static_cast<int>(std::clamp<std::int64_t>(stored.batch, 0, 1 << 30));
    f.epochs = static_cast<int>(std::clamp<std::int64_t>(stored.epochs, 0, 1 << 30));
    f.mining = static_cast<int>(std::clamp<std::int64_t>(stored.mining, 0, 1000));
    f.threshold = stored.threshold;
    f.hold();
    return f;
}

// -- the classes ---------------------------------------------------------------------------

std::vector<ClassRow> class_rows(const Project& project,
                                 const std::vector<std::string>& left_out) {
    const std::map<std::string, std::int64_t> counts = geolabeller::detection::class_counts(project);
    std::vector<ClassRow> rows;
    for (const std::string& name : geolabeller::detection::class_order(project)) {
        ClassRow row;
        row.name = name;
        const auto it = counts.find(name);
        row.count = it == counts.end() ? 0 : it->second;
        row.teachable = row.count >= geolabeller::detection::kMinLabels;
        row.ticked = row.teachable &&
                     std::find(left_out.begin(), left_out.end(), name) == left_out.end();
        row.text = name + " (" + plural(row.count, "label") +
                   (row.teachable ? ")"
                                  : "; needs " + std::to_string(geolabeller::detection::kMinLabels) + ")");
        rows.push_back(std::move(row));
    }
    return rows;
}

geolabeller::detection::Settings settings_of(const Fields& fields, const std::vector<ClassRow>& rows,
                                const geolabeller::detection::Settings& stored) {
    std::set<std::string> left_out;
    std::set<std::string> shown;
    for (const ClassRow& row : rows) {
        shown.insert(row.name);
        if (row.teachable && !row.ticked) left_out.insert(row.name);
    }
    for (const std::string& name : stored.left_out) {
        if (!shown.contains(name)) left_out.insert(name);
    }
    geolabeller::detection::Settings s;
    s.metres = fields.metres;
    s.pixels = fields.pixels;
    s.left_out.assign(left_out.begin(), left_out.end());
    const int validate = std::min(fields.validate_share, 100 - fields.train_share);
    s.split = {fields.train_share, validate, 100 - fields.train_share - validate};
    s.ratio = fields.ratio;
    s.batch = fields.batch;
    s.epochs = fields.epochs;
    s.mining = fields.mining;
    s.second_look = fields.second_look;
    s.views = fields.views;
    s.threshold = fields.threshold;
    s.seed = stored.seed;
    return s;
}

// -- the training set file ---------------------------------------------------------------

std::map<std::string, std::string> chosen_sets(const Settings& app) {
    std::map<std::string, std::string> out;
    try {
        const Json data = python_json_load(app.text(kSetsKey, "{}"));
        if (!data.is_object()) return out;
        for (const auto& [project, file] : data.items()) {
            if (file.is_string() && !file.get<std::string>().empty()) {
                out[project] = file.get<std::string>();
            }
        }
    } catch (const std::exception&) {
        return {};
    }
    return out;
}

void choose_set(Settings& app, const std::string& project_path,
                const std::string& set_path) {
    std::map<std::string, std::string> chosen = chosen_sets(app);
    if (set_path.empty()) {
        chosen.erase(project_path);
    } else {
        chosen[project_path] = set_path;
    }
    Json data = Json::object();
    for (const auto& [project, file] : chosen) data[project] = file;
    app.set_text(kSetsKey, dump_python(data, std::nullopt, true));
}

std::string training_set_path(const Settings& app, const std::string& project_path,
                              double metres, int pixels) {
    if (project_path.empty()) return {};
    const std::map<std::string, std::string> chosen = chosen_sets(app);
    if (const auto it = chosen.find(project_path); it != chosen.end()) return it->second;
    return ts::default_path(project_path, metres, pixels);
}

SetTexts set_texts(const Settings& app, const std::string& project_path, double metres,
                   int pixels) {
    if (project_path.empty()) return {};
    const std::string path = training_set_path(app, project_path, metres, pixels);
    const bool chosen = chosen_sets(app).contains(project_path);
    SetTexts out;
    out.name = file_name(path) + (chosen ? "" : " (default)");
    const std::optional<ts::FileInfo> info = described(path);
    if (!info) {
        std::error_code error;
        const auto size = std::filesystem::file_size(from_utf8(path), error);
        out.problem = !error && size > 0;
        out.label = out.problem ? "Not a training set: choose another file."
                                : "Not made yet: Train or Update cuts the snippets into it.";
    } else if (other_square(*info, metres, pixels)) {
        out.problem = true;
        out.label = "It holds " + general(info->metres) + " m squares at " +
                    std::to_string(info->pixels) +
                    " px, not the square set above: set the square back, or choose "
                    "another file.";
    } else {
        out.label = describe_held(*info);
    }
    return out;
}

std::string classes_text(const std::vector<ClassRow>& rows, bool by_name) {
    std::size_t teachable = 0;
    std::size_t ticked = 0;
    std::string names;
    for (const ClassRow& row : rows) {
        if (!row.teachable) continue;
        ++teachable;
        if (!row.ticked) continue;
        ++ticked;
        names += (names.empty() ? "" : ", ") + row.name;
    }
    if (teachable == 0) return "None yet";
    if (ticked == 0) return "None";
    if (by_name && letters(names) <= kClassesFit) return names;
    return std::to_string(ticked) + " of " + std::to_string(teachable);
}

std::string train_line(const SetTexts& set, const Fields& fields) {
    const std::string what = set.problem ? set.label : fields.options_text();
    return set.name.empty() ? what : set.name + " \xC2\xB7 " + what;
}

std::string describe_held(const ts::FileInfo& info) {
    std::int64_t total = 0;
    std::string each;
    for (const auto& [name, n] : info.labels) {
        total += n;
        if (n == 0) continue;
        each += (each.empty() ? "" : ", ") + name + " " + std::to_string(n);
    }
    const std::int64_t negatives = info.background + info.ignored + info.mistakes;
    std::string text = "Holds " + plural(total, "label");
    if (total) text += " (" + each + ")";
    text += "; " + std::to_string(negatives) + " hard negatives (" +
            std::to_string(info.background) + " background, " +
            std::to_string(info.mistakes) + " mistakes, " + std::to_string(info.ignored) +
            " ignored)";
    text += "; split " + std::to_string(info.split[0]) + " / " +
            std::to_string(info.split[1]) + " / " + std::to_string(info.split[2]);
    text += "; " + fixed(static_cast<double>(info.bytes) / 1e6, 1) + " MB.";
    return text;
}

std::string describe_applied(const du::Applied& applied) {
    std::string text;
    if (applied.added.empty() && !applied.removed) {
        text = "The training set was up to date";
    } else {
        std::string parts;
        for (const auto& [kind, word] : {std::pair{"label", "labels"},
                                         std::pair{"background", "background"},
                                         std::pair{"ignored", "ignored"},
                                         std::pair{"mistake", "mistakes"}}) {
            const auto it = applied.added.find(kind);
            if (it == applied.added.end() || it->second == 0) continue;
            parts += (parts.empty() ? "" : ", ") + std::to_string(it->second) + " " + word;
        }
        text = parts.empty() ? "Added nothing" : "Added " + parts;
        if (applied.removed) {
            text += "; " + std::to_string(applied.removed) + " no longer right set aside";
        }
    }
    if (applied.unread) {
        text += "; " + std::to_string(applied.unread) + " on no data or unreadable left out";
    }
    return text;
}

// -- the detector ---------------------------------------------------------------------------

std::string hint(const Project& project, double metres, int pixels) {
    std::vector<double> sizes;
    std::vector<double> lengths;
    for (const auto& image : project.images()) {
        if (image->labels.empty()) continue;
        if (const std::optional<PerAxis> per = metres_per_pixel(*image)) {
            sizes.push_back(per->x);
        }
        for (const Label& label : image->labels) {
            if (label.length_m && *label.length_m != 0.0) lengths.push_back(*label.length_m);
        }
    }
    std::vector<std::string> parts;
    if (!sizes.empty()) {
        const double mpp = median(sizes);
        const double original = metres / mpp;
        parts.push_back("On the labelled images (" + fixed(mpp, 2) +
                        " m a pixel) the square is about " + fixed(original, 0) +
                        " original pixels, " +
                        (pixels > original ? "enlarged" : "shrunk") + " to " +
                        std::to_string(pixels) + ".");
    }
    if (!lengths.empty()) {
        const double length = median(lengths);
        parts.push_back("Measured labels are about " + fixed(length, 1) +
                        " m long: a square of " + fixed(1.5 * length, 0) +
                        " m suits them, and one comes out at " +
                        fixed(length / metres * pixels, 0) + " px.");
    }
    std::string text;
    for (const std::string& part : parts) text += (text.empty() ? "" : " ") + part;
    return text;
}

namespace {

// object[key] where it is a number (not a bool), else nothing.
std::optional<double> number_at(const Json& object, const char* key) {
    if (!object.is_object()) return std::nullopt;
    const auto it = object.find(key);
    if (it == object.end() || !it->is_number()) return std::nullopt;
    return it->get<double>();
}

// "93%", or "-" where there is no such score.
std::string percent_at(const Json& object, const char* key) {
    const std::optional<double> value = number_at(object, key);
    return value && std::isfinite(*value) ? fixed(*value * 100.0, 0) + "%" : "-";
}

// A count as the file holds it: "90", or "-".
std::string count_at(const Json& object, const char* key) {
    const std::optional<double> value = number_at(object, key);
    return value && std::isfinite(*value) ? general(*value) : "-";
}

// "2026-12-09T10:00:00Z" -> "2026-12-09 10:00 UTC"; what is not such a
// time is shown as it is.
std::string trained_when(const std::string& stamp) {
    if (stamp.size() >= 16 && stamp[10] == 'T') {
        return stamp.substr(0, 10) + " " + stamp.substr(11, 5) + " UTC";
    }
    return stamp;
}

}  // namespace

DetectorCard detector_card(const geolabeller::detection::DetectorModel* model, bool saved,
                           bool changed) {
    DetectorCard card;
    if (model == nullptr) {
        card.state = saved ? DetectorState::Untrained : DetectorState::Unsaved;
        card.headline = saved ? "Not trained yet" : "Not saved";
        card.note = saved ? "Tick the classes to learn, then Train."
                          : "Save the project first: the detector and its proposals are "
                            "kept beside it.";
        return card;
    }
    card.state = changed ? DetectorState::OutOfDate : DetectorState::Trained;
    card.headline = changed ? "Out of date" : "Trained";
    card.when = trained_when(model->trained_at);
    if (changed) {
        card.note = "The labels or settings have changed since: train again to learn "
                    "from them.";
    }
    // "12 labels", "1 image": a count the file holds, with its noun.
    const auto count = [&](const char* key, const char* word) {
        const std::optional<double> n = number_at(model->counts, key);
        if (!n || !std::isfinite(*n)) return plural(0, word);
        return std::trunc(*n) == *n ? plural(static_cast<std::int64_t>(*n), word)
                                    : general(*n) + " " + word + "s";
    };
    // Its classes by name while the names fit a line; else how many, the
    // names kept for the line's tooltip.
    std::string classes;
    for (const std::string& name : model->classes) {
        classes += (classes.empty() ? "" : ", ") + name;
    }
    if (letters(classes) > kCardClassesFit) {
        card.class_names = classes;
        classes = std::to_string(model->classes.size()) + " classes";
    }
    card.details = count("labels", "label") + " from " + count("images", "image") + " \xC2\xB7 " +
                   classes + " \xC2\xB7 " + general(model->metres) + " m square at " +
                   std::to_string(model->pixels) + " px" +
                   (model->namer ? " \xC2\xB7 second look" : "");

    const Json& scores = model->scores ? *model->scores : Json(nullptr);
    const Json* d = nullptr;
    if (scores.is_object() && scores.contains("detector") && scores.at("detector").is_object()) {
        d = &scores.at("detector");
    }
    if (d == nullptr || d->empty()) return card;
    const std::optional<double> threshold = number_at(*d, "threshold");
    card.scored_on = "Test split: " + plural(static_cast<std::int64_t>(
                                                 number_at(*d, "labels").value_or(0.0)),
                                             "label") +
                     " and " +
                     plural(static_cast<std::int64_t>(
                                number_at(*d, "hard_negatives").value_or(0.0)),
                            "hard negative") +
                     (threshold ? ", proposing at " + fixed(*threshold, 2) : "");
    const std::optional<double> ap = number_at(*d, "average_precision");
    card.figures.push_back(
        {"Average precision", ap && std::isfinite(*ap) ? fixed(*ap, 2) : "-",
         "How well its sureness puts the objects before the empty ground, from 0 to 1:\n"
         "the one figure to compare detectors by."});
    card.figures.push_back({"Found", percent_at(*d, "recall"),
                            "Of the labels in the test split, the share it proposes\n"
                            "(recall)."});
    card.figures.push_back({"Precision", percent_at(*d, "precision"),
                            "Of what it proposes in the test split, the share that is\n"
                            "a labelled object."});
    card.figures.push_back({"False alarms", percent_at(*d, "false_alarms"),
                            "Of the hard negatives in the test split - ground with\n"
                            "nothing on it - the share it takes for an object."});
    card.figures.push_back({"Class right", percent_at(*d, "class_right"),
                            "Of the labels it finds, the share it gives the right class."});
    if (scores.contains("namer") && scores.at("namer").is_object() &&
        number_at(scores.at("namer"), "labels").value_or(0.0) > 0.0) {
        card.figures.push_back({"Second look", percent_at(scores.at("namer"), "right"),
                                "Of the labels, the share the second look gives the\n"
                                "right class."});
    }
    if (d->contains("classes") && d->at("classes").is_object() && d->at("classes").size() > 1) {
        for (const auto& [name, entry] : d->at("classes").items()) {
            card.classes.push_back({name, count_at(entry, "labels"), percent_at(entry, "recall"),
                                    percent_at(entry, "precision")});
        }
        // In the detector's order of classes, where it names them.
        const auto rank = [&](const std::string& name) {
            const auto it = std::find(model->classes.begin(), model->classes.end(), name);
            return static_cast<size_t>(it - model->classes.begin());
        };
        std::stable_sort(card.classes.begin(), card.classes.end(),
                         [&](const ClassFigures& a, const ClassFigures& b) {
                             return rank(a.name) < rank(b.name);
                         });
    }
    return card;
}

bool labels_changed(const geolabeller::detection::DetectorModel& model, const Project& project,
                    const geolabeller::detection::Settings& settings, const geolabeller::detection::Notes& notes) {
    const std::vector<std::string> classes = geolabeller::detection::taught_classes(project, settings);
    const du::Facts facts = du::project_facts(project, settings.spec(), notes);
    return geolabeller::detection::training_signature(facts, settings, classes) != model.signature;
}

// -- the group to look in -----------------------------------------------------------------

std::string group_text(const Tree::GroupRow* row) {
    if (row == nullptr) return kNoGroup;
    if (letters(row->path) <= kGroupFit) return row->path;
    std::string text = (row->depth > 0 ? std::string(kDots) + "/" : std::string()) + row->name;
    const std::size_t length = letters(text);
    if (length > kGroupFit) {
        const std::size_t tail = (kGroupFit - 1) / 2;
        text = first_letters(text, kGroupFit - 1 - tail) + kDots + last_letters(text, tail);
    }
    return text;
}

std::string images_text(int count) {
    return count ? plural(count, "image") : std::string("no images");
}

std::optional<Tree::GroupRow> group_row(const Tree& tree, const std::string& path) {
    for (Tree::GroupRow& row : tree.group_rows()) {
        if (row.path == path && row.layers > 0) return std::move(row);
    }
    return std::nullopt;
}

std::optional<Tree::GroupRow> start_group(const Tree& tree) {
    std::vector<Tree::GroupRow> rows = tree.group_rows();
    rows.erase(std::remove_if(rows.begin(), rows.end(),
                              [](const Tree::GroupRow& row) { return row.layers == 0; }),
               rows.end());
    const std::string selected = tree.tree_path(tree.selected_group());
    for (Tree::GroupRow& row : rows) {
        if (row.path == selected) return std::move(row);
    }
    if (rows.size() == 1) return std::move(rows.front());
    return std::nullopt;
}

std::vector<const ImageEntry*> group_images(const Tree& tree, const Scene& scene,
                                            const Project& project, const TreeNode* group) {
    // (A scene has one layer a path and a project one image a path: none
    // comes twice.)
    std::vector<const ImageEntry*> out;
    if (group == nullptr || !group->is_group) return out;
    for (const LayerId id : tree.layers_under(group)) {
        const Layer* layer = scene.get(id);
        if (layer == nullptr) continue;
        if (const ImageEntry* image = project.image(layer->path)) out.push_back(image);
    }
    return out;
}

std::string group_gone_text(const std::string& path) {
    return path + " is no longer in the Layers panel: choose another group.";
}

std::string group_empty_text(const std::string& path) { return path + " has no images."; }

// -- what a training or an update starts from ------------------------------------------------

Gather gather(const Project& project, const geolabeller::detection::Settings& settings,
              const geolabeller::detection::Notes& notes, const std::string& set_path) {
    Gather out;
    Gathered g;
    g.classes = geolabeller::detection::taught_classes(project, settings);
    g.facts = du::project_facts(project, settings.spec(), notes);
    if (g.facts.images.empty()) {
        out.refusal = g.facts.no_ground
                          ? "No labelled image has georeferencing: the square is measured "
                            "in metres."
                          : "Nothing is labelled.";
        return out;
    }
    if (const std::optional<ts::FileInfo> info = described(set_path);
        info && other_square(*info, settings.metres, settings.pixels)) {
        out.refusal = file_name(set_path) + " holds " + general(info->metres) +
                      " m squares at " + std::to_string(info->pixels) +
                      " px: set the square back, or choose another training set (Default "
                      "makes one for this square).";
        return out;
    }
    g.set_path = set_path;
    out.gathered = std::move(g);
    return out;
}

// -- the words of the work ---------------------------------------------------------------------

std::string training_text(size_t images, std::int64_t no_ground) {
    return "Training on " + plural(static_cast<std::int64_t>(images), "image") +
           (no_ground ? "; " + std::to_string(no_ground) + " without georeferencing left out"
                      : "") +
           "...";
}

std::string trained_text(double seconds, const std::string& kept_as,
                         const du::Applied& applied, std::int64_t mined) {
    return "Trained in " + fixed(seconds, 0) + " s and kept as " + kept_as + ". " +
           describe_applied(applied) +
           (mined ? "; " + std::to_string(mined) + " of its mistakes added" : "") + ".";
}

std::string updated_text(double seconds, const du::Applied& applied) {
    return "Training set updated in " + fixed(seconds, 0) + " s. " +
           describe_applied(applied) + ".";
}

std::string weights_path(const std::string& project_path, double metres, std::int64_t pixels) {
    if (project_path.empty()) return {};
    const std::filesystem::path project = from_utf8(project_path);
    return to_utf8(project.parent_path() /
                   from_utf8(to_utf8(project.stem()) + "-" + general(metres) + "m-" +
                             std::to_string(pixels) + "px.h5"));
}

std::string loaded_weights_text(const std::string& picked_name,
                                const geolabeller::detection::DetectorModel& model,
                                const std::string& kept_as) {
    std::string classes;
    for (const std::string& name : model.classes) {
        classes += (classes.empty() ? "" : ", ") + name;
    }
    return "Loaded the weights in " + picked_name + " (" + classes + "; " +
           general(model.metres) + " m at " + std::to_string(model.pixels) +
           " px) and kept them as " + kept_as + ".";
}

std::string nothing_to_look_at(const std::string& what, std::int64_t no_ground) {
    return "Nothing to look at " + what +
           ": every image is fully labelled, a hard negative source" +
           (no_ground ? ", or without georeferencing." : ".");
}

std::string looking_at(size_t images, const std::string& what) {
    return "Looking at " + plural(static_cast<std::int64_t>(images), "image") + " " + what +
           "...";
}

std::string ran_text(const geolabeller::detection::ScanResult& result, const geolabeller::detection::Written& written,
                     std::int64_t no_ground) {
    std::string text = result.summary() + " (" + fixed(result.seconds, 0) + " s)";
    if (written.kept || written.elsewhere) {
        text += "; the file keeps " + std::to_string(written.kept) + " answered before and " +
                std::to_string(written.elsewhere) + " on other images";
    }
    if (!written.set_aside.empty()) {
        text += "; the file there could not be read, so it was kept as " + written.set_aside;
    }
    if (no_ground) {
        text += "; " + std::to_string(no_ground) + " without georeferencing left out";
    }
    return text + ".";
}

std::string failed_text(Job job, const std::string& why) {
    const char* what = "";
    switch (job) {
        case Job::Train: what = "Training"; break;
        case Job::Scan: what = "The run"; break;
        case Job::Load: what = "Reading the detector"; break;
        case Job::Update: what = "Updating the training set"; break;
        case Job::Weights: what = "Loading the weights"; break;
        case Job::None: break;
    }
    return *what ? std::string(what) + ": " + why : why;
}

Json run_meta(const geolabeller::detection::DetectorModel& model, double threshold) {
    Json detector = Json::object();
    detector["metres"] = model.metres;
    detector["pixels"] = model.pixels;
    detector["classes"] = model.classes;
    detector["trained_at"] = model.trained_at;
    detector["threshold"] = threshold;
    Json meta = Json::object();
    meta["detector"] = std::move(detector);
    return meta;
}

}  // namespace geolabeller::view::findobjects
