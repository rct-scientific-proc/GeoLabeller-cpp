// The Snippet Editor's edits through the session - size, masks, heading,
// review, rating, class, presets - against the Python app's MainWindow
// handlers (tests/oracle/make_snippet_edit_fixtures.py): after every edit,
// the status line, the undo and redo names, how many steps can be undone,
// the classes and mask names, and every label's fields, attribution and
// masks with who drew them.

#include <map>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "core/canonical_path.h"
#include "core/settings.h"
#include "fixture_values.h"
#include "view/session.h"

using namespace geolabeller;
using namespace geolabeller::view;
using namespace geolabeller::testing;

namespace {

// Every "at" made "AT": the clocks differ.
Json without_clock(const Json& value) {
    if (value.is_object()) {
        Json out = Json::object();
        for (const auto& [key, item] : value.items()) {
            out[key] = key == "at" ? Json("AT") : without_clock(item);
        }
        return out;
    }
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) out.push_back(without_clock(item));
        return out;
    }
    return value;
}

Json optional_json(const std::optional<double>& value) {
    return value ? Json(*value) : Json();
}

// Two images that exist only as headers, and the session's labels put in
// outside the history, as the oracle puts them.
struct Bench {
    Settings settings;
    std::map<std::string, FileHeader> files;
    Session session;
    std::vector<std::string> paths;

    explicit Bench(const Json& setup)
        : session(settings,
                  [this](const std::string& path) -> std::optional<FileHeader> {
                      const auto found = files.find(path);
                      if (found == files.end()) return std::nullopt;
                      return found->second;
                  }) {
        session.camera().resize(800, 600);
        session.tick(100.0);
        for (const char* name : {"a", "b"}) {
            FileHeader header;
            header.width = 1000;
            header.height = 1000;
            const std::string path =
                canonical_path(std::string("C:/imagery/") + name + ".tif");
            files[path] = header;
            paths.push_back(path);
        }
        session.add_images(paths, "", true);
        Project& project = session.project();
        project.classes = setup["classes"].get<std::vector<std::string>>();
        if (setup.contains("mask_names")) {
            project.mask_names =
                setup["mask_names"].get<std::vector<std::string>>();
        }
        for (const Json& made : setup["labels"]) {
            const std::string& path = paths[made["image"].get<size_t>()];
            const ImageEntry* image = project.image(path);
            Label& label = project.add_label(
                made["class"].get<std::string>(), number_of(made["x"]),
                number_of(made["y"]), -75.0, 40.0,
                image != nullptr ? image->name : std::string(),
                image != nullptr ? image->group : std::string(), path);
            if (made.contains("fields")) {
                for (const auto& [key, value] : made["fields"].items()) {
                    REQUIRE(key == "confidence");
                    label.confidence = value.get<int>();
                }
            }
            label.attribution = made.contains("attribution")
                                    ? made["attribution"]
                                    : Json::object();
        }
        if (setup.contains("links")) {
            for (const Json& pair : setup["links"]) {
                project.link_labels(pair[0].get<LabelId>(),
                                    pair[1].get<LabelId>());
            }
        }
        session.end_turn();
        session.clear_status();
    }

