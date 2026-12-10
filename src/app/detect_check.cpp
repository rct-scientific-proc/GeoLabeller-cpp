#include "app/detect_check.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>

#include "core/detection_scores.h"
#include "core/detection_settings.h"
#include "core/detections.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/project_io.h"
#include "core/python_json.h"
#include "core/python_text.h"
#include "learn/trunk.h"
#include "raster/detector_file.h"
#include "raster/training_set.h"
#include "view/detection_session.h"
#include "view/detection_update.h"

namespace geolabeller::app {

namespace {

namespace gd = geolabeller::detection;
using Clock = std::chrono::steady_clock;

double seconds_since(Clock::time_point began) {
    return std::chrono::duration<double>(Clock::now() - began).count();
}

std::string stem(const std::string& path) {
    return to_utf8(from_utf8(path).stem());
}

std::string read_text(const std::string& path) {
    std::ifstream in(from_utf8(path), std::ios::binary);
    if (!in) throw std::runtime_error("cannot read " + path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string pad(std::string text, size_t width) {
    if (text.size() < width) text.insert(0, width - text.size(), ' ');
    return text;
}

void show(const std::string& title, const gd::Summary& result,
          const std::vector<std::pair<std::string, double>>& by_class) {
    std::printf("\n%s: %lld objects on %lld images, average precision %s\n", title.c_str(),
                static_cast<long long>(result.objects), static_cast<long long>(result.images),
                fixed(result.average_precision, 3).c_str());
    std::printf("  threshold  proposals  found  recall  precision  false/image  "
                "(on decoys)  class right\n");
    for (const gd::ThresholdRow& row : result.rows) {
        std::printf("  %s  %s  %s  %s  %s  %s  %s  %s\n", pad(fixed(row.threshold, 2), 9).c_str(),
                    pad(std::to_string(row.proposals), 9).c_str(),
                    pad(std::to_string(row.found), 5).c_str(),
                    pad(python_percent(row.recall, 1), 6).c_str(),
                    pad(python_percent(row.precision, 1), 9).c_str(),
                    pad(fixed(row.false_per_image, 2), 11).c_str(),
                    pad(std::to_string(row.false_on_decoys), 11).c_str(),
                    pad(python_percent(row.class_right, 1), 11).c_str());
    }
    if (!by_class.empty()) {
        std::string line = "  recall by class: ";
        for (const auto& [name, recall] : by_class) {
            if (&name != &by_class.front().first) line += ", ";
            line += name + " " + python_percent(recall, 0);
        }
        std::printf("%s\n", line.c_str());
    }
}

}  // namespace

int detect_check(const std::vector<std::string>& args) {
    std::string project_path;
    gd::Settings settings;
    settings.metres = 32.0;
    settings.pixels = 100;
    std::int64_t views = 8;
    std::string set_path;
    std::string truth_path;
    std::string review_path;
    std::string keep_path;
    std::string detector_path;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool more = i + 1 < args.size();
        const auto number = [&]() { return std::stod(args[++i]); };
        if (arg == "--metres" && more) {
            settings.metres = number();
        } else if (arg == "--pixels" && more) {
            settings.pixels = static_cast<int>(number());
        } else if (arg == "--threshold" && more) {
            settings.threshold = number();
        } else if (arg == "--ratio" && more) {
            settings.ratio = number();
        } else if (arg == "--batch" && more) {
            settings.batch = static_cast<std::int64_t>(number());
        } else if (arg == "--epochs" && more) {
            settings.epochs = static_cast<std::int64_t>(number());
        } else if (arg == "--mining" && more) {
            settings.mining = static_cast<std::int64_t>(number());
        } else if (arg == "--seed" && more) {
            settings.seed = static_cast<std::int64_t>(number());
        } else if (arg == "--views" && more) {
            views = static_cast<std::int64_t>(number());
        } else if (arg == "--split" && i + 3 < args.size()) {
            for (int k = 0; k < 3; ++k) settings.split[k] = std::stoll(args[++i]);
        } else if (arg == "--set" && more) {
            set_path = args[++i];
        } else if (arg == "--truth" && more) {
            truth_path = args[++i];
        } else if (arg == "--review" && more) {
            review_path = args[++i];
        } else if (arg == "--keep" && more) {
            keep_path = args[++i];
        } else if (arg == "--detector" && more) {
            detector_path = args[++i];
        } else if (!arg.empty() && arg[0] != '-' && project_path.empty()) {
            project_path = arg;
        } else {
            std::fprintf(stderr, "Unknown or incomplete option: %s\n", arg.c_str());
            return 64;
        }
    }
    if (project_path.empty()) {
        std::fprintf(stderr, "Which project? GeoLabeller.exe --detect-check <project>\n");
        return 64;
    }
    settings.second_look = views > 0;
    settings.views = std::max<std::int64_t>(1, views);

    try {
        const Project project = load_project(from_utf8(project_path));
        const SnippetSpec spec = settings.spec();
        std::vector<std::string> images;
        for (const auto& image : project.images()) images.push_back(image->path);
        const gd::Notes notes = gd::read_notes(gd::proposals_path(project_path), images);
        const view::detection::Facts facts =
            view::detection::project_facts(project, spec, notes);
        if (set_path.empty()) {
            set_path = raster::trainingset::default_path(project_path, spec.metres, spec.pixels);
        }
        std::int64_t labels = 0;
        std::int64_t complete = 0;
        for (const view::detection::ImageFacts& f : facts.images) {
            labels += static_cast<std::int64_t>(f.labels.size());
            complete += f.complete ? 1 : 0;
        }
        std::printf("%zu images to learn from (%lld labels, %lld fully labelled); snippet %s m "
                    "-> %d px; training set %s\n",
                    facts.images.size(), static_cast<long long>(labels),
                    static_cast<long long>(complete), general(spec.metres).c_str(),
                    static_cast<int>(spec.pixels), set_path.c_str());
        std::fflush(stdout);

        std::string error;
        const std::shared_ptr<const learn::Trunk> trunk =
            learn::Trunk::load(learn::default_model_path(), &error);
        if (!trunk) {
            std::fprintf(stderr, "The network: %s\n", error.c_str());
            return 1;
        }
        auto last = Clock::now() - std::chrono::seconds(20);
        const LearnProgress progress = [&last](const std::string& text, std::int64_t done,
                                                std::int64_t total) {
            if (Clock::now() - last > std::chrono::seconds(10)) {
                last = Clock::now();
                std::printf("  %s (%lld/%lld)\n", text.c_str(), static_cast<long long>(done),
                            static_cast<long long>(total));
                std::fflush(stdout);
            }
        };
        gd::DetectorModel model;
        if (!detector_path.empty()) {
            model = raster::detectorfile::load(detector_path);
            gd::check_runnable(model);
            std::string classes;
            for (const std::string& name : model.classes) {
                classes += (classes.empty() ? "" : ", ") + name;
            }
            std::printf("detector %s: %s m -> %lld px, %s; trained %s by %s; second look %s\n",
                        detector_path.c_str(), general(model.metres).c_str(),
                        static_cast<long long>(model.pixels), classes.c_str(),
                        model.trained_at.c_str(), model.creator.c_str(),
                        model.namer ? "yes" : "no");
        } else {
            gd::TrainResult result = gd::train_job(*trunk, facts, gd::class_order(project),
                                                   settings, set_path, "", progress);
            model = std::move(result.model);
            std::string added;
            for (const auto& [kind, n] : result.applied.added) {
                added += (added.empty() ? "" : ", ") + kind + ": " + std::to_string(n);
            }
            std::string mined;
            for (const std::int64_t n : result.mined) {
                mined += (mined.empty() ? "" : ", ") + std::to_string(n);
            }
            std::printf("trained in %s s; the update {%s}, %lld set aside; mined [%s]\n",
                        fixed(result.seconds, 1).c_str(), added.c_str(),
                        static_cast<long long>(result.applied.removed), mined.c_str());
            if (!keep_path.empty()) {
                raster::detectorfile::save(model, keep_path);
                std::printf("kept as %s\n", keep_path.c_str());
            }
        }
        std::printf("head report %s\n", model.report.dump().c_str());
        std::printf("%s\n",
                    gd::scores_summary(model.scores ? *model.scores : Json(nullptr)).c_str());
        if (model.scores && model.scores->is_object() && model.scores->contains("detector") &&
            (*model.scores)["detector"].is_object() &&
            (*model.scores)["detector"].contains("classes")) {
            // "R0.27 P0.22" a class; a value the scores leave null is 0.
            const auto value = [](const Json& c, const char* key) {
                return c.contains(key) && c[key].is_number() ? c[key].get<double>() : 0.0;
            };
            std::string line = "  per class: ";
            bool first = true;
            for (const auto& [name, c] : (*model.scores)["detector"]["classes"].items()) {
                line += (first ? "" : ", ") + name + " R" + fixed(value(c, "recall"), 2) + " P" +
                        fixed(value(c, "precision"), 2);
                first = false;
            }
            std::printf("%s\n", line.c_str());
        }
        std::fflush(stdout);

        std::vector<const ImageEntry*> all;
        for (const auto& image : project.images()) all.push_back(image.get());
        const gd::ScanSources targets = gd::scan_sources(project, all, model.spec(), notes);
        const auto began = Clock::now();
        const double floor =
            truth_path.empty() ? settings.threshold : std::min(0.1, settings.threshold);
        const gd::ScanResult scanned =
            gd::scan_job(*trunk, targets.sources, model, floor, progress);
        const double seconds = seconds_since(began);
        const size_t n = std::max<size_t>(1, targets.sources.size());
        std::printf("scanned %zu images in %s s (%s s each); %s\n", targets.sources.size(),
                    fixed(seconds, 1).c_str(), fixed(seconds / static_cast<double>(n), 2).c_str(),
                    scanned.summary().c_str());
        if (!review_path.empty()) {
            Json chosen = Json::array();
            for (const Json& r : scanned.records) {
                if (r["score"].get<double>() >= settings.threshold) chosen.push_back(r);
            }
            std::ofstream(from_utf8(review_path), std::ios::binary) << chosen.dump(1);
            std::printf("%zu proposals at %s or above -> %s\n", chosen.size(),
                        python_float_repr(settings.threshold).c_str(), review_path.c_str());
        }
        if (!truth_path.empty()) {
            std::set<std::string> names;
            for (const view::detection::Source& s : targets.sources) names.insert(stem(s.path));
            std::vector<gd::Known> known;
            for (const Json& r : python_json_load(read_text(truth_path))) {
                const std::string image = stem(r["image"].get<std::string>());
                if (!names.contains(image)) continue;
                gd::Known k;
                k.image = image;
                k.x = r["x"].get<double>();
                k.y = r["y"].get<double>();
                k.class_name = r["class"].get<std::string>();
                k.radius = r.value("side_px", 0.0) / 2.0;
                k.decoy = r.value("decoy", false);
                known.push_back(std::move(k));
            }
            std::vector<gd::Proposed> found;
            for (const Json& r : scanned.records) {
                found.push_back({stem(r["image"].get<std::string>()), r["x"].get<double>(),
                                 r["y"].get<double>(), r["class"].get<std::string>(),
                                 r["score"].get<double>()});
            }
            const std::vector<gd::MatchRecord> records = gd::match(found, known);
            show("Blind run on " + std::to_string(targets.sources.size()) + " unlabelled images",
                 gd::summary(records, known, static_cast<std::int64_t>(targets.sources.size())),
                 gd::per_class_recall(records, known, settings.threshold));
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Failed: %s\n", error.what());
        return 1;
    }
    return 0;
}

}  // namespace geolabeller::app
