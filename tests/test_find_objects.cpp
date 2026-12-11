// view/find_objects: what the Find Objects window's boxes hold, the
// settings and training set file it keeps, its classes and the words it
// says - the Python app's tests/test_find_objects_window.py, in the
// window's own terms (Ryan, 2026-12-09: the two apps need not match
// exactly, so the words are checked here, not against the Python app).

#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include "core/detection_settings.h"
#include "core/detections.h"
#include "core/detector_model.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/settings.h"
#include "raster/training_set.h"
#include "scratch.h"
#include "view/detection_session.h"
#include "view/find_objects.h"
#include "view/scene.h"
#include "view/tree.h"

using namespace geolabeller;
using namespace geolabeller::testing;
namespace fo = geolabeller::view::findobjects;
namespace ts = geolabeller::raster::trainingset;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::EndsWith;
using Catch::Matchers::StartsWith;

namespace {

std::filesystem::path work_dir(const std::string& name) {
    const std::filesystem::path out = scratch_root() / "find_objects" / name;
    std::error_code ignored;
    std::filesystem::remove_all(out, ignored);
    std::filesystem::create_directories(out);
    return out;
}

// Three images 400 px at 0.5 m a pixel, 100 m apart; the first with 12
// boat and 3 buoy labels (the Python test's harbour).
Project harbour(const std::filesystem::path& folder) {
    Project project;
    project.add_class("boat");
    project.add_class("buoy");
    int i = 0;
    for (const char* name : {"labelled", "fresh_1", "fresh_2"}) {
        const std::string path = to_utf8(folder / (std::string(name) + ".tif"));
        ImageEntry& image = project.add_image(path, name, "survey", 400, 400);
        image.affine = std::array<double, 6>{0.5, 0.0, 500000.0 + 100.0 * i, 0.0, -0.5,
                                             4650000.0};
        image.crs_epsg = 32618;
        ++i;
    }
    const std::string labelled = to_utf8(folder / "labelled.tif");
    for (int k = 0; k < 15; ++k) {
        project.add_label(k < 12 ? "boat" : "buoy", 20.0 + 20.0 * k, 50.0, std::nullopt,
                          std::nullopt, "labelled", "survey", labelled);
    }
    return project;
}

void make_set(const std::string& path, double metres, int pixels) {
    ts::TrainingSet set(path, metres, pixels);
    std::vector<ts::NewRow> rows(3);
    rows[0] = {"a.tif", 1.0, 1.0, "boat", ts::kLabel, ts::kTrain};
    rows[1] = {"a.tif", 2.0, 1.0, "boat", ts::kLabel, ts::kTest};
    rows[2] = {"a.tif", 90.0, 90.0, ts::kHardNegative, ts::kBackground, ts::kValidate};
    const size_t chip = static_cast<size_t>(pixels) * static_cast<size_t>(pixels) * 3;
    set.append(rows, std::vector<std::uint8_t>(rows.size() * chip, 0),
               std::vector<float>(rows.size() * ts::kFeatures, 0.0f), {});
}

detection::DetectorModel fake_model(const std::string& signature = "") {
    detection::DetectorModel m;
    m.metres = 10.0;
    m.pixels = 64;
    m.classes = {"boat"};
    m.signature = signature;
    m.counts = Json{{"labels", 12}, {"images", 1}};
    m.trained_at = "2026-12-09T10:00:00Z";
    return m;
}

}  // namespace

TEST_CASE("The boxes hold what they are given, as the spin boxes do", "[find_objects]") {
    fo::Fields f;
    CHECK(f.test_text() == "15 % test");
    f.train_share = 90;
    f.hold();
    CHECK(f.validate_share == 10);
    CHECK(f.test_text() == "0 % test");
    f.metres = 24.37;
    f.pixels = 600;
    f.ratio = 12.6;
    f.threshold = 0.333;
    f.views = 3;
    f.batch = 2;
    f.epochs = 5000;
    f.mining = 9;
    f.hold();
    CHECK(f.metres == 24.4);
    CHECK(f.pixels == 512);
    CHECK(f.ratio == 13.0);
    CHECK(f.threshold == 0.33);
    CHECK(f.views == 8);
    CHECK(f.batch == 8);
    CHECK(f.epochs == 1000);
    CHECK(f.mining == 5);
    f.metres = 0.1;
    f.threshold = std::numeric_limits<double>::quiet_NaN();
    f.hold();
    CHECK(f.metres == 0.5);
    CHECK(f.threshold == 0.5);
}

