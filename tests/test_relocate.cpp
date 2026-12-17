// Finding a project's images again where the paths changed, against the
// Python app's app/relocate.py (tests/oracle/make_relocate_fixtures.py made
// the fixtures): Python's str.lower(), stored paths of both systems taken
// apart, and scenarios played on a real folder tree.
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/file_header.h"
#include "core/json.h"
#include "core/paths.h"
#include "core/project.h"
#include "core/python_lower.h"
#include "core/relocate.h"
#include "json_compare.h"
#include "scratch.h"
#include "windows_values.h"

using namespace geolabeller;
using namespace geolabeller::testing;

namespace {

const std::string kFixtures = std::string(GEOLABELLER_FIXTURES) + "/relocate/";

std::string utf8(char32_t code) {
    std::string out;
    if (code < 0x80) {
        out += static_cast<char>(code);
    } else if (code < 0x800) {
        out += static_cast<char>(0xC0 | (code >> 6));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else if (code < 0x10000) {
        out += static_cast<char>(0xE0 | (code >> 12));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
    }
    return out;
}

std::optional<std::string> text_or_none(const Json& value) {
    if (value.is_null()) return std::nullopt;
    return value.get<std::string>();
}

using Calls = std::vector<std::pair<size_t, size_t>>;

Calls calls_of(const Json& list) {
    Calls out;
    for (const Json& one : list) {
        out.emplace_back(one[0].get<size_t>(), one[1].get<size_t>());
    }
    return out;
}

using Asked = std::vector<std::pair<std::string, std::string>>;

Asked asked_of(const Json& list) {
    Asked out;
    for (const Json& one : list) {
        out.emplace_back(one[0].get<std::string>(), one[1].get<std::string>());
    }
    return out;
}

// One scenario of disk.json: its folder tree made again under a temporary
// folder, with empty files - what each file holds is answered from the
// fixture, as a HeaderReader.
class Scenario {
public:
    // The folder of this run's trees: its own, so two runs at once do not
    // meet.
    static std::filesystem::path home() {
        return std::filesystem::temp_directory_path() /
               ("geolabeller-tests-relocate-" + run_token());
    }

    Scenario(const Json& written, size_t number) {
        const std::filesystem::path folder = home() / std::to_string(number);
        std::error_code ignored;
        std::filesystem::remove_all(folder, ignored);
        std::filesystem::create_directories(folder);
        // As the system itself spells it: what it gives back for a path
        // made absolute, and for a file found through a junction.
        root_ = std::filesystem::canonical(folder);
        native_ = to_utf8(root_);
        posix_ = native_;
        std::replace(posix_.begin(), posix_.end(), '\\', '/');
        data = placed(written);

        for (const Json& entry : data["tree"]) {
            const std::string relative = entry["path"].get<std::string>();
            const std::filesystem::path path = root_ / from_utf8(relative);
            if (entry.contains("folder")) {
                std::filesystem::create_directories(path);
                continue;
            }
            std::filesystem::create_directories(path.parent_path());
            std::ofstream(path, std::ios::binary).flush();
            std::optional<FileHeader> header;
            if (!entry["header"].is_null()) header = header_of(entry["header"]);
            files_[relative] = header;
        }
        for (const Json& junction : data["junctions"]) {
            const std::filesystem::path link =
                root_ / from_utf8(junction["path"].get<std::string>());
            const std::filesystem::path target =
                root_ / from_utf8(junction["target"].get<std::string>());
#ifdef _WIN32
            const std::wstring command = L"cmd /c mklink /J \"" +
                                         link.wstring() + L"\" \"" +
                                         target.wstring() + L"\" >nul 2>&1";
            junctions_made_ = _wsystem(command.c_str()) == 0 && junctions_made_;
            junctions_.push_back(link);
#else
            (void)link;
            (void)target;
            junctions_made_ = false;
#endif
        }
    }

    ~Scenario() {
        std::error_code ignored;
        for (const auto& link : junctions_) {
            std::filesystem::remove(link, ignored);
        }
        std::filesystem::remove_all(root_, ignored);
    }

    Scenario(const Scenario&) = delete;
    Scenario& operator=(const Scenario&) = delete;

    // The scenario, with the fixture's {root} and {root/} written out.
    Json data;

    std::string name() const { return data["name"].get<std::string>(); }
    // False where this machine would not make the scenario's junctions.
    bool usable() const { return junctions_made_; }

    // What the file at ``candidate`` holds: asked by where the system
    // says the file really is, so another letter case, a relative path
    // and a way in through a junction all reach the same answer.
    HeaderReader reader() const {
        return [this](const std::string& candidate)
                   -> std::optional<FileHeader> {
            std::error_code error;
            const std::filesystem::path real =
                std::filesystem::canonical(from_utf8(candidate), error);
            if (error) return std::nullopt;
            std::string text = to_utf8(real);
            std::replace(text.begin(), text.end(), '\\', '/');
            if (!text.starts_with(posix_ + "/")) return std::nullopt;
            const auto found = files_.find(text.substr(posix_.size() + 1));
            return found == files_.end() ? std::nullopt : found->second;
        };
    }

    // The project the scenario describes, built as the Python script
    // built it.
    Project project() const {
        Project project;
        project.classes = {"vessel"};
        for (const Json& one : data["images"]) {
            const std::string path = one["path"].get<std::string>();
            const std::string name = one["name"].get<std::string>();
            ImageEntry& image =
                project.add_image(path, name, "moved", one["width"].get<int>(),
                                  one["height"].get<int>());
            REQUIRE(image.path == path);
            if (!one["affine"].is_null()) {
                std::array<double, 6> affine{};
                for (size_t i = 0; i < 6; ++i) {
                    affine[i] = one["affine"][i].get<double>();
                }
                image.affine = affine;
            }
            const CrsKey crs = crs_of(one["crs"]);
            image.crs_epsg = crs.epsg;
            image.crs_wkt = crs.wkt;
            for (int i = 0; i < one["labels"].get<int>(); ++i) {
                project.add_label("vessel", 1.0, 1.0, std::nullopt,
                                  std::nullopt, name, "moved", path);
            }
        }
        return project;
    }

    // With the working folder at the root for as long as the returned
    // guard lives, when the scenario asks for that.
    struct WorkingFolder {
        std::filesystem::path before;
        ~WorkingFolder() {
            std::error_code ignored;
            if (!before.empty()) std::filesystem::current_path(before, ignored);
        }
    };
    WorkingFolder at_home() const {
        WorkingFolder guard;
        if (data["cwd"].get<bool>()) {
            guard.before = std::filesystem::current_path();
            std::filesystem::current_path(root_);
        }
        return guard;
    }

private:
    static CrsKey crs_of(const Json& value) {
        CrsKey key;
        if (value.is_null()) return key;
        if (value.contains("epsg")) {
            key.epsg = value["epsg"].get<int>();
        } else {
            key.wkt = value["wkt"].get<std::string>();
        }
        return key;
    }

    static FileHeader header_of(const Json& value) {
        FileHeader header;
        header.width = value["width"].get<int>();
        header.height = value["height"].get<int>();
        if (!value["affine"].is_null()) {
            std::array<double, 6> affine{};
            for (size_t i = 0; i < 6; ++i) {
                affine[i] = value["affine"][i].get<double>();
            }
            header.affine = affine;
        }
        header.crs = crs_of(value["crs"]);
        return header;
    }

    Json placed(const Json& value) const {
        if (value.is_string()) {
            std::string text = value.get<std::string>();
            const auto swap = [&text](const std::string& mark,
                                      const std::string& with) {
                for (size_t at = text.find(mark); at != std::string::npos;
                     at = text.find(mark, at + with.size())) {
                    text.replace(at, mark.size(), with);
                }
            };
            swap("{root}", native_);
            swap("{root/}", posix_);
            return text;
        }
        if (value.is_array()) {
            Json out = Json::array();
            for (const Json& item : value) out.push_back(placed(item));
            return out;
        }
        if (value.is_object()) {
            Json out = Json::object();
            for (const auto& item : value.items()) {
                out[item.key()] = placed(item.value());
            }
            return out;
        }
        return value;
    }

    std::filesystem::path root_;
    std::string native_;        // the root with backslashes
    std::string posix_;         // and with forward slashes
    std::map<std::string, std::optional<FileHeader>> files_;
    std::vector<std::filesystem::path> junctions_;
    bool junctions_made_ = true;
};

// Every scenario, its tree on disk: made once for the run (nothing here
// changes a tree) and taken away when the program ends.
const std::vector<std::unique_ptr<Scenario>>& scenarios() {
    struct Trees {
        std::vector<std::unique_ptr<Scenario>> made;
        Trees() {
            const Json written = read_json(kFixtures + "disk.json");
            size_t number = 0;
            for (const Json& one : written["scenarios"]) {
                made.push_back(std::make_unique<Scenario>(one, number++));
            }
        }
        ~Trees() {
            made.clear();
            std::error_code ignored;
            std::filesystem::remove(Scenario::home(), ignored);
        }
    };
    static const Trees all;
    return all.made;
}

// The scenarios that hold ``key``, skipping (with a word) any whose tree
// this machine could not make.
std::vector<const Scenario*> scenarios_with(const char* key) {
    std::vector<const Scenario*> out;
    for (const auto& scenario : scenarios()) {
        if (!scenario->data.contains(key)) continue;
        if (!scenario->usable()) {
            WARN("left out, no junction could be made: " << scenario->name());
            continue;
        }
        out.push_back(scenario.get());
    }
    return out;
}

// The project's missing images, as the windows are handed them.
std::vector<const ImageEntry*> missing_of(const Project& project) {
    std::vector<const ImageEntry*> images;
    for (const std::string& path : missing_images(project)) {
        images.push_back(project.image(path));
    }
    return images;
}

Json as_json(const Resolution& resolution) {
    Json out = Json::object();
    out["old"] = resolution.old_path;
    out["status"] = status_name(resolution.status);
    out["new"] = resolution.new_path ? Json(*resolution.new_path) : Json();
    out["note"] = resolution.note;
    return out;
}

Json as_json(const std::vector<Resolution>& results) {
    Json out = Json::array();
    for (const Resolution& one : results) out.push_back(as_json(one));
    return out;
}

// The rows of the Locate Missing Images list: name, recorded path, result
// and the result's tooltip.
Json located_rows(const std::vector<const ImageEntry*>& images,
                  const std::vector<Resolution>* results) {
    Json rows = Json::array();
    for (size_t i = 0; i < images.size(); ++i) {
        Json row = Json::array();
        row.push_back(parse_path(images[i]->path).name());
        row.push_back(images[i]->path);
        row.push_back(results ? result_text((*results)[i]) : "missing");
        row.push_back(results ? result_tooltip((*results)[i]) : "");
        rows.push_back(std::move(row));
    }
    return rows;
}

size_t found_among(const std::vector<Resolution>& results) {
    return static_cast<size_t>(
        std::count_if(results.begin(), results.end(), [](const Resolution& r) {
            return r.status == ResolutionStatus::Found;
        }));
}

// A verifier that writes down what it is asked before it answers.
CandidateVerifier recording(const Scenario& scenario, Asked& asked) {
    return [verify = header_verifier(scenario.reader()), &asked](
               const std::string& candidate, const ImageEntry& image) {
        asked.emplace_back(candidate, image.path);
        return verify(candidate, image);
    };
}

}  // namespace

// -- Python's str.lower() ----------------------------------------------------

TEST_CASE("Every code point is lower-cased as Python lower-cases it",
          "[relocate][lower]") {
    const Json fixture = read_json(kFixtures + "lowercase.json");
    std::map<char32_t, std::string> changed;
    for (const Json& one : fixture["changed"]) {
        changed[one[0].get<char32_t>()] = one[1].get<std::string>();
    }
    REQUIRE(changed.size() >= 1400);
    const auto in_ranges = [&fixture](const char* key) {
        std::vector<bool> member(0x110000, false);
        for (const Json& range : fixture[key]) {
            for (char32_t code = range[0].get<char32_t>();
                 code <= range[1].get<char32_t>(); ++code) {
                member[code] = true;
            }
        }
        return member;
    };
    // Cased (and not case-ignorable), and case-ignorable: what decides
    // whether a capital sigma is the last letter of a word.
    const std::vector<bool> cased = in_ranges("cased");
    const std::vector<bool> ignorable = in_ranges("ignorable");

    const std::string sigma = utf8(0x3A3);
    const std::string small = utf8(0x3C3);
    const std::string final_sigma = utf8(0x3C2);
    int wrong = 0;
    for (char32_t code = 0; code < 0x110000; ++code) {
        if (code >= 0xD800 && code <= 0xDFFF) continue;
        const std::string one = utf8(code);
        const auto found = changed.find(code);
        const std::string lower = found == changed.end() ? one : found->second;
        bool same = python_lower(one) == lower;
        if (code != 0x3A3) {
            // After a letter a sigma ends the word; before one it does
            // not; and what is looked through does not count either way.
            same = same &&
                   python_lower(one + sigma) ==
                       lower + (cased[code] ? final_sigma : small) &&
                   python_lower("A" + sigma + one) ==
                       "a" + (cased[code] ? small : final_sigma) + lower &&
                   python_lower("A" + sigma + one + "A") ==
                       "a" + (cased[code] || ignorable[code] ? small
                                                             : final_sigma) +
                           lower + "a";
        }
        if (!same) {
            ++wrong;
            CAPTURE(static_cast<unsigned>(code));
            CHECK(same);
        }
    }
    CHECK(wrong == 0);

    REQUIRE(fixture["samples"].size() >= 40);
    for (const Json& sample : fixture["samples"]) {
        CAPTURE(sample[0].get<std::string>());
        CHECK(python_lower(sample[0].get<std::string>()) ==
              sample[1].get<std::string>());
    }
}

TEST_CASE("Bytes that are not UTF-8 pass through lower-casing unchanged",
          "[relocate][lower]") {
    // A file name written in another encoding still compares equal to
    // itself, and its ASCII letters are lower-cased round it.
    CHECK(python_lower("A\xff" "B") == "a\xff" "b");
    CHECK(python_lower("\xc3") == "\xc3");                  // cut short
    CHECK(python_lower("\xc3\x89T\xc3") == "\xc3\xa9t\xc3");
    CHECK(python_lower("\xc0\x80Z") == "\xc0\x80z");        // overlong
    CHECK(python_lower("\xed\xa0\x80Z") == "\xed\xa0\x80z");    // a surrogate
    CHECK(python_lower("\xf4\x90\x80\x80Z") == "\xf4\x90\x80\x80z");
    CHECK(python_lower(std::string("A\0B", 3)) == std::string("a\0b", 3));
}

// -- stored paths ------------------------------------------------------------

TEST_CASE("A stored path is taken apart as Python's pathlib takes it apart",
          "[relocate][paths]") {
    const Json fixture = read_json(kFixtures + "paths.json");
    const Json& parsed = fixture["parsed"];
    REQUIRE(parsed.size() >= 200);
    int windows = 0;
    for (const Json& one : parsed) {
        const std::string path = one["path"].get<std::string>();
        CAPTURE(path);
        const ParsedPath mine = parse_path(path);
        CHECK(mine.windows == one["windows"].get<bool>());
        CHECK(mine.drive == one["drive"].get<std::string>());
        CHECK(mine.root == one["root"].get<std::string>());
        CHECK(mine.parts() == one["parts"].get<std::vector<std::string>>());
        CHECK(mine.name() == one["name"].get<std::string>());
        if (mine.windows) ++windows;
    }
    CHECK(windows >= 80);
    CHECK(static_cast<int>(parsed.size()) - windows >= 60);

    REQUIRE(fixture["keys"].size() >= 100);
    for (const Json& key : fixture["keys"]) {
        CAPTURE(key[0].get<std::string>());
        CHECK(part_key(key[0].get<std::string>()) == key[1].get<std::string>());
    }
}

TEST_CASE("Two paths share the tail, and give the rule, the Python app finds",
          "[relocate][paths]") {
    WINDOWS_PATHS();
    const Json fixture = read_json(kFixtures + "paths.json");
    std::vector<std::string> paths;
    for (const Json& one : fixture["parsed"]) {
        paths.push_back(one["path"].get<std::string>());
    }
    // Every pair of the paths written by hand, and a sample of the rest:
    // the fixture lists the pairs that share a tail; the others share
    // none, and have no rule.
    std::set<std::pair<size_t, size_t>> tried;
    const size_t by_hand = fixture["by_hand"][0].get<size_t>();
    for (size_t i = 0; i < by_hand; ++i) {
        for (size_t j = 0; j < by_hand; ++j) tried.emplace(i, j);
    }
    for (const Json& pair : fixture["sampled"]) {
        tried.emplace(pair[0].get<size_t>(), pair[1].get<size_t>());
    }
    std::map<std::pair<size_t, size_t>, const Json*> sharing;
    for (const Json& pair : fixture["pairs"]) {
        sharing[{pair[0].get<size_t>(), pair[1].get<size_t>()}] = &pair;
    }
    REQUIRE(tried.size() >= 10000);
    REQUIRE(sharing.size() >= 2000);
    for (const auto& [i, j] : tried) {
        CAPTURE(paths[i], paths[j]);
        const int shared = tail_overlap(paths[i], paths[j]);
        const std::optional<PrefixRule> rule =
            infer_prefix_rule(paths[i], paths[j]);
        const auto listed = sharing.find({i, j});
        if (listed == sharing.end()) {
            CHECK(shared == 0);
            CHECK_FALSE(rule);
            continue;
        }
        const Json& expected = *listed->second;
        CHECK(shared == expected[2].get<int>());
        REQUIRE(rule);
        CHECK(rule->old_prefix == expected[3].get<std::string>());
        CHECK(rule->new_prefix == expected[4].get<std::string>());
    }
}

TEST_CASE("One file is not given to two images, however its path is spelled",
          "[relocate][paths]") {
    WINDOWS_PATHS();
    // An index written by hand, and a verifier that goes by a table: each
    // image is one spelling of a file and no other. No real verifier tells
    // two spellings apart; what this pins is which spellings are one file
    // (os.path.normcase, in the Python app), which then cannot be both
    // images.
    const Json fixture = read_json(kFixtures + "paths.json");
    const Json& claims = fixture["claims"];
    REQUIRE(claims.size() >= 50);
    int one_file = 0;
    int two_files = 0;
    for (const Json& one : claims) {
        CAPTURE(one.dump());
        ImageEntry first;
        first.path = one["images"][0].get<std::string>();
        ImageEntry second;
        second.path = one["images"][1].get<std::string>();
        const std::map<std::string, std::string> accepts{
            {first.path, one["accepts"][0].get<std::string>()},
            {second.path, one["accepts"][1].get<std::string>()}};
        BasenameIndex index;
        for (const Json& entry : one["index"]) {
            index[entry[0].get<std::string>()] =
                entry[1].get<std::vector<std::string>>();
        }
        const std::vector<Resolution> results = match_missing(
            {&first, &second}, index,
            [&](const std::string& candidate, const ImageEntry& image) {
                return candidate == accepts.at(image.path);
            });
        CHECK(as_json(results) == one["results"]);
        const bool both =
            one["results"][0]["status"].get<std::string>() == "found" &&
            one["results"][1]["status"].get<std::string>() == "found";
        ++(both ? two_files : one_file);
    }
    CHECK(one_file >= 15);
    CHECK(two_files >= 10);
}

// -- on a folder tree --------------------------------------------------------

TEST_CASE("The scenarios' folder trees are made on this machine",
          "[relocate][disk]") {
    WINDOWS_VALUES("the folder trees hold junctions, which only it "
                   "has.");
    REQUIRE(scenarios().size() >= 10);
    int with_junctions = 0;
    for (const auto& scenario : scenarios()) {
        CAPTURE(scenario->name());
        if (!scenario->data["junctions"].empty()) ++with_junctions;
        CHECK(scenario->usable());
    }
    CHECK(with_junctions >= 1);
}

TEST_CASE("A candidate is the image, or is not, as the Python app judges",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("verify");
    REQUIRE(with.size() >= 4);
    int yes = 0;
    int no = 0;
    for (const Scenario* scenario : with) {
        const Project project = scenario->project();
        const auto files =
            scenario->data["verify_files"].get<std::vector<std::string>>();
        const Json& table = scenario->data["verify"];
        REQUIRE(table.size() == project.image_count());
        for (size_t i = 0; i < table.size(); ++i) {
            const ImageEntry& image = *project.images()[i];
            for (size_t j = 0; j < files.size(); ++j) {
                CAPTURE(scenario->name(), image.path, files[j]);
                const bool expected = table[i][j].get<bool>();
                CHECK(verify_candidate(files[j], image, scenario->reader()) ==
                      expected);
                CHECK(header_verifier(scenario->reader())(files[j], image) ==
                      expected);
                ++(expected ? yes : no);
            }
        }
    }
    CHECK(yes >= 100);
    CHECK(no >= 60);
}

TEST_CASE("The missing images are listed, with the progress reported",
          "[relocate][disk]") {
    const auto with = scenarios_with("missing");
    REQUIRE(with.size() >= 5);
    for (const Scenario* scenario : with) {
        const Project project = scenario->project();
        for (const Json& one : scenario->data["missing"]) {
            const size_t every = one["report_every"].get<size_t>();
            CAPTURE(scenario->name(), every);
            Calls calls;
            const auto paths = missing_images(
                project,
                [&](size_t done, size_t total) {
                    calls.emplace_back(done, total);
                },
                every);
            CHECK(paths == one["paths"].get<std::vector<std::string>>());
            CHECK(calls == calls_of(one["progress"]));
            CHECK(missing_images(project) == paths);
        }
    }
}

TEST_CASE("A path's tail is looked for under a folder", "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("resolve");
    REQUIRE(with.size() >= 4);
    int found = 0;
    int not_found = 0;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["resolve"]) {
            const std::string path = one["path"].get<std::string>();
            const std::string base = one["base"].get<std::string>();
            CAPTURE(scenario->name(), path, base);
            const auto expected = text_or_none(one["found"]);
            CHECK(resolve_against_dir(path, base) == expected);
            ++(expected ? found : not_found);
        }
    }
    CHECK(found >= 60);
    CHECK(not_found >= 60);
}

