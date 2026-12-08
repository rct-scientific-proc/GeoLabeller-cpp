// The Snippet Panel against the Python app's own (app/snippet_panel.py):
// the filter's choices and which is chosen, the linked objects' box, the
// size, and the tiles listed with their captions and tooltips, step by
// step (tests/oracle/make_snippet_panel_fixtures.py). A label placed or
// removed one at a time there is the project fed whole here: the Python
// panel is written to end up as set_labels would leave it.

#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "fixture_values.h"
#include "view/snippet_panel.h"

using namespace geolabeller;
using namespace geolabeller::view;
using geolabeller::testing::json_file;

namespace {

SnippetEntry panel_entry(const Json& value) {
    SnippetEntry entry;
    entry.label_id = value.at("label_id").get<LabelId>();
    entry.image_path = value.at("image_path").get<std::string>();
    entry.image_name = value.at("image_name").get<std::string>();
    entry.pixel_x = value.at("pixel_x").get<double>();
    entry.pixel_y = value.at("pixel_y").get<double>();
    entry.class_name = value.value("class_name", std::string());
    entry.object_id = value.at("object_id").get<std::string>();
    entry.group_id = value.value("group_id", std::string());
    entry.linked = value.value("linked", false);
    return entry;
}

Json panel_state(const SnippetPanel& panel) {
    Json groups = Json::array();
    for (const SnippetPanel::Group& group : panel.group_choices()) {
        groups.push_back(Json::array(
            {group.text, group.object_id ? Json(*group.object_id) : Json()}));
    }
    Json tiles = Json::array();
    Json captions = Json::array();
    Json tooltips = Json::array();
    for (const SnippetEntry* entry : panel.tiles()) {
        tiles.push_back(entry->label_id);
        captions.push_back(SnippetPanel::caption(*entry));
        tooltips.push_back(SnippetPanel::tooltip(*entry));
    }
    return Json{{"filters", panel.filter_choices()},
                {"filter", panel.filter_index()},
                {"groups_shown", panel.groups_shown()},
                {"groups", groups},
                {"group", panel.group_index()},
                {"size", panel.size()},
                {"tiles", tiles},
                {"captions", captions},
                {"tooltips", tooltips}};
}

}  // namespace

TEST_CASE("The Snippet Panel lists the labels as the Python app's does",
          "[snippet_panel]") {
    const Json fixture = json_file(std::string(GEOLABELLER_FIXTURES) +
                                   "/snippet_panel/sessions.json");
    size_t steps = 0;
    for (const Json& session : fixture.at("sessions")) {
        SnippetPanel panel;
        for (const Json& step : session.at("steps")) {
            ++steps;
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " step " << steps << " "
                         << op);
            if (op == "labels") {
                std::vector<SnippetEntry> entries;
                for (const Json& value : step.at("entries")) {
                    entries.push_back(panel_entry(value));
                }
                panel.set_labels(std::move(entries));
            } else if (op == "filter") {
                panel.set_filter(step.at("index").get<int>());
            } else if (op == "group") {
                panel.set_group(step.at("index").get<int>());
            } else if (op == "size") {
                panel.set_size(step.at("size").get<int>());
            } else {
                FAIL("unknown step " << op);
            }
            const Json got = panel_state(panel);
            const Json& want = step.at("state");
            bool same = true;
            for (const auto& [key, value] : want.items()) {
                if (got.at(key) != value) {
                    INFO(key << ": " << got.at(key).dump() << " != " << value.dump());
                    CHECK(false);
                    same = false;
                }
            }
            if (!same) break;
        }
    }
    CHECK(steps > 1000);
}

TEST_CASE("The Snippet Panel's size and its tiles as shown", "[snippet_panel]") {
    SnippetPanel panel;
    CHECK(panel.size() == SnippetPanel::kDefaultSize);
    panel.set_size(600);
    CHECK(panel.size() == 512);
    CHECK(panel.display_px() == 256);
    panel.set_size(100);
    CHECK(panel.display_px() == 100);
    panel.set_size(8);
    CHECK(panel.size() == 32);
}