TEST_CASE("The settings are kept, and what cannot be read is the defaults",
          "[find_objects]") {
    Settings app;
    CHECK(fo::stored_settings(app) == detection::Settings{});
    detection::Settings s;
    s.metres = 24.0;
    s.pixels = 128;
    s.split = {80, 10, 10};
    s.ratio = 20.0;
    s.batch = 128;
    s.epochs = 40;
    s.mining = 2;
    s.views = 2;
    s.threshold = 0.7;
    s.left_out = {"boat"};
    fo::save_settings(app, s);
    CHECK(fo::stored_settings(app) == s);
    const fo::Fields f = fo::fields_of(s);
    CHECK(f.metres == 24.0);
    CHECK(f.pixels == 128);
    CHECK(f.train_share == 80);
    CHECK(f.validate_share == 10);
    CHECK(f.views == 2);
    CHECK(f.threshold == 0.7);
    CHECK(fo::settings_of(f, {}, s) == s);
    app.set_text(fo::kSettingsKey, "not JSON");
    CHECK(fo::stored_settings(app) == detection::Settings{});
    app.set_text(fo::kSettingsKey, "[1, 2]");
    CHECK(fo::stored_settings(app) == detection::Settings{});
}

TEST_CASE("A class needs ten labels and can be left out", "[find_objects]") {
    Project project = harbour(work_dir("classes"));
    // A rejected label is not one to learn from.
    project.add_label("kayak", 5.0, 5.0, std::nullopt, std::nullopt, "fresh_1", "survey",
                      project.images()[1]->path)
        .review = "rejected";
    std::vector<fo::ClassRow> rows = fo::class_rows(project, {});
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].name == "boat");
    CHECK(rows[0].text == "boat (12 labels)");
    CHECK(rows[0].teachable);
    CHECK(rows[0].ticked);
    CHECK(rows[1].text == "buoy (3 labels; needs 10)");
    CHECK_FALSE(rows[1].teachable);
    CHECK_FALSE(rows[1].ticked);

    detection::Settings stored;
    stored.left_out = {"buoy", "gone"};
    rows[0].ticked = false;
    // Boat untick'd; buoy shown, so not kept left out; gone not shown, kept.
    CHECK(fo::settings_of(fo::Fields{}, rows, stored).left_out ==
          std::vector<std::string>{"boat", "gone"});
    // The kept choice ticks the list it fills.
    rows = fo::class_rows(project, {"boat"});
    CHECK_FALSE(rows[0].ticked);
}

TEST_CASE("The training set is beside the project unless another is chosen",
          "[find_objects]") {
    const std::filesystem::path folder = work_dir("set");
    const std::string project = to_utf8(folder / "harbour.geolabel");
    Settings app;
    CHECK(fo::training_set_path(app, project, 30.0, 100) ==
          to_utf8(folder / "harbour.training-30m-100px.h5"));
    fo::SetTexts texts = fo::set_texts(app, project, 30.0, 100);
    CHECK(texts.name == "harbour.training-30m-100px.h5 (default)");
    CHECK_THAT(texts.label, ContainsSubstring("Not made yet"));
    CHECK(fo::set_texts(app, project, 24.0, 100).name ==
          "harbour.training-24m-100px.h5 (default)");
    CHECK(fo::set_texts(app, "", 30.0, 100).name.empty());

    // Made: what it holds.
    make_set(to_utf8(folder / "harbour.training-30m-100px.h5"), 30.0, 100);
    texts = fo::set_texts(app, project, 30.0, 100);
    CHECK_THAT(texts.label, ContainsSubstring("Holds 2 labels (boat 2)"));
    CHECK_THAT(texts.label, ContainsSubstring("1 hard negatives (1 background"));
    CHECK_THAT(texts.label, ContainsSubstring("split 1 / 1 / 1"));
    CHECK_FALSE(texts.problem);

    // Another file, of another square.
    const std::string elsewhere = to_utf8(folder / "elsewhere.h5");
    make_set(elsewhere, 24.0, 128);
    fo::choose_set(app, project, elsewhere);
    CHECK(fo::training_set_path(app, project, 30.0, 100) == elsewhere);
    texts = fo::set_texts(app, project, 24.0, 100);
    CHECK(texts.name == "elsewhere.h5");
    CHECK_THAT(texts.label, ContainsSubstring("holds 24 m squares at 128 px, not the square"));
    CHECK(texts.problem);
    CHECK(fo::chosen_sets(app).at(project) == elsewhere);

    // Something else in the file.
    const std::string export_file = to_utf8(folder / "export.h5");
    std::ofstream(from_utf8(export_file), std::ios::binary) << "not a training set";
    fo::choose_set(app, project, export_file);
    texts = fo::set_texts(app, project, 30.0, 100);
    CHECK(texts.label == "Not a training set: choose another file.");
    CHECK(texts.problem);

    fo::choose_set(app, project, "");
    CHECK(fo::chosen_sets(app).empty());
    CHECK(fo::training_set_path(app, project, 30.0, 100) ==
          to_utf8(folder / "harbour.training-30m-100px.h5"));
}

