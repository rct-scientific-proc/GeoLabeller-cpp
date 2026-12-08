#pragma once

// Undo and redo: a history of project edits, each kept as before and after.
// The C++ counterpart of the Python app's app/history.py.
//
// A step does not remember how to reverse an operation; it remembers the
// STATE of what the operation touched, before and after: copies of the
// labels by id (with the image they sit on and their place in its list),
// the records of the images, and whichever project lists changed. Undo
// puts the "before" copies back, redo the "after". One mechanism for every
// kind of edit, so a value added to a label later is undone for free, and
// the test for any edit is the same: do, undo, and the project's content
// digest is back to what it was.
//
// Only what an edit touches is copied, not the project: a step costs the
// labels it names and the lists of the images they sit on, whatever the
// size of the project around them.
//
// The window wraps each edit in EditHistory::edit and refreshes what shows
// the labels afterwards.

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/project.h"

namespace geolabeller {

inline constexpr size_t kHistoryLimit = 200;

// The project lists a step can carry, as the Python app's history names
// them. ModelReview is the review memory projects of formats 5.0 to 5.2
// kept (Project::model_review): a Rename Class and a re-seat change it, and
// an undo must put it back.
enum class ProjectList {
    Classes,
    Descriptions,
    MaskNames,
    Waypoints,
    NextWaypointId,
    ModelReview,
};

// A label as a step keeps it: the image it sits on, its place in that
// image's list, and a copy.
struct LabelState {
    std::string image_path;
    size_t index = 0;
    Label label;
};

// One label in a step. A null side = the label was not there - or sat on
// an image the project no longer has (Step::forget_images). The states are
// never changed once made, so a label an edit named and left alone has one
// state for both sides, and joined steps share theirs.
struct LabelChange {
    LabelId id = 0;
    std::shared_ptr<const LabelState> before;
    std::shared_ptr<const LabelState> after;
};

// One image in a step: label-less copies of its entry, so its flags and
// geometry, and the entry itself when an edit made it, can be put back.
// A null side = the project had no entry for it.
struct ImageChange {
    std::string path;
    std::shared_ptr<const ImageEntry> before;
    std::shared_ptr<const ImageEntry> after;
};

// Copies of the project lists a step carries; unset = not carried.
struct ListStates {
    std::optional<std::vector<std::string>> classes;
    std::optional<std::vector<std::string>> descriptions;
    std::optional<std::vector<std::string>> mask_names;
    std::optional<std::vector<Waypoint>> waypoints;
    std::optional<std::int64_t> next_waypoint_id;
    std::optional<std::vector<Verdict>> model_review;

    bool operator==(const ListStates&) const = default;
};

// The project's image paths in order, on both sides of an edit.
struct ImageOrder {
    std::vector<std::string> before;
    std::vector<std::string> after;
};

// One undoable edit.
struct Step {
    std::string name;

    // In the order recorded: where two labels are recorded at one place
    // of one image, they return in this order.
    std::vector<LabelChange> labels;
    std::vector<ImageChange> images;
    ListStates lists_before;
    ListStates lists_after;

    // The label id counter - only ever raised when a step is applied,
    // never lowered: an id an undo took out of use stays used, so a review
    // note naming it can never find another label under it.
    LabelId next_id_before = 1;
    LabelId next_id_after = 1;

    // Kept only when the edit changed that order (images removed or
    // brought back): a restored entry returns to its place, not to the
    // end.
    std::optional<ImageOrder> image_order;

    // Steps recorded with one token and one name, one straight after the
    // other, are one step (EditScope::coalesce).
    std::optional<std::uint64_t> token;
    std::uint64_t serial = 0;       // given when pushed; see position()

    // The labels the step names, in the order recorded.
    std::vector<LabelId> label_ids() const;
    // Whether the step holds this list, on either side.
    bool carries(ProjectList list) const;

    bool is_empty() const;
    // No difference left for undo or redo to put back? The id counter is
    // not one: it only ever rises, so a step it alone would keep undoes
    // nothing.
    bool does_nothing() const;
    // Take out of the step what names an image that left the project
    // (``is_gone(path)``); true when anything went. The rule and its why
    // are EditHistory::forget_images'.
    bool forget_images(const std::function<bool(const std::string&)>& is_gone);
};

// What an edit may change: what EditHistory::edit copies before and after.
struct EditScope {
    // The ids the edit may change or remove; labels it creates are found
    // by themselves, by the ids the counter gave out meanwhile. (A label
    // put in under an id of its own, below the counter, is found only by
    // a sweep, or when named here.)
    std::vector<LabelId> labels;
    // Paths of the images whose record may change (flag, location, size,
    // georeferencing), or that the edit may add or remove.
    std::vector<std::string> images;
    // The project lists the edit may change.
    std::vector<ProjectList> lists;
    // Every label, for edits that sweep the project (Clear All Labels,
    // Import Ground Truth, removing a class).
    bool all_labels = false;
    // A token. A step recorded with the same token and name as the newest
    // one joins it: one gesture that reports itself several times (Box
    // Link gives one link per label) is one step. EditHistory::turn_token
    // gives one per turn of the app's loop.
    std::optional<std::uint64_t> coalesce;
};

// Undo and redo stacks of Steps, newest last.
class EditHistory {
public:
    // ``limit`` = how many steps are kept for undo; 0 = no limit.
    explicit EditHistory(size_t limit = kHistoryLimit);