TEST_CASE("A rule from one located file is applied to the others",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("rules");
    REQUIRE(with.size() >= 4);
    int applied = 0;
    int refused = 0;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["rules"]) {
            std::optional<PrefixRule> rule;
            if (!one["rule"].is_null()) {
                rule = PrefixRule{one["rule"][0].get<std::string>(),
                                  one["rule"][1].get<std::string>()};
            }
            CAPTURE(scenario->name(), one["old"].dump(), one["new"].dump(),
                    one["rule"].dump());
            if (!one["old"].is_null()) {
                CHECK(infer_prefix_rule(one["old"].get<std::string>(),
                                        one["new"].get<std::string>()) ==
                      rule);
            }
            if (!rule) continue;
            for (const Json& use : one["applied"]) {
                const std::string path = use[0].get<std::string>();
                CAPTURE(path);
                const auto expected = text_or_none(use[1]);
                CHECK(apply_prefix_rule(path, *rule) == expected);
                ++(expected ? applied : refused);
            }
        }
    }
    CHECK(applied >= 50);
    CHECK(refused >= 100);
}

TEST_CASE("A folder is walked into the index the Python app builds",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    // The paths under one name come in the order the walk met them, and
    // the walk takes a folder's entries in the order the file system
    // lists them: by name on NTFS, where these fixtures were made.
    const auto with = scenarios_with("index");
    REQUIRE(with.size() >= 6);
    size_t listed = 0;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["index"]) {
            const std::string base = one["base"].get<std::string>();
            const auto wanted = one["wanted"].get<std::set<std::string>>();
            CAPTURE(scenario->name(), base, one["wanted"].dump());
            BasenameIndex expected;
            for (const Json& entry : one["index"]) {
                expected[entry[0].get<std::string>()] =
                    entry[1].get<std::vector<std::string>>();
                listed += entry[1].size();
            }
            Calls calls;
            const BasenameIndex mine = build_basename_index(
                base, wanted, [&](size_t seen, size_t matches) {
                    calls.emplace_back(seen, matches);
                });
            CHECK(mine == expected);
            CHECK(calls == calls_of(one["progress"]));
            CHECK(build_basename_index(base, wanted) == expected);
        }
    }
    CHECK(listed >= 60);
}