TEST_CASE("What a training set holds and what an update did, in words", "[find_objects]") {
    ts::FileInfo info;
    info.labels = {{"car", 12}, {"truck", 0}, {"van", 3}};
    info.background = 100;
    info.mistakes = 7;
    info.ignored = 2;
    info.split = {80, 20, 24};
    info.bytes = 4'250'000;
    CHECK(fo::describe_held(info) ==
          "Holds 15 labels (car 12, van 3); 109 hard negatives (100 background, 7 "
          "mistakes, 2 ignored); split 80 / 20 / 24; 4.2 MB.");
    ts::FileInfo none;
    CHECK(fo::describe_held(none) ==
          "Holds 0 labels; 0 hard negatives (0 background, 0 mistakes, 0 ignored); "
          "split 0 / 0 / 0; 0.0 MB.");
    none.labels = {{"car", 1}};
    CHECK_THAT(fo::describe_held(none), ContainsSubstring("Holds 1 label (car 1);"));

    view::detection::Applied applied;
    CHECK(fo::describe_applied(applied) == "The training set was up to date");
    applied.unread = 5;
    CHECK(fo::describe_applied(applied) ==
          "The training set was up to date; 5 on no data or unreadable left out");
    applied = {};
    applied.added = {{"label", 15}, {"background", 150}, {"mistake", 3}};
    CHECK(fo::describe_applied(applied) == "Added 15 labels, 150 background, 3 mistakes");
    applied.added = {{"label", 0}};
    applied.removed = 3;
    CHECK(fo::describe_applied(applied) == "Added nothing; 3 no longer right set aside");
}

TEST_CASE("The hint reads the imagery and the measured labels", "[find_objects]") {
    Project project = harbour(work_dir("hint"));
    std::string text = fo::hint(project, 30.0, 100);
    CHECK_THAT(text, ContainsSubstring("0.50 m a pixel"));
    CHECK_THAT(text, ContainsSubstring("about 60 original pixels, enlarged to 100."));
    CHECK_THAT(fo::hint(project, 60.0, 100),
               ContainsSubstring("about 120 original pixels, shrunk to 100."));
    for (Label& label : project.images()[0]->labels) label.length_m = 8.0;
    project.images()[0]->labels[0].length_m = 2.0;
    text = fo::hint(project, 30.0, 100);
    CHECK_THAT(text, ContainsSubstring(
                         "Measured labels are about 8.0 m long: a square of 12 m suits "
                         "them, and one comes out at 27 px."));
    CHECK(fo::hint(Project{}, 30.0, 100).empty());
}