    void run(const Json& op) {
        const std::string kind = op[0].get<std::string>();
        const auto id = [&](size_t i) { return op[i].get<LabelId>(); };
        const auto ids = [&](size_t i) {
            return op[i].get<std::vector<LabelId>>();
        };
        if (kind == "end_turn") {
            session.end_turn();
        } else if (kind == "user") {
            session.set_user(op[1].get<std::string>());
        } else if (kind == "size") {
            session.set_label_size(id(1), optional_number(op[2]),
                                   optional_number(op[3]));
        } else if (kind == "masks") {
            session.set_label_masks(id(1), op[2]);
        } else if (kind == "orientation") {
            session.set_label_orientation(id(1), optional_number(op[2]),
                                          optional_number(op[3]),
                                          op[4].get<bool>());
        } else if (kind == "review") {
            session.set_label_review(id(1), op[2].get<std::string>());
        } else if (kind == "reviews") {
            session.set_labels_review(ids(1), op[2].get<std::string>());
        } else if (kind == "confidence") {
            session.set_label_confidence(id(1), op[2].get<int>());
        } else if (kind == "confidences") {
            session.set_labels_confidence(ids(1), op[2].get<int>());
        } else if (kind == "accept") {
            std::vector<std::pair<LabelId, int>> ratings;
            for (const Json& pair : op[1]) {
                ratings.emplace_back(pair[0].get<LabelId>(), pair[1].get<int>());
            }
            session.accept_suggested_confidence(ratings, ids(2));
        } else if (kind == "class") {
            session.set_label_class(id(1), op[2].get<std::string>(),
                                    op[3].get<bool>());
        } else if (kind == "classes") {
            session.set_labels_class(ids(1), op[2].get<std::string>(),
                                     "picked");
        } else if (kind == "object_class") {
            session.set_labels_class(ids(1), op[2].get<std::string>(),
                                     "of the object");
        } else if (kind == "mask_names") {
            session.add_mask_name(op[1].get<std::vector<std::string>>());
        } else if (kind == "add_class") {
            session.add_class(op[1].get<std::string>());
        } else if (kind == "undo") {
            session.undo();
        } else if (kind == "redo") {
            session.redo();
        } else {
            FAIL("unknown edit " << kind);
        }
    }

    Json labels() const {
        std::vector<const Label*> all;
        for (const auto& image : session.project().images()) {
            for (const Label& label : image->labels) all.push_back(&label);
        }
        std::sort(all.begin(), all.end(),
                  [](const Label* a, const Label* b) { return a->id < b->id; });
        Json out = Json::array();
        for (const Label* label : all) {
            Json attribution = Json::object();
            for (const auto& [key, value] : label->attribution.items()) {
                if (key != "created") attribution[key] = value;
            }
            out.push_back(Json{
                {"id", label->id},
                {"class_name", label->class_name},
                {"length_m", optional_json(label->length_m)},
                {"width_m", optional_json(label->width_m)},
                {"orientation_px_rad", optional_json(label->orientation_px_rad)},
                {"orientation_deg", optional_json(label->orientation_deg)},
                {"orientation_derived", label->orientation_derived},
                {"confidence", label->confidence},
                {"review", label->review},
                {"masks", without_clock(label->masks)},
                {"attribution", without_clock(attribution)},
            });
        }
        return out;
    }
};

// Python compares dicts whatever their order; so do these.
bool same(const Json& a, const Json& b) {
    return nlohmann::json(a) == nlohmann::json(b);
}

}  // namespace

TEST_CASE("The Snippet Editor's edits are the Python app's, step by step",
          "[session][snippet]") {
    const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                   "/snippet_edits/sessions.json");
    REQUIRE(fixture["sessions"].size() >= 8);
    for (const Json& s : fixture["sessions"]) {
        Bench b(s["setup"]);
        const std::string about = s["about"].get<std::string>();
        const size_t start = b.session.history().size();
        for (size_t i = 0; i < s["ops"].size(); ++i) {
            const Json& op = s["ops"][i];
            const Json& want = s["states"][i];
            INFO(about << ", edit " << i << ": " << op.dump());
            b.run(op);
            CHECK(b.session.status() == want["status"].get<std::string>());
            CHECK(b.session.history().undo_name() ==
                  want["undo"].get<std::string>());
            CHECK(b.session.history().redo_name() ==
                  want["redo"].get<std::string>());
            CHECK(b.session.history().size() - start ==
                  want["depth"].get<size_t>());
            CHECK(b.session.project().classes ==
                  want["classes"].get<std::vector<std::string>>());
            CHECK(b.session.project().mask_names ==
                  want["mask_names"].get<std::vector<std::string>>());
            const Json got = b.labels();
            if (!same(got, want["labels"])) {
                FAIL_CHECK("labels\n  C++:    " << got.dump()
                           << "\n  Python: " << want["labels"].dump());
            }
        }
    }
}
