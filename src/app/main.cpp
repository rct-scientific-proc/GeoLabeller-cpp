// GeoLabeller Slim: the C++ GeoLabeller. See README.md.
//
//   GeoLabeller.exe [project.geolabel | image.tif]
//                                               open the window
//   GeoLabeller.exe --probe image.tif           print the header as JSON
//   GeoLabeller.exe --version
//   GeoLabeller.exe [file] --screenshot out.png [--do "step;step"]
//                   [--size 1600x900]           draw, run the steps, save
//                   [--viewports]               the window, exit (with
//                                               --viewports, windows of
//                                               their own as in a normal run)
//   GeoLabeller.exe --about                     start with Help > About open
//   GeoLabeller.exe --resave in.geolabel out.geolabel
//                                               load a project and save it:
//                                               how the reading and writing
//                                               are checked against Python
//   GeoLabeller.exe --detect-check project.geolabel [options]
//                                               train Find Objects' detector,
//                                               scan the unlabelled images and
//                                               score them (app/detect_check.h)
//   GeoLabeller.exe --learn-check               load the network Model Review
//                                               learns on, run it on a few
//                                               chips, print what it took
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

#include <nlohmann/json.hpp>

#include "app/detect_check.h"
#include "app/app.h"
#include "core/paths.h"
#include "core/project_io.h"
#include "core/version.h"
#include "learn/backbone.h"
#include "raster/gdal_env.h"
#include "raster/image_header.h"

namespace {

using geolabeller::raster::ImageHeader;

// A windowed program has no console of its own. Started from one, write to
// it - unless the output is already going to a file or a pipe.
void use_parent_console() {
#ifdef _WIN32
    const HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    const bool redirected = out != nullptr && out != INVALID_HANDLE_VALUE &&
                            GetFileType(out) != FILE_TYPE_UNKNOWN;
    if (!redirected && AttachConsole(ATTACH_PARENT_PROCESS)) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
#endif
    // Elsewhere a program started from a terminal already writes to it.
}

nlohmann::ordered_json header_json(const ImageHeader& h) {
    nlohmann::ordered_json j;
    j["path"] = h.path;
    j["width"] = h.width;
    j["height"] = h.height;
    j["bands"] = h.bands;
    j["dtype"] = h.dtype;
    j["block"] = {h.block_width, h.block_height};
    j["compression"] = h.compression;
    j["nodata"] = h.nodata ? nlohmann::ordered_json(*h.nodata)
                           : nlohmann::ordered_json(nullptr);
    j["colour_table"] = h.has_colour_table;
    j["overviews"] = nlohmann::ordered_json::array();
    for (const auto& [w, hgt] : h.overviews) j["overviews"].push_back({w, hgt});
    j["georeferenced"] = h.georeferenced;
    j["affine"] = h.affine;
    j["crs_name"] = h.crs_name;
    j["epsg"] = h.epsg ? nlohmann::ordered_json(*h.epsg)
                       : nlohmann::ordered_json(nullptr);
    j["crs_wkt"] = h.crs_wkt;
    // (lon, lat) of the image's four corners and its middle.
    const double w = h.width;
    const double hgt = h.height;
    const std::pair<const char*, std::pair<double, double>> places[] = {
        {"top_left", {0, 0}},       {"top_right", {w, 0}},
        {"bottom_right", {w, hgt}}, {"bottom_left", {0, hgt}},
        {"middle", {w / 2, hgt / 2}}};
    for (const auto& [name, pixel] : places) {
        if (const auto ground = geolabeller::raster::pixel_to_lonlat(
                h, pixel.first, pixel.second)) {
            j["lonlat"][name] = *ground;
        }
    }
    return j;
}

int probe(const std::string& path) {
    std::string error;
    const auto header = geolabeller::raster::read_header(path, &error);
    nlohmann::ordered_json j;
    if (header) {
        j = header_json(*header);
    } else {
        j["path"] = path;
        j["error"] = error;
    }
    const auto versions = geolabeller::raster::versions();
    j["gdal"] = versions.gdal;
    j["proj"] = versions.proj;
    j["gdal_formats"] = versions.drivers;
    std::printf("%s\n", j.dump(2).c_str());
    return header ? 0 : 1;
}

int resave(const std::string& from, const std::string& to) {
    try {
        const geolabeller::Project project =
            geolabeller::load_project(geolabeller::from_utf8(from));
        geolabeller::save_project(project, geolabeller::from_utf8(to));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Failed to open project: %s\n", error.what());
        return 1;
    }
    return 0;
}

// Loads models/resnet18_trunk.onnx beside the executable and runs it on
// a batch of made-up chips: that an installed copy can learn, and how fast.
int learn_check() {
    namespace learn = geolabeller::learn;
    using Clock = std::chrono::steady_clock;
    const auto ms = [](Clock::duration d) {
        return std::chrono::duration<double, std::milli>(d).count();
    };
    nlohmann::ordered_json j;
    j["model"] = geolabeller::to_utf8(learn::default_model_path());
    j["onnxruntime"] = learn::runtime_version();
    std::string error;
    const auto loading = Clock::now();
    const auto backbone =
        learn::Backbone::load(learn::default_model_path(), &error);
    if (!backbone) {
        j["error"] = error;
        std::printf("%s\n", j.dump(2).c_str());
        return 1;
    }
    const auto running = Clock::now();
    constexpr size_t kChips = 64;
    std::vector<std::uint8_t> chips(kChips * learn::kChipBytes);
    for (size_t i = 0; i < chips.size(); ++i) {
        chips[i] = static_cast<std::uint8_t>((i * 2654435761u) >> 24);
    }
    try {
        const auto features = backbone->features(chips);
        j["features"] = features ? features->size() / kChips : 0;
    } catch (const std::exception& e) {
        j["error"] = e.what();
        std::printf("%s\n", j.dump(2).c_str());
        return 1;
    }
    const auto done = Clock::now();
    j["load_ms"] = ms(running - loading);
    j["ms_per_chip"] = ms(done - running) / kChips;
    std::printf("%s\n", j.dump(2).c_str());
    return 0;
}

}  // namespace