TEST_CASE("The detector's card says where it stands, on what it was trained, how it scored",
          "[find_objects]") {
    const fo::DetectorCard none = fo::detector_card(nullptr, true, false);
    CHECK(none.state == fo::DetectorState::Untrained);
    CHECK(none.headline == "Not trained yet");
    CHECK(none.figures.empty());
    const fo::DetectorCard unsaved = fo::detector_card(nullptr, false, false);
    CHECK(unsaved.state == fo::DetectorState::Unsaved);
    CHECK_THAT(unsaved.note, ContainsSubstring("Save the project first"));

    detection::DetectorModel m = fake_model();
    const fo::DetectorCard plain = fo::detector_card(&m, true, false);
    CHECK(plain.state == fo::DetectorState::Trained);
    CHECK(plain.headline == "Trained");
    CHECK(plain.when == "2026-12-09 10:00 UTC");
    CHECK(plain.details ==
          "12 labels from 1 image \xC2\xB7 boat \xC2\xB7 10 m square at 64 px");
    CHECK(plain.note.empty());
    CHECK(plain.figures.empty());
    CHECK(plain.class_names.empty());

    // Classes whose names do not fit a line are counted, their names kept
    // for the line's tooltip.
    detection::DetectorModel many = fake_model();
    many.classes.clear();
    for (int k = 0; k < 9; ++k) many.classes.push_back("class " + std::to_string(k));
    const fo::DetectorCard counted = fo::detector_card(&many, true, false);
    CHECK(counted.details ==
          "12 labels from 1 image \xC2\xB7 9 classes \xC2\xB7 10 m square at 64 px");
    CHECK_THAT(counted.class_names, StartsWith("class 0, class 1, "));
    many.classes = {std::string(19, 'a'), std::string(19, 'b')};     // 40 with the ", "
    CHECK_THAT(fo::detector_card(&many, true, false).details,
               ContainsSubstring(std::string(19, 'a') + ", " + std::string(19, 'b')));

    m.classes = {"boat", "buoy"};
    m.scores = Json{{"detector", {{"labels", 90}, {"hard_negatives", 900},
                                  {"threshold", 0.5}, {"recall", 0.94},
                                  {"precision", 0.68}, {"false_alarms", 0.04},
                                  {"average_precision", 0.93}, {"class_right", 0.56},
                                  {"classes", {{"buoy", {{"labels", 30}, {"recall", 0.9},
                                                         {"precision", 0.5}}},
                                               {"boat", {{"labels", 60}, {"recall", 0.96},
                                                         {"precision", nullptr}}}}}}},
                    {"namer", {{"labels", 90}, {"right", 0.79}}}};
    m.namer.emplace();
    const fo::DetectorCard card = fo::detector_card(&m, true, true);
    CHECK(card.state == fo::DetectorState::OutOfDate);
    CHECK(card.headline == "Out of date");
    CHECK_THAT(card.details, EndsWith("64 px \xC2\xB7 second look"));
    CHECK_THAT(card.note, ContainsSubstring("have changed since"));
    CHECK(card.scored_on ==
          "Test split: 90 labels and 900 hard negatives, proposing at 0.50");
    std::vector<std::string> shown;
    for (const fo::ScoreFigure& f : card.figures) shown.push_back(f.name + " " + f.value);
    CHECK(shown == std::vector<std::string>{"Average precision 0.93", "Found 94%",
                                            "Precision 68%", "False alarms 4%",
                                            "Class right 56%", "Second look 79%"});
    // Per class, in the detector's order; a score the file lacks is "-".
    REQUIRE(card.classes.size() == 2);
    CHECK(card.classes[0].name == "boat");
    CHECK(card.classes[0].labels == "60");
    CHECK(card.classes[0].found == "96%");
    CHECK(card.classes[0].precision == "-");
    CHECK(card.classes[1].name == "buoy");

    // A file's scores missing their figures: shown as "-", never thrown.
    m.scores = Json{{"detector", {{"labels", 4}}}};
    const fo::DetectorCard sparse = fo::detector_card(&m, true, false);
    REQUIRE(sparse.figures.size() == 5);
    CHECK(sparse.figures[0].value == "-");
    CHECK(sparse.scored_on == "Test split: 4 labels and 0 hard negatives");
}

TEST_CASE("The training options in a line, under the buttons that set them",
          "[find_objects]") {
    fo::Fields f;
    CHECK(f.options_text() == "split 70 / 15 / 15 \xC2\xB7 10x negatives \xC2\xB7 batch 64 "
                              "\xC2\xB7 100 epochs \xC2\xB7 mining 1");
    f.epochs = 1;
    CHECK_THAT(f.options_text(), ContainsSubstring("1 epoch \xC2\xB7"));
}

