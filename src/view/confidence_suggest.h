#pragma once

// Suggested Confidence Ratings, as a model: the labels a training gave a
// suggested rating, the user's corrections, and the grid's boxes, pages
// and picks - the Python app's SuggestWindow (app/confidence_review/
// window.py) with no window, no training and no pictures.
//
// Train learns a model per class from the ratings people gave and
// suggests a rating for every label without one (learn::ConfidenceTrainer;
// the window runs it). Here: the grid of those labels, the highest
// suggested rating first and, within a rating, the ones the model is
// least sure of first (or surest first). Picked snippets given 1-5 are
// the user's corrections; 0 takes one back. Nothing is in the project
// until it is accepted: request() says what to write (the main window's
// Session::accept_suggested_confidence), and accepted() hears what was.
// What the project no longer holds as it was suggested for - a label
// removed, rated elsewhere, moved, given another class or rejected - is
// dropped (sync).

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/confidence_rules.h"
#include "core/project.h"

namespace geolabeller::view {

class ConfidenceSuggest {
public:
    static constexpr int kPage = 200;               // snippets a page
    static constexpr double kDefaultAccept = 0.80;

    // A choice of the Class or Show box: what it says, and what it means
    // ("" for all; a class's name; "1"-"5" a rating; kYours).
    struct Choice {
        std::string text;
        std::string data;
        bool operator==(const Choice&) const = default;
    };
    static constexpr const char* kYours = "\x01yours";
    enum class Order { LeastSure, Surest };

    // ``page``: snippets a page (fewer in the tests).
    explicit ConfidenceSuggest(int page = kPage) : page_size_(page) { fill_filters(); }

    // -- a training done ----------------------------------------------------------
    // Its suggestions replace the last ones; the corrections stay, each
    // with the suggestion it had. ``views``: every label the training
    // looked at (ConfidencePrepared::views); ``note``: what to say of it
    // (ConfidenceOutcome::summary). Back to the first page.
    void take_outcome(const std::vector<ConfidenceView>& views,
                      const std::map<LabelId, ConfidenceSuggestion>& suggestions,
                      const Project& project, const std::string& note);
    bool trained() const { return trained_; }

    // -- the boxes ----------------------------------------------------------------
    const std::vector<Choice>& class_choices() const { return class_choices_; }
    int class_index() const { return class_index_; }
    void set_class(int index);
    const std::vector<Choice>& show_choices() const { return show_choices_; }
    int show_index() const { return show_index_; }
    void set_show(int index);
    Order order() const { return order_; }
    void set_order(Order order);

    // -- what is shown --------------------------------------------------------------
    // Every label the boxes let through, in order (on every page).
    const std::vector<LabelId>& shown() const { return shown_; }
    int page() const { return page_; }
    int page_count() const;
    void turn_to(int page);
    // The labels on the page, in order.
    std::vector<LabelId> page_ids() const;
    // "Page 2 of 5".
    std::string page_text() const;

    // The rating a label shows: the user's, else the model's.
    std::optional<int> rating_of(LabelId id) const;
    // How sure the model is of it; a correction with no suggestion, 1.
    double certainty(LabelId id) const;
    bool corrected(LabelId id) const { return corrections_.count(id) != 0; }
    // "4?  0.62" for a suggestion, "4  yours" for a correction.
    std::string caption(LabelId id) const;
    // "Label #12, vessel\nSuggested: 4 of 5, 0.62 sure (3: 0.30)\nYour rating: 3".
    std::string tooltip(LabelId id) const;
    const ConfidenceView* view_of(LabelId id) const;
    // The tint behind a snippet of this rating: 1 (low) red to 5 (high)
    // green, at alpha 150; grey for anything else.
    static std::array<std::uint8_t, 4> tint_of(int rating);

    // -- picks and corrections ---------------------------------------------------------
    // The picked snippets of the page (any turn of the page, or filter,
    // lets them go).
    const std::set<LabelId>& picked() const { return picked_; }
    void set_picked(const std::set<LabelId>& ids);
    // 1-5: the picked are given that rating by the user. They stay where
    // they are until the page is turned or filtered again.
    void rate_picked(int rating);
    // 0: their corrections taken back; one never suggested for goes.
    void clear_picked();
    // The user's ratings, label id -> rating: what a training learns from
    // too, and what closing asks about.
    const std::map<LabelId, int>& corrections() const { return corrections_; }
    // Every correction dropped unaccepted (Discard, before the project is
    // replaced): each shows the model's suggestion again.
    void forget_corrections();

    // -- accepting ---------------------------------------------------------------------
    double accept_threshold() const { return threshold_; }
    // The box's value, to two decimals as the spin box keeps it.
    void set_accept_threshold(double value);
    // Shown, and either corrected or at least as sure as the threshold.
    std::vector<LabelId> sure_ids() const;
    // What to write for ``ids`` (after a sync): label id -> rating, and
    // the ids among them that are corrections. Empty: nothing.
    struct Request {
        std::map<LabelId, int> ratings;
        std::vector<LabelId> corrected;
    };
    Request request(const std::vector<LabelId>& ids, const Project& project);
    // The main window wrote them, ``written`` of them (the rest were rated
    // already; none for all): done with here.
    void accepted(const std::vector<LabelId>& ids, std::optional<int> written);

    // -- following the project ------------------------------------------------------------
    // Drop what no longer stands as it was suggested for; true when anything was.
    bool sync(const Project& project);

    // -- what the window says ------------------------------------------------------------
    const std::string& note() const { return note_; }
    void set_note(const std::string& note) { note_ = note; }
    // The line under the grid.
    std::string counts_text() const;
    // Corrections made and not accepted.
    int pending() const { return static_cast<int>(corrections_.size()); }
    // What closing asks while there are: "You rated 1 snippet here that is
    // not in the project yet." (3.0.0: was "that are" for one).
    std::string close_question() const;
    // Every label with a suggestion or a correction.
    std::vector<LabelId> waiting() const;

private:
    bool drop_stale(const Project& project);
    void fill_filters();
    void refilter();
    bool passes(LabelId id) const;

    std::map<LabelId, ConfidenceView> views_;
    std::map<LabelId, ConfidenceSuggestion> suggestions_;
    std::map<LabelId, int> corrections_;
    bool trained_ = false;
    std::string note_;

    // Filled from the start: "All classes", "Every rating" and the rest
    // (3.0.0; they were empty until the first training, in both apps).
    std::vector<Choice> class_choices_;
    int class_index_ = 0;
    std::vector<Choice> show_choices_;
    int show_index_ = 0;
    Order order_ = Order::LeastSure;
    double threshold_ = kDefaultAccept;

    int page_size_ = kPage;
    std::vector<LabelId> shown_;
    int page_ = 0;
    std::set<LabelId> picked_;
};

}  // namespace geolabeller::view