TEST_CASE("Each missing image is matched against the index",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("match");
    REQUIRE(with.size() >= 8);
    std::map<std::string, int> statuses;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["match"]) {
            const std::string base = one["base"].get<std::string>();
            CAPTURE(scenario->name(), base);
            const Project project = scenario->project();
            const auto images = missing_of(project);
            const BasenameIndex index =
                build_basename_index(base, wanted_names(images));
            Asked asked;
            Calls calls;
            const std::vector<Resolution> results = match_missing(
                images, index, recording(*scenario, asked),
                [&](size_t done, size_t total) {
                    calls.emplace_back(done, total);
                });
            const Json mine = as_json(results);
            INFO(mine.dump(1));
            CHECK(mine == one["results"]);
            CHECK(asked == asked_of(one["asked"]));
            CHECK(calls == calls_of(one["progress"]));
            for (const Resolution& result : results) {
                ++statuses[status_name(result.status)];
                CHECK(result.new_path.has_value() ==
                      (result.status == ResolutionStatus::Found));
            }
        }
    }
    CHECK(statuses["found"] >= 150);
    CHECK(statuses["ambiguous"] >= 20);
    CHECK(statuses["missing"] >= 20);
}

TEST_CASE("Imagery beside the project is found without a word",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("silently");
    REQUIRE(with.size() >= 9);
    int relocated_in_all = 0;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["silently"]) {
            const std::string folder = one["project_dir"].get<std::string>();
            const size_t sample_every = one["sample_every"].get<size_t>();
            const bool with_sweep = one["with_sweep"].get<bool>();
            CAPTURE(scenario->name(), folder, sample_every, with_sweep);
            Project project = scenario->project();
            const std::vector<std::string> swept = missing_images(project);
            Asked asked;
            Calls calls;
            const int relocated = silently_resolve(
                project, folder, recording(*scenario, asked),
                [&](size_t done, size_t total) {
                    calls.emplace_back(done, total);
                },
                sample_every, with_sweep ? &swept : nullptr);
            CHECK(relocated == one["relocated"].get<int>());
            relocated_in_all += relocated;
            CHECK(asked == asked_of(one["asked"]));
            CHECK(calls == calls_of(one["progress"]));
            // Where each image is now. (The images keep their order here;
            // the Python app's relocated ones go to the end of its.)
            const Json& now = one["now"];
            REQUIRE(now.size() == project.image_count());
            for (size_t i = 0; i < now.size(); ++i) {
                CAPTURE(now[i][0].get<std::string>());
                CHECK(project.images()[i]->path ==
                      now[i][1].get<std::string>());
            }
            // Labels ride along, reachable by id.
            for (const auto& image : project.images()) {
                for (const Label& label : image->labels) {
                    CHECK(project.find_label(label.id).image == image.get());
                }
            }
        }
    }
    CHECK(relocated_in_all >= 300);
}