TEST_CASE("A drop-down shows what it is set to", "[find_objects]") {
    fo::Fields f;
    CHECK(f.square_text() == "30 m at 100 px");
    f.metres = 24.5;
    f.pixels = 128;
    CHECK(f.square_text() == "24.5 m at 128 px");

    CHECK(f.look_text() == "8 views");
    f.views = 1;
    CHECK(f.look_text() == "1 view");
    f.second_look = false;
    CHECK(f.look_text() == "Off");
    // Its menu says the views the same way.
    CHECK(std::string(fo::kViewChoices[0].text) == "8 views - any angle (overhead imagery)");
    CHECK(std::string(fo::kViewChoices[2].text) == "1 view - as it is");

    // The classes it learns by name while the names fit, else counted.
    const auto row = [](const char* name, bool teachable, bool ticked) {
        fo::ClassRow r;
        r.name = name;
        r.teachable = teachable;
        r.ticked = ticked;
        return r;
    };
    CHECK(fo::classes_text({}) == "None yet");
    CHECK(fo::classes_text({row("buoy", false, false)}) == "None yet");
    CHECK(fo::classes_text({row("boat", true, false), row("buoy", true, false)}) == "None");
    const std::vector<fo::ClassRow> two = {row("boat", true, true), row("buoy", true, true),
                                           row("wreck", true, false),
                                           row("pier", false, false)};
    CHECK(fo::classes_text(two) == "boat, buoy");
    CHECK(fo::classes_text(two, false) == "2 of 3");
    CHECK(fo::classes_text({row("container ship", true, true),
                            row("fishing boat", true, true), row("buoy", true, true),
                            row("wreck", true, false)}) == "3 of 4");
    const std::string fits(fo::kClassesFit, 'a');
    CHECK(fo::classes_text({row(fits.c_str(), true, true)}) == fits);
    CHECK(fo::classes_text({row((fits + "a").c_str(), true, true)}) == "1 of 1");
    // Letters are counted, not bytes: 24 of two bytes each still fit.
    std::string accented;
    for (std::size_t k = 0; k < fo::kClassesFit; ++k) accented += "\xC3\xA9";
    CHECK(fo::classes_text({row(accented.c_str(), true, true)}) == accented);
}

TEST_CASE("The line under Train says the file and the options, or what is wrong",
          "[find_objects]") {
    const fo::Fields f;
    fo::SetTexts set;
    CHECK(fo::train_line(set, f) == f.options_text());      // unsaved: no file to name
    set.name = "harbour.training-30m-100px.h5 (default)";
    set.label = "Not made yet: Train or Update cuts the snippets into it.";
    CHECK(fo::train_line(set, f) ==
          "harbour.training-30m-100px.h5 (default) \xC2\xB7 " + f.options_text());
    set.name = "elsewhere.h5";
    set.label = "It holds 24 m squares at 128 px, not the square set above: set the "
                "square back, or choose another file.";
    set.problem = true;
    CHECK(fo::train_line(set, f) == "elsewhere.h5 \xC2\xB7 " + set.label);
}

TEST_CASE("The labels have changed since the detector was trained", "[find_objects]") {
    Project project = harbour(work_dir("changed"));
    const detection::Settings s;
    const detection::Notes notes;
    const std::vector<std::string> classes = detection::taught_classes(project, s);
    const view::detection::Facts facts =
        view::detection::project_facts(project, s.spec(), notes);
    const detection::DetectorModel m =
        fake_model(detection::training_signature(facts, s, classes));
    CHECK_FALSE(fo::labels_changed(m, project, s, notes));
    project.add_label("boat", 300.0, 300.0, std::nullopt, std::nullopt, "labelled",
                      "survey", project.images()[0]->path);
    CHECK(fo::labels_changed(m, project, s, notes));
    project.images()[0]->labels.pop_back();
    detection::Settings other = s;
    other.epochs = 40;
    CHECK(fo::labels_changed(m, project, other, notes));
}

TEST_CASE("A training is refused, saying why, when there is nothing to learn from",
          "[find_objects]") {
    const std::filesystem::path folder = work_dir("gather");
    const detection::Settings s;
    const std::string set_path = to_utf8(folder / "set.h5");
    CHECK(fo::gather(Project{}, s, {}, set_path).refusal == "Nothing is labelled.");

    Project bare;
    bare.add_label("boat", 5.0, 5.0, std::nullopt, std::nullopt, "plain", "g",
                   to_utf8(folder / "plain.tif"));
    CHECK_THAT(fo::gather(bare, s, {}, set_path).refusal,
               ContainsSubstring("No labelled image has georeferencing"));

    const Project project = harbour(folder);
    make_set(set_path, 24.0, 128);
    CHECK(fo::gather(project, s, {}, set_path).refusal ==
          "set.h5 holds 24 m squares at 128 px: set the square back, or choose another "
          "training set (Default makes one for this square).");
    const fo::Gather g = fo::gather(project, s, {}, to_utf8(folder / "new.h5"));
    REQUIRE(g.gathered);
    CHECK(g.gathered->classes == std::vector<std::string>{"boat"});
    CHECK(g.gathered->facts.images.size() == 1);
}