int main() {
    const std::vector<std::string> args = geolabeller::utf8_args();
    geolabeller::app::Options options;
    std::string probe_path;
    bool want_probe = false;

    for (size_t i = 1; i < args.size(); ++i) {
        const std::string& arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--version") {
            use_parent_console();
            std::printf("%s\n", geolabeller::app_title().c_str());
            return 0;
        } else if (arg == "--probe" && has_value) {
            want_probe = true;
            probe_path = args[++i];
        } else if (arg == "--screenshot" && has_value) {
            options.screenshot_path = args[++i];
        } else if (arg == "--about") {
            options.show_about = true;
        } else if (arg == "--timing") {
            options.timing = true;
        } else if (arg == "--viewports") {
            options.viewports = true;
        } else if (arg == "--do" && has_value) {
            // Steps for a test picture, separated by semicolons.
            // The spaces round a step are not part of it.
            const std::string& steps = args[++i];
            size_t at = 0;
            while (at <= steps.size()) {
                size_t end = steps.find(';', at);
                if (end == std::string::npos) end = steps.size();
                size_t from = at;
                size_t to = end;
                while (from < to && steps[from] == ' ') ++from;
                while (to > from && steps[to - 1] == ' ') --to;
                if (to > from) {
                    options.commands.push_back(steps.substr(from, to - from));
                }
                at = end + 1;
            }
        } else if (arg == "--size" && has_value) {
            const std::string& size = args[++i];
            const size_t by = size.find('x');
            if (by != std::string::npos) {
                options.width = std::max(320, std::atoi(size.c_str()));
                options.height =
                    std::max(240, std::atoi(size.c_str() + by + 1));
            }
        } else if (arg == "--learn-check") {
            use_parent_console();
            return learn_check();
        } else if (arg == "--detect-check") {
            // The rest of the line is the check's.
            geolabeller::raster::init_beside_executable();
            use_parent_console();
            return geolabeller::app::detect_check(
                std::vector<std::string>(args.begin() + static_cast<std::ptrdiff_t>(i) + 1,
                                         args.end()));
        } else if (arg == "--resave" && i + 2 < args.size()) {
            geolabeller::raster::init_beside_executable();
            use_parent_console();
            return resave(args[i + 1], args[i + 2]);
        } else if (!arg.empty() && arg[0] != '-') {
            options.open_path = arg;
        } else {
            use_parent_console();
            std::fprintf(stderr, "Unknown or incomplete option: %s\n",
                         arg.c_str());
            return 64;
        }
    }

    geolabeller::raster::init_beside_executable();
    if (want_probe) {
        use_parent_console();
        return probe(probe_path);
    }
    // A picture of the window that says a file could not be opened would
    // pass for the picture that was wanted.
    std::error_code ignored;
    if (options.screenshot_path && options.open_path &&
        !std::filesystem::exists(geolabeller::from_utf8(*options.open_path),
                                 ignored)) {
        use_parent_console();
        std::fprintf(stderr, "No such file: %s\n", options.open_path->c_str());
        return 66;
    }
    return geolabeller::app::run(options);
}
