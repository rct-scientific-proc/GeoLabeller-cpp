// Suggested Confidence Ratings' grid against the Python app's own window
// (app/confidence_review/window.py, SuggestWindow): every step of the
// sessions tests/oracle/make_confidence_suggest_fixtures.py ran there -
// outcomes handed in, the boxes, pages, picks, the rating keys, accepting
// (answered as the main window answers), the threshold and the project
// edited behind the window's back - replayed here, and what the window
// showed after each compared whole.

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "core/paths.h"
#include "core/project_io.h"
#include "fixture_values.h"
#include "view/confidence_suggest.h"

using namespace geolabeller;
using geolabeller::testing::json_file;
using view::ConfidenceSuggest;

namespace {

const std::string kDir = std::string(GEOLABELLER_FIXTURES) + "/confidence_suggest/";

Json choices_of(const std::vector<ConfidenceSuggest::Choice>& choices) {
    Json out = Json::array();
    for (const auto& choice : choices) out.push_back(choice.text);
    return out;
}

Json state_of(const ConfidenceSuggest& model) {
    Json ids = Json::array();
    Json captions = Json::array();
    Json tints = Json::array();
    Json tips = Json::array();
    for (const LabelId id : model.page_ids()) {
        ids.push_back(id);
        captions.push_back(model.caption(id));
        const std::optional<int> rating = model.rating_of(id);
        if (rating) {
            const auto tint = ConfidenceSuggest::tint_of(*rating);
            tints.push_back(Json::array({tint[0], tint[1], tint[2], tint[3]}));
        } else {
            tints.push_back(nullptr);
        }
        tips.push_back(model.tooltip(id));
    }
    Json picked = Json::array();
    for (const LabelId id : model.picked()) picked.push_back(id);
    // An empty box has no current index.
    const int class_index = model.class_choices().empty() ? -1 : model.class_index();
    const int show_index = model.show_choices().empty() ? -1 : model.show_index();
    const bool have = !model.shown().empty();
    return Json{{"classes", choices_of(model.class_choices())},
                {"class", class_index},
                {"shows", choices_of(model.show_choices())},
                {"show", show_index},
                {"order", model.order() == ConfidenceSuggest::Order::Surest ? 1 : 0},
                {"shown", model.shown()},
                {"page", model.page()},
                {"page_text", model.page_text()},
                {"prev", model.page() > 0},
                {"next", model.page() < model.page_count() - 1},
                {"ids", ids},
                {"captions", captions},
                {"tints", tints},
                {"tips", tips},
                {"picked", picked},
                {"counts", model.counts_text()},
                {"note", model.note()},
                {"pending", model.pending()},
                {"accept_picked", !model.picked().empty()},
                {"accept_page", have},
                {"accept_sure", have},
                {"threshold", model.accept_threshold()}};
}

// A label rated, removed, moved, reclassed or rejected behind the window's back.
void apply_edit(Project& project, const Json& edit) {
    const std::string what = edit.at("edit").get<std::string>();
    const LabelId id = edit.at("id").get<LabelId>();
    if (what == "remove") {
        project.remove_label(id);
    } else if (const Project::Found found = project.find_label(id)) {
        if (what == "rate") {
            found.label->confidence = edit.at("value").get<int>();
        } else if (what == "move") {
            found.label->pixel_x = edit.at("value").get<double>();
        } else if (what == "class") {
            found.label->class_name = edit.at("value").get<std::string>();
        } else if (what == "reject") {
            found.label->review = kReviewRejected;
        }
    }
}

// The main window's _accept_suggested_confidence, as far as the project
// and the window go: each rating onto a label still unrated.
Json answer(ConfidenceSuggest& model, Project& project,
            const ConfidenceSuggest::Request& request) {
    if (request.ratings.empty()) return nullptr;
    int written = 0;
    std::vector<LabelId> ids;
    Json ratings = Json::array();
    for (const auto& [id, rating] : request.ratings) {
        ids.push_back(id);
        ratings.push_back(Json::array({id, rating}));
        if (const Project::Found found = project.find_label(id);
            found && found.label->confidence == 0) {
            found.label->confidence = rating;
            ++written;
        }
    }
    std::vector<LabelId> corrected = request.corrected;
    std::sort(corrected.begin(), corrected.end());
    model.accepted(ids, written);
    return Json{{"ratings", ratings}, {"corrected", corrected}, {"written", written}};
}

}  // namespace