TEST_CASE("The words of the work", "[find_objects]") {
    view::detection::Applied applied;
    applied.added = {{"label", 15}, {"background", 150}};
    CHECK(fo::training_text(3, 0) == "Training on 3 images...");
    CHECK(fo::training_text(1, 0) == "Training on 1 image...");
    CHECK(fo::training_text(3, 2) == "Training on 3 images; 2 without georeferencing left out...");
    CHECK(fo::trained_text(3.0, "harbour.detector.h5", applied, 12) ==
          "Trained in 3 s and kept as harbour.detector.h5. Added 15 labels, 150 "
          "background; 12 of its mistakes added.");
    CHECK(fo::trained_text(2.5, "d.h5", {}, 0) ==
          "Trained in 2 s and kept as d.h5. The training set was up to date.");
    CHECK(fo::updated_text(2.0, applied) ==
          "Training set updated in 2 s. Added 15 labels, 150 background.");
    const std::filesystem::path folder = work_dir("words");
    CHECK(fo::weights_path(to_utf8(folder / "harbour.geolabel"), 10.0, 64) ==
          to_utf8(folder / "harbour-10m-64px.h5"));
    CHECK(fo::weights_path(to_utf8(folder / "harbour.geolabel"), 24.5, 128) ==
          to_utf8(folder / "harbour-24.5m-128px.h5"));
    detection::DetectorModel m = fake_model();
    m.classes = {"boat", "buoy"};
    m.metres = 24.0;
    m.pixels = 128;
    CHECK(fo::loaded_weights_text("boats.h5", m, "harbour.detector.h5") ==
          "Loaded the weights in boats.h5 (boat, buoy; 24 m at 128 px) and kept them as "
          "harbour.detector.h5.");
    CHECK(fo::nothing_to_look_at("in survey/pass 1", 0) ==
          "Nothing to look at in survey/pass 1: every image is fully labelled, a hard "
          "negative source.");
    CHECK_THAT(fo::nothing_to_look_at("in survey/pass 1", 1),
               ContainsSubstring("source, or without georeferencing."));
    CHECK(fo::looking_at(1, "in survey/pass 1") ==
          "Looking at 1 image in survey/pass 1...");
    CHECK(fo::looking_at(2, "in survey/pass 1") ==
          "Looking at 2 images in survey/pass 1...");

    detection::ScanResult result;
    result.records.resize(2);
    result.covered = {"a", "b"};
    result.seconds = 1.0;
    detection::Written written;
    CHECK(fo::ran_text(result, written, 0) == "2 proposals on 2 images (1 s).");
    written.kept = 3;
    written.set_aside = "harbour.detections.unreadable.json";
    CHECK(fo::ran_text(result, written, 1) ==
          "2 proposals on 2 images (1 s); the file keeps 3 answered before and 0 on other "
          "images; the file there could not be read, so it was kept as "
          "harbour.detections.unreadable.json; 1 without georeferencing left out.");

    CHECK(fo::failed_text(fo::Job::Train, "Stopped.") == "Training: Stopped.");
    CHECK(fo::failed_text(fo::Job::Scan, "x") == "The run: x");
    CHECK(fo::failed_text(fo::Job::Load, "x") == "Reading the detector: x");
    CHECK(fo::failed_text(fo::Job::Update, "x") == "Updating the training set: x");
    CHECK(fo::failed_text(fo::Job::Weights, "x") == "Loading the weights: x");
    CHECK(fo::failed_text(fo::Job::None, "x") == "x");

    const Json meta = fo::run_meta(m, 0.6);
    CHECK(meta["detector"]["classes"] == Json{"boat", "buoy"});
    CHECK(meta["detector"]["metres"] == 24.0);
    CHECK(meta["detector"]["pixels"] == 128);
    CHECK(meta["detector"]["trained_at"] == "2026-12-09T10:00:00Z");
    CHECK(meta["detector"]["threshold"] == 0.6);
}

// -- the group to look in (2026-12-11, Ryan: "a drop down that shows the tree
//    level groups and the user selects one there") -------------------------------

namespace {

using view::Tree;

// harbour holds two passes - one of them with a night of no images - and
// an image of its own; river one image; an image in no group; and a plain
// picture under the root of its own.
struct Filed {
    Tree tree;
    view::Scene scene;
    Project project;
    std::vector<view::LayerId> ids;

    view::LayerId add(const std::string& name, const std::string& group, bool nongeo = false,
                      bool in_project = true) {
        const std::string path = "D:/t/" + name + ".tif";
        FileHeader header;
        header.width = header.height = 400;
        const view::LayerId id = scene.add(path, name, group, header, false).id;
        tree.add_layer(id, name, group, nongeo);
        if (in_project) project.add_image(path, name, group, 400, 400);
        ids.push_back(id);
        return id;
    }