TEST_CASE("The Locate Missing Images window, a folder searched",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("search");
    REQUIRE(with.size() >= 9);
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["search"]) {
            const std::string base = one["base"].get<std::string>();
            CAPTURE(scenario->name(), base);
            const Project project = scenario->project();
            const auto images = missing_of(project);
            CHECK(locate_intro(images.size()) ==
                  one["intro"].get<std::string>());
            CHECK(located_rows(images, nullptr) == one["before"]);

            std::vector<std::string> said;
            const BasenameIndex index = build_basename_index(
                base, wanted_names(images), [&](size_t seen, size_t matches) {
                    said.push_back(searching_status(seen, matches));
                });
            const std::vector<Resolution> results = match_missing(
                images, index, header_verifier(scenario->reader()),
                [&](size_t done, size_t total) {
                    said.push_back(verifying_status(done, total));
                });
            said.emplace_back();        // the status line is cleared
            CHECK(said == one["said"].get<std::vector<std::string>>());
            CHECK(located_rows(images, &results) == one["rows"]);
            const size_t found = found_among(results);
            CHECK(apply_caption(found) ==
                  one["apply_caption"].get<std::string>());
            CHECK((found > 0) == one["apply_enabled"].get<bool>());
            CHECK(as_json(results) == one["results"]);
            CHECK(as_json(found_resolutions(results)) == one["found"]);
        }
    }
}