TEST_CASE("Suggested Confidence Ratings' grid as the Python window's",
          "[confidence_suggest]") {
    const Json fixture = json_file(kDir + "sessions.json");
    const int page = fixture.at("page").get<int>();
    size_t steps = 0;
    for (const Json& session : fixture.at("sessions")) {
        Project project =
            load_project(from_utf8(kDir + session.at("project").get<std::string>()));
        ConfidenceSuggest model(page);
        for (const Json& step : session.at("steps")) {
            ++steps;
            const std::string op = step.at("op").get<std::string>();
            INFO("seed " << session.at("seed").get<int>() << " step " << steps << " "
                         << op);
            Json answered = nullptr;
            if (op == "outcome") {
                std::vector<ConfidenceView> views;
                for (const Json& v : step.at("views")) {
                    views.push_back({v.at(0).get<LabelId>(), v.at(1).get<std::string>(),
                                     v.at(2).get<double>(), v.at(3).get<double>(),
                                     v.at(4).get<std::string>()});
                }
                std::map<LabelId, ConfidenceSuggestion> suggestions;
                for (const Json& pair : step.at("suggestions")) {
                    const Json& s = pair.at(1);
                    ConfidenceSuggestion suggestion;
                    suggestion.rating = s.at("rating").get<int>();
                    suggestion.certainty = s.at("certainty").get<double>();
                    for (const Json& p : s.at("probabilities")) {
                        suggestion.probabilities.emplace_back(p.at(0).get<int>(),
                                                              p.at(1).get<double>());
                    }
                    suggestions.emplace(pair.at(0).get<LabelId>(), suggestion);
                }
                // The project edited while the model trained.
                for (const Json& edit : step.value("meanwhile", Json::array())) {
                    apply_edit(project, edit);
                }
                model.take_outcome(views, suggestions, project,
                                   step.at("note").get<std::string>());
            } else if (op == "class") {
                model.set_class(step.at("index").get<int>());
            } else if (op == "show") {
                model.set_show(step.at("index").get<int>());
            } else if (op == "order") {
                model.set_order(step.at("index").get<int>() == 1
                                    ? ConfidenceSuggest::Order::Surest
                                    : ConfidenceSuggest::Order::LeastSure);
            } else if (op == "turn") {
                model.turn_to(step.at("page").get<int>());
            } else if (op == "pick") {
                std::set<LabelId> ids;
                for (const Json& id : step.at("ids")) ids.insert(id.get<LabelId>());
                model.set_picked(ids);
            } else if (op == "key") {
                const std::string key = step.at("key").get<std::string>();
                if (key == "0") {
                    model.clear_picked();
                } else if (key == "A") {
                    const std::vector<LabelId> picked(model.picked().begin(),
                                                      model.picked().end());
                    answered = answer(model, project, model.request(picked, project));
                } else {
                    model.rate_picked(std::stoi(key));
                }
            } else if (op == "accept") {
                const std::vector<LabelId> ids = step.at("what") == "page"
                                                     ? model.page_ids()
                                                     : model.sure_ids();
                answered = answer(model, project, model.request(ids, project));
            } else if (op == "threshold") {
                model.set_accept_threshold(step.at("value").get<double>());
            } else if (op == "edit") {
                apply_edit(project, step);
                if (step.value("sync", true)) model.sync(project);
            } else {
                FAIL("unknown step " << op);
            }
            if (step.contains("answer")) {
                INFO("the request: " << answered.dump());
                CHECK(answered == step.at("answer"));
            }
            const Json got = state_of(model);
            bool same = true;
            for (const auto& [key, value] : step.at("state").items()) {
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

namespace {

// The first session's project with an outcome of its first step: some
// labels with a suggestion each.
struct Trained {
    Project project;
    ConfidenceSuggest model{4};
};

Trained trained() {
    const Json fixture = json_file(kDir + "sessions.json");
    for (const Json& session : fixture.at("sessions")) {
        Trained out{load_project(from_utf8(kDir + session.at("project").get<std::string>()))};
        std::vector<ConfidenceView> views;
        std::map<LabelId, ConfidenceSuggestion> suggestions;
        for (const auto& [name, waiting] : confidence_unrated(out.project)) {
            for (const ConfidenceView& view : waiting) {
                views.push_back(view);
                ConfidenceSuggestion suggestion;
                suggestion.rating = 1 + static_cast<int>(view.label_id % 5);
                suggestion.certainty = 0.5;
                suggestion.probabilities = {{suggestion.rating, 0.5}};
                suggestions.emplace(view.label_id, suggestion);
            }
        }
        if (suggestions.size() < 12) continue;
        out.model.take_outcome(views, suggestions, out.project, "Trained.");
        return out;
    }
    FAIL("no session's project has labels enough");
    return {};
}

}  // namespace

TEST_CASE("Suggested Confidence Ratings' picks are of the page",
          "[confidence_suggest]") {
    Trained t = trained();
    const std::vector<LabelId> page = t.model.page_ids();
    REQUIRE(page.size() == 4);
    const LabelId elsewhere = t.model.shown().at(5);
    t.model.set_picked({page[0], page[2], elsewhere});
    CHECK(t.model.picked() == std::set<LabelId>{page[0], page[2]});
}

TEST_CASE("Suggested Confidence Ratings' corrections forgotten",
          "[confidence_suggest]") {
    Trained t = trained();
    const std::vector<LabelId> page = t.model.page_ids();
    t.model.set_picked({page[0], page[1]});
    t.model.rate_picked(3);
    REQUIRE(t.model.pending() == 2);
    REQUIRE(t.model.corrections() == std::map<LabelId, int>{{page[0], 3}, {page[1], 3}});
    CHECK(t.model.caption(page[0]) == "3  yours");
    CHECK(t.model.close_question() ==
          "You rated 2 snippets here that are not in the project yet.");
    t.model.set_picked({page[1]});
    t.model.clear_picked();
    REQUIRE(t.model.pending() == 1);
    CHECK(t.model.close_question() ==
          "You rated 1 snippet here that is not in the project yet.");
    t.model.forget_corrections();
    CHECK(t.model.pending() == 0);
    CHECK(t.model.corrections().empty());
    CHECK(t.model.caption(page[0]) ==
          std::to_string(1 + page[0] % 5) + "?  0.50");
    // Still listed: it has its suggestion.
    CHECK(std::find(t.model.shown().begin(), t.model.shown().end(), page[0]) !=
          t.model.shown().end());
    CHECK(t.model.picked().empty());
}

TEST_CASE("Suggested Confidence Ratings' threshold keeps two decimals",
          "[confidence_suggest]") {
    ConfidenceSuggest model;
    CHECK(model.accept_threshold() == 0.80);
    model.set_accept_threshold(0.805);
    CHECK(model.accept_threshold() == 0.81);
    model.set_accept_threshold(2.0);
    CHECK(model.accept_threshold() == 1.0);
    CHECK(model.counts_text() == "No suggestions yet: Train to get them.");
}

TEST_CASE("Suggested Confidence Ratings' boxes are filled before a training",
          "[confidence_suggest]") {
    // 3.0.0: they were empty until the first Train, in both apps.
    const ConfidenceSuggest model;
    REQUIRE(model.class_choices().size() == 1);
    CHECK(model.class_choices()[0].text == "All classes");
    CHECK(model.class_index() == 0);
    std::vector<std::string> shows;
    for (const auto& choice : model.show_choices()) shows.push_back(choice.text);
    CHECK(shows == std::vector<std::string>{"Every rating", "Rated 5", "Rated 4", "Rated 3",
                                            "Rated 2", "Rated 1", "Corrected by you"});
    CHECK(model.show_index() == 0);
}