    Filed() {
        add("own", "harbour");
        add("one", "harbour/pass 1");
        add("two", "harbour/pass 1");
        add("three", "harbour/pass 2");
        tree.ensure_group("harbour/pass 2/night");
        add("four", "river");
        add("loose", "");
        add("photo", "photos", true);
    }

    std::vector<std::string> names(const std::vector<const ImageEntry*>& images) const {
        std::vector<std::string> out;
        for (const ImageEntry* image : images) out.push_back(image->name);
        return out;
    }
};

std::vector<std::string> said(const std::vector<Tree::GroupRow>& rows) {
    std::vector<std::string> out;
    for (const Tree::GroupRow& row : rows) {
        out.push_back(std::to_string(row.depth) + " " + row.path + " [" + row.name + "] " +
                      std::to_string(row.layers));
    }
    return out;
}

}  // namespace

TEST_CASE("The tree tells of its groups, top to bottom", "[find_objects][tree]") {
    Filed f;
    CHECK(said(f.tree.group_rows()) ==
          std::vector<std::string>{
              "0 harbour [harbour] 4",
              "1 harbour/pass 1 [pass 1] 2",
              "1 harbour/pass 2 [pass 2] 1",
              "2 harbour/pass 2/night [night] 0",
              "0 river [river] 1",
              "0 Non-Georeferenced [Non-Georeferenced] 1",
              "1 Non-Georeferenced/photos [photos] 1",
          });
    CHECK(Tree().group_rows().empty());

    // A group by its path, and the path of a group.
    for (const Tree::GroupRow& row : f.tree.group_rows()) {
        const view::TreeNode* node = f.tree.group_at(row.path);
        REQUIRE(node != nullptr);
        CHECK(node->name == row.name);
        CHECK(f.tree.tree_path(node) == row.path);
    }
    for (const char* missing : {"", "pass 1", "harbour/", "harbour/pass", "harb", "night",
                                "harbour/pass 1/one"}) {
        CAPTURE(missing);
        CHECK(f.tree.group_at(missing) == nullptr);
    }
    CHECK(f.tree.tree_path(nullptr).empty());
    CHECK(f.tree.tree_path(&f.tree.root()).empty());
    CHECK(f.tree.tree_path(f.tree.node_of(f.ids[0])).empty());      // an image: no group

    // A name with a stroke of its own: the path is matched whole.
    view::TreeNode* odd = f.tree.add_group("2026/12");
    f.tree.add_group("night", odd);
    CHECK(f.tree.group_at("2026/12") == odd);
    CHECK(f.tree.group_at("2026/12/night") == odd->children.front().get());
    CHECK(f.tree.group_at("2026") == nullptr);
    CHECK(f.tree.group_at("12") == nullptr);
    CHECK(f.tree.tree_path(odd->children.front().get()) == "2026/12/night");
}

TEST_CASE("The Group drop-down says the group chosen", "[find_objects]") {
    CHECK(fo::group_text(nullptr) == "Choose a group");
    const auto text = [](const std::string& path, const std::string& name, int depth) {
        const Tree::GroupRow row{path, name, depth, 1};
        return fo::group_text(&row);
    };
    CHECK(text("harbour/pass 1", "pass 1", 1) == "harbour/pass 1");
    const std::string fits(fo::kGroupFit, 'a');
    CHECK(text(fits, fits, 0) == fits);
    // A path too long for it: the group's name, after dots for the groups
    // it is in.
    CHECK(text("survey of the outer harbour/pass 1", "pass 1", 1) == "\xE2\x80\xA6/pass 1");
    // A name too long by itself: its start and its end.
    const std::string name = "S2B_MSIL1C_20240101T101010_N0510_R022_T32TQM";
    CHECK(text(name, name, 0) == "S2B_MSIL1C_202\xE2\x80\xA6" "0_R022_T32TQM");
    CHECK(text("survey/" + name, name, 1) ==
          "\xE2\x80\xA6/S2B_MSIL1C_2\xE2\x80\xA6" "0_R022_T32TQM");
    // Letters, not bytes: 28 two-byte letters fit, 29 are cut to 28.
    std::string accented;
    for (std::size_t i = 0; i < fo::kGroupFit; ++i) accented += "\xC3\xA9";
    CHECK(text(accented, accented, 0) == accented);
    accented += "\xC3\xA9";
    const std::string cut = text(accented, accented, 0);
    CHECK(cut.size() == (fo::kGroupFit - 1) * 2 + 3);
    CHECK_THAT(cut, ContainsSubstring("\xC3\xA9\xE2\x80\xA6\xC3\xA9"));
    // A path of 28 letters in more bytes than that is said whole.
    std::string above, below;
    for (int i = 0; i < 13; ++i) above += "\xC3\xA9";
    for (int i = 0; i < 14; ++i) below += "\xC3\xA8";
    CHECK(text(above + "/" + below, below, 1) == above + "/" + below);

    CHECK(fo::images_text(0) == "no images");
    CHECK(fo::images_text(1) == "1 image");
    CHECK(fo::images_text(12) == "12 images");
    CHECK(std::string(fo::kChooseGroup) == "Choose the group to look in first.");
    CHECK(fo::group_gone_text("harbour/pass 1") ==
          "harbour/pass 1 is no longer in the Layers panel: choose another group.");
    CHECK(fo::group_empty_text("river") == "river has no images.");
    CHECK(fo::looking_at(1, "in harbour/pass 2") == "Looking at 1 image in harbour/pass 2...");
}