TEST_CASE("The Locate Missing Images window, one file located by hand",
          "[relocate][disk]") {
    WINDOWS_PATHS();
    const auto with = scenarios_with("located");
    REQUIRE(with.size() >= 8);
    int found_in_all = 0;
    int sampled_out = 0;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["located"]) {
            const std::string old_path = one["old"].get<std::string>();
            const std::string new_path = one["new"].get<std::string>();
            const size_t sample_every = one["sample_every"].get<size_t>();
            CAPTURE(scenario->name(), old_path, new_path, sample_every);
            const Project project = scenario->project();
            const auto images = missing_of(project);
            CHECK(locate_intro(images.size()) ==
                  one["intro"].get<std::string>());

            std::vector<std::string> said;
            Asked asked;
            const std::vector<Resolution> results = relocate_by_prefix(
                images, old_path, new_path, recording(*scenario, asked),
                sample_every, [&](size_t done, size_t total) {
                    said.push_back(applying_status(done, total));
                });
            said.emplace_back();
            INFO(as_json(results).dump(1));
            CHECK(said == one["said"].get<std::vector<std::string>>());
            CHECK(asked == asked_of(one["asked"]));
            CHECK(located_rows(images, &results) == one["rows"]);
            const size_t found = found_among(results);
            found_in_all += static_cast<int>(found);
            for (const Json& row : one["rows"]) {
                if (row[2].get<std::string>().find("inferred location does") !=
                    std::string::npos) {
                    ++sampled_out;
                }
            }
            CHECK(apply_caption(found) ==
                  one["apply_caption"].get<std::string>());
            CHECK((found > 0) == one["apply_enabled"].get<bool>());
            CHECK(as_json(results) == one["results"]);
            CHECK(as_json(found_resolutions(results)) == one["found"]);
        }
    }
    CHECK(found_in_all >= 300);
    CHECK(sampled_out >= 5);
}