    // -- asking -----------------------------------------------------------------
    bool can_undo() const { return !undo_.empty(); }
    bool can_redo() const { return !redo_.empty(); }
    // The name of the step Undo would undo, Redo redo; "" when none.
    std::string undo_name() const;
    std::string redo_name() const;
    // How many steps can be undone.
    size_t size() const { return undo_.size(); }
    size_t limit() const { return limit_; }

    // Where the history stands: how deep, and which step is on top. Two
    // equal positions are the same project, barring edits made outside the
    // history - a step pushed after an undo begins a new line, and its
    // serial tells its states from the old line's. The window asks the
    // project's digest only back at the position it was saved at, and
    // takes any other for a change.
    struct Position {
        size_t depth = 0;
        std::uint64_t serial = 0;
        bool operator==(const Position&) const = default;
    };
    Position position() const;

    // ``listener`` is called whenever what can be undone or redone changes.
    void on_change(std::function<void()> listener);

    // The steps themselves, oldest first; redo_steps().back() is the next
    // to be redone.
    const std::deque<Step>& undo_steps() const { return undo_; }
    const std::deque<Step>& redo_steps() const { return redo_; }

    // -- recording --------------------------------------------------------------
    // Record the edit ``change`` makes as one step: the state of what
    // ``scope`` names is copied, ``change`` is run, the state is copied
    // again, and the step is pushed. Nothing is recorded if ``change``
    // throws (the exception goes on to the caller), or if nothing changed
    // (a dialog cancelled, a value set to what it was). True when a step
    // was recorded.
    bool edit(Project& project, std::string_view name, const EditScope& scope,
              const std::function<void()>& change);
    // A step made elsewhere. False, and nothing kept, for an empty one.
    bool push(Step step);

    // This turn's token for EditScope::coalesce, as the window gives it:
    // the same number until end_turn, which the app's loop calls once a
    // frame, so the edits of one gesture are one step and the next
    // gesture's are another.
    std::uint64_t turn_token();
    void end_turn() { turn_open_ = false; }

    // -- going back and forth -----------------------------------------------------
    // The step undone or redone, or null when there was none. It stays
    // where it is until the history next changes.
    const Step* undo(Project& project);
    const Step* redo(Project& project);

    // -- forgetting ---------------------------------------------------------------
    // A different project, or an edit the history can no longer describe
    // (images relocated): start again.
    void clear();

    // Images left the project for good (the layer panel's Remove, which is
    // not undoable): the history becomes the history of the images that
    // remain.
    //
    // From every step, undo and redo, goes exactly what names a removed
    // image. A label state that sits on one becomes "the label is not
    // there", and a label with nothing left on either side goes from the
    // step; so do the image states and the order entries of those paths.
    // Each state by itself, not each label: a label moved from one image
    // to another has a side on each, and the step stays as what it did to
    // the image that remains - moved onto the removed image, the label
    // left this one; moved off it, the label arrived here. The step is
    // kept, in its place, unless nothing it holds differs any more.
    //
    // Why this is exact: every state in a step is keyed by an image path
    // or is a project list, so what is left is what each step did to the
    // rest of the project, and the steps still follow one from the other.
    // Dropping the whole step dropped with it what the step did to the
    // other images and to the lists, and an older step then wrote its own
    // stale copies back: deleted labels returned, a label kept a class the
    // project had lost.
    //
    // Call it before the images are taken out, or after: only the paths
    // are looked at, in any spelling of them.
    void forget_images(const std::vector<std::string>& paths);

private:
    void changed();
    void merge(Step& into, const Step& later);

    size_t limit_;
    std::deque<Step> undo_;
    std::deque<Step> redo_;
    std::vector<std::function<void()>> listeners_;
    std::uint64_t serial_ = 0;      // the last serial given to a step

    std::uint64_t turn_ = 0;
    bool turn_open_ = false;

    // Where each label sits in the newest step's list, kept from one
    // joining to the next: a gesture of a thousand reports would else
    // search the growing step a thousand times.
    std::unordered_map<LabelId, size_t> top_places_;
    std::uint64_t top_places_serial_ = 0;
};

}  // namespace geolabeller