TEST_CASE("The Group drop-down opens at the group selected in the Layers panel",
          "[find_objects]") {
    Filed f;
    // None selected, several to choose from: none.
    CHECK_FALSE(fo::start_group(f.tree));
    f.tree.select_only(f.tree.group_at("harbour/pass 1"));
    std::optional<Tree::GroupRow> row = fo::start_group(f.tree);
    REQUIRE(row);
    CHECK(row->path == "harbour/pass 1");
    CHECK(row->name == "pass 1");
    CHECK(row->depth == 1);
    CHECK(row->layers == 2);
    // An image selected stands for its group; one in no group for none.
    f.tree.select_only(f.tree.node_of(f.ids[4]));
    REQUIRE(fo::start_group(f.tree));
    CHECK(fo::start_group(f.tree)->path == "river");
    f.tree.select_only(f.tree.node_of(f.ids[5]));
    CHECK_FALSE(fo::start_group(f.tree));
    // A selected group with no images is no start.
    f.tree.select_only(f.tree.group_at("harbour/pass 2/night"));
    CHECK_FALSE(fo::start_group(f.tree));

    // The tree's only group with images needs no choosing.
    Tree one;
    one.add_layer(1, "a", "harbour");
    one.ensure_group("harbour/night");
    REQUIRE(fo::start_group(one));
    CHECK(fo::start_group(one)->path == "harbour");
    CHECK_FALSE(fo::start_group(Tree()));
}

TEST_CASE("A chosen group is checked against the tree as it is now", "[find_objects]") {
    Filed f;
    std::optional<Tree::GroupRow> row = fo::group_row(f.tree, "harbour");
    REQUIRE(row);
    CHECK(row->layers == 4);
    CHECK_FALSE(fo::group_row(f.tree, "lake"));
    CHECK_FALSE(fo::group_row(f.tree, ""));
    CHECK_FALSE(fo::group_row(f.tree, "harbour/pass 2/night"));     // no images: not to be chosen
    // An image taken out: the group has the images it has now; its last
    // taken out, it is chosen no more.
    f.tree.remove(f.tree.node_of(f.ids[1]));
    CHECK(fo::group_row(f.tree, "harbour")->layers == 3);
    CHECK(fo::group_row(f.tree, "harbour/pass 1")->layers == 1);
    f.tree.remove(f.tree.group_at("river"));
    CHECK_FALSE(fo::group_row(f.tree, "river"));
}

TEST_CASE("A group's images are its own and its groups'", "[find_objects]") {
    Filed f;
    const auto images = [&](const char* path) {
        return f.names(fo::group_images(f.tree, f.scene, f.project, f.tree.group_at(path)));
    };
    CHECK(images("harbour") == std::vector<std::string>{"own", "one", "two", "three"});
    CHECK(images("harbour/pass 1") == std::vector<std::string>{"one", "two"});
    CHECK(images("harbour/pass 2") == std::vector<std::string>{"three"});
    CHECK(images("harbour/pass 2/night").empty());
    CHECK(images("river") == std::vector<std::string>{"four"});
    CHECK(images("Non-Georeferenced") == std::vector<std::string>{"photo"});
    // No group, or an image's row: none.
    CHECK(fo::group_images(f.tree, f.scene, f.project, nullptr).empty());
    CHECK(fo::group_images(f.tree, f.scene, f.project, f.tree.node_of(f.ids[0])).empty());
    // An image on the map that the project does not hold is not one of them.
    f.add("stray", "river", false, false);
    CHECK(f.tree.group_rows()[4].layers == 2);
    CHECK(images("river") == std::vector<std::string>{"four"});
}