TEST_CASE("The Remove Missing Images window counts what would go",
          "[relocate][disk]") {
    const auto with = scenarios_with("remove");
    REQUIRE(with.size() >= 8);
    int loud = 0;
    for (const Scenario* scenario : with) {
        const auto home = scenario->at_home();
        for (const Json& one : scenario->data["remove"]) {
            CAPTURE(scenario->name());
            const Project project = scenario->project();
            const auto images = missing_of(project);
            REQUIRE(images.size() == one["missing"].get<size_t>());
            REQUIRE(project.image_count() == one["of"].get<size_t>());
            CHECK(remove_intro(images.size()) ==
                  one["intro"].get<std::string>());
            const std::string warning =
                remove_warning(images.size(), project.image_count());
            CHECK(warning == one["warning"].get<std::string>());
            if (warning.starts_with("EVERY")) ++loud;
            Json rows = Json::array();
            for (const ImageEntry* image : images) {
                rows.push_back(Json::array(
                    {parse_path(image->path).name(),
                     std::to_string(image->labels.size()), image->path}));
            }
            CHECK(rows == one["rows"]);
            for (const Json& state : one["states"]) {
                CAPTURE(state["step"].get<std::string>());
                const RemovalCounts counts = removal_counts(
                    images, state["chosen"].get<std::vector<std::string>>());
                CHECK(counts.images == state["images"].get<size_t>());
                CHECK(counts.labels == state["labels"].get<size_t>());
                CHECK(remove_caption(counts) ==
                      state["caption"].get<std::string>());
                CHECK((counts.images > 0) == state["enabled"].get<bool>());
            }
        }
    }
    CHECK(loud >= 3);
}

// -- where the Python app has no answer to compare with ----------------------

TEST_CASE("The words of the relocation windows", "[relocate]") {
    CHECK(std::string(status_name(ResolutionStatus::Found)) == "found");
    CHECK(std::string(status_name(ResolutionStatus::Ambiguous)) ==
          "ambiguous");
    CHECK(std::string(status_name(ResolutionStatus::Missing)) == "missing");
    CHECK(searching_status(1234, 56) ==
          "Searching: 1234 files seen, 56 name matches...");
    CHECK(verifying_status(25, 130) == "Verifying: 25 of 130 images...");
    CHECK(applying_status(0, 1) == "Applying: 0 of 1 images...");
    CHECK(apply_caption(0) == "Apply (0 found)");
    CHECK(remove_caption({}) == "Remove");
    CHECK(remove_caption({1, 0}) == "Remove 1 Image(s) and 0 Label(s)");
    // No image missing is not "every image missing".
    CHECK(remove_warning(0, 0).starts_with("If these are on a drive"));

    // A second result for a path takes the place of the first.
    const std::vector<Resolution> results{
        {"D:/a.tif", ResolutionStatus::Found, "E:/a.tif", ""},
        {"D:/b.tif", ResolutionStatus::Found, "E:/b.tif", "chosen from 2"},
        {"D:/a.tif", ResolutionStatus::Missing, std::nullopt, "gone"},
        {"D:/c.tif", ResolutionStatus::Ambiguous, std::nullopt, "2"},
        {"D:/c.tif", ResolutionStatus::Found, "E:/c.tif", ""},
    };
    const std::vector<Resolution> found = found_resolutions(results);
    REQUIRE(found.size() == 2);
    CHECK(found[0].old_path == "D:/b.tif");
    CHECK(found[1].old_path == "D:/c.tif");
    CHECK(result_text(results[1]) == "E:/b.tif");
    CHECK(result_tooltip(results[1]) == "E:/b.tif\n(chosen from 2)");
    CHECK(result_text(results[2]) == "missing - gone");
    CHECK(result_tooltip(results[2]).empty());
}

TEST_CASE("A candidate is judged on what the project recorded", "[relocate]") {
    FileHeader file;
    file.width = 200;
    file.height = 120;
    file.affine = std::array<double, 6>{0.5, 0.0, 500000.0,
                                        0.0, -0.5, 4650000.0};
    file.crs.epsg = 32618;
    int read = 0;
    const HeaderReader reader =
        [&](const std::string& path) -> std::optional<FileHeader> {
        ++read;
        if (path == "there.tif") return file;
        return std::nullopt;
    };

    ImageEntry image;
    image.path = "D:/a.tif";
    // Nothing on record: any file of the name will do, unread.
    CHECK(verify_candidate("nowhere.tif", image, reader));
    CHECK(verify_candidate("nowhere.tif", image, HeaderReader{}));
    CHECK(read == 0);

    image.original_width = 200;
    image.original_height = 120;
    CHECK(verify_candidate("there.tif", image, reader));
    CHECK_FALSE(verify_candidate("nowhere.tif", image, reader));
    // No way to read a file is "it could not be read".
    CHECK_FALSE(verify_candidate("there.tif", image, HeaderReader{}));

    // The CRS is compared by what names it: a code, else the WKT letter
    // for letter. (The Python app asks GDAL whether two CRSs are the
    // same, so two spellings of one WKT pass there and not here.)
    image.crs_epsg = 32618;
    CHECK(verify_candidate("there.tif", image, reader));
    image.crs_epsg = 32617;
    CHECK_FALSE(verify_candidate("there.tif", image, reader));
    image.crs_epsg.reset();
    image.crs_wkt = "LOCAL_CS[\"site grid\"]";
    CHECK_FALSE(verify_candidate("there.tif", image, reader));
    file.crs = CrsKey{std::nullopt, "LOCAL_CS[\"site grid\"]"};
    CHECK(verify_candidate("there.tif", image, reader));
    file.crs.wkt = "LOCAL_CS[\"site grid\",UNIT[\"metre\",1]]";
    CHECK_FALSE(verify_candidate("there.tif", image, reader));
}

TEST_CASE("Relocating is refused where the Python app would raise",
          "[relocate]") {
    // Places that are on no machine.
    const std::string nowhere = "Q:/geolabeller-tests/no-such-folder";
    const std::string recorded = nowhere + "/data/a.tif";
    Project project;
    project.add_image(recorded, "a", "g", 0, 0);
    // A path on the list that is not the project's: passed over.
    const std::vector<std::string> listed{nowhere + "/data/stranger.tif",
                                          recorded};
    Calls calls;
    const int relocated = silently_resolve(
        project, nowhere + "/elsewhere",
        [](const std::string&, const ImageEntry&) { return true; },
        [&](size_t done, size_t total) { calls.emplace_back(done, total); },
        100, &listed);
    CHECK(relocated == 0);
    CHECK(calls == Calls{{0, 2}, {2, 2}});
    CHECK(project.has_image(recorded));

    // Progress asked for "every 0 images": none is reported.
    calls.clear();
    const auto missing = missing_images(
        project,
        [&](size_t done, size_t total) { calls.emplace_back(done, total); },
        0);
    CHECK(missing == std::vector<std::string>{recorded});
    CHECK(calls.empty());

    // Nothing to walk, nothing to match.
    CHECK(build_basename_index(nowhere + "/elsewhere", {"a.tif"}).empty());
    CHECK(match_missing({}, {}, {}).empty());
    CHECK(relocate_by_prefix({}, "D:/a.tif", "E:/a.tif", {}).empty());
    CHECK(wanted_names({project.image(recorded)}) ==
          std::set<std::string>{"a.tif"});
}

#ifndef _WIN32

// Off Windows the Python app's os.path is posixpath: paths are joined with
// "/", a prefix is written as PurePosixPath writes it, and a link to a
// folder is not walked into. The fixtures above were made on Windows, so
// this side has a case of its own: what the app's matching functions gave
// under Python 3.14 on Ubuntu for this small tree (they need only the
// standard library), the tree's folder written here as ``root``.
TEST_CASE("Off Windows paths are joined and files found the POSIX way",
          "[relocate][disk]") {
    const std::filesystem::path made = scratch_root() / "relocate_posix";
    std::error_code ignored;
    std::filesystem::remove_all(made, ignored);
    for (const char* relative : {"new/pass/a.tif", "new/pass/B.TIF",
                                 "new/other/a.tif", "new/pass/deep/c.tif"}) {
        const std::filesystem::path file = made / relative;
        std::filesystem::create_directories(file.parent_path());
        std::ofstream(file, std::ios::binary).flush();
    }
    const std::string root = to_utf8(std::filesystem::canonical(made));
    std::filesystem::create_directory_symlink(from_utf8(root + "/new/pass"),
                                              from_utf8(root + "/new/link"));

    // One file located by hand gives the rule, from a path stored on
    // either system.
    const auto rule =
        infer_prefix_rule("/old/data/pass/a.tif", root + "/new/pass/a.tif");
    REQUIRE(rule);
    CHECK(rule->old_prefix == "/old/data");
    CHECK(rule->new_prefix == root + "/new");
    const auto windows_rule = infer_prefix_rule("D:\\old\\data\\pass\\a.tif",
                                                root + "/new/pass/a.tif");
    REQUIRE(windows_rule);
    CHECK(windows_rule->old_prefix == "D:\\/old/data");
    CHECK(windows_rule->new_prefix == root + "/new");
    CHECK_FALSE(infer_prefix_rule("/old/data/pass/a.tif",
                                  root + "/new/pass/deep/c.tif"));

    // The rule applied to the others.
    CHECK(apply_prefix_rule("/old/data/pass/deep/c.tif", *rule) ==
          root + "/new/pass/deep/c.tif");
    CHECK_FALSE(apply_prefix_rule("/old/data/pass/deep/zz.tif", *rule));
    CHECK(apply_prefix_rule("d:/OLD/data/pass/deep/c.tif", *windows_rule) ==
          root + "/new/pass/deep/c.tif");
    CHECK_FALSE(apply_prefix_rule("d:/OLD/data/pass/deep/zz.tif", *windows_rule));
    // B.TIF is not b.tif to this file system: the stored name finds nothing.
    CHECK_FALSE(apply_prefix_rule("/old/data/pass/b.tif", *rule));

    // A path's tail looked for under a folder.
    CHECK(resolve_against_dir("/elsewhere/x/pass/a.tif", root + "/new") ==
          root + "/new/pass/a.tif");
    CHECK(resolve_against_dir("E:\\elsewhere\\x\\pass\\deep\\c.tif",
                              root + "/new") == root + "/new/pass/deep/c.tif");
    CHECK_FALSE(resolve_against_dir("/elsewhere/x/pass/none.tif", root + "/new"));

    // The folder walked: every file once, the link not gone through.
    BasenameIndex index = build_basename_index(root, {"a.tif", "b.tif", "c.tif"});
    for (auto& [name, paths] : index) std::sort(paths.begin(), paths.end());
    CHECK(index ==
          BasenameIndex{{"a.tif", {root + "/new/other/a.tif", root + "/new/pass/a.tif"}},
                        {"b.tif", {root + "/new/pass/B.TIF"}},
                        {"c.tif", {root + "/new/pass/deep/c.tif"}}});
    std::filesystem::remove_all(made, ignored);
}

#endif  // !_WIN32
