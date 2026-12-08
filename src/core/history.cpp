#include "core/history.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

#include "core/canonical_path.h"

namespace geolabeller {

namespace {

// Python's ==, which the Python app's history compares states with: two
// sets of fields are the same whatever order their fields are in.
bool same_json(const Json& a, const Json& b) {
    if (a.is_object() && b.is_object()) {
        if (a.size() != b.size()) return false;
        for (auto item = a.begin(); item != a.end(); ++item) {
            const auto other = b.find(item.key());
            if (other == b.end() || !same_json(item.value(), *other)) {
                return false;
            }
        }
        return true;
    }
    if (a.is_array() && b.is_array()) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (!same_json(a[i], b[i])) return false;
        }
        return true;
    }
    return a == b;
}

bool same_label(const Label& a, const Label& b) {
    if (a == b) return true;
    // Label's own == takes the fields of an attribution or a mask in
    // their order. Where that is all that differs, the labels are the
    // same: every other field is still compared by Label, so a field
    // added to it later counts without a word here.
    const bool attribution_differs = a.attribution != b.attribution;
    const bool masks_differ = a.masks != b.masks;
    if (!attribution_differs && !masks_differ) return false;
    if (!same_json(a.attribution, b.attribution) ||
        !same_json(a.masks, b.masks)) {
        return false;
    }
    Label reordered = a;
    reordered.attribution = b.attribution;
    reordered.masks = b.masks;
    return reordered == b;
}

bool same_state(const std::shared_ptr<const LabelState>& a,
                const std::shared_ptr<const LabelState>& b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return a->index == b->index && a->image_path == b->image_path &&
           same_label(a->label, b->label);
}

bool same_state(const std::shared_ptr<const ImageEntry>& a,
                const std::shared_ptr<const ImageEntry>& b) {
    if (a == b) return true;
    if (!a || !b) return false;
    return *a == *b;
}

// -- reading project state --------------------------------------------------------

// Ascending, each once: the order a step keeps its labels in.
std::vector<LabelId> ascending(std::vector<LabelId> ids) {
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    return ids;
}

std::vector<LabelId> all_label_ids(const Project& project) {
    std::vector<LabelId> ids;
    ids.reserve(project.label_count());
    for (const auto& image : project.images()) {
        for (const Label& label : image->labels) ids.push_back(label.id);
    }
    return ascending(std::move(ids));
}

// ``found(n, image, place, label)`` for each label of ``changes`` the
// project holds, ``n`` its number in ``changes``.
//
// A label's place comes from one walk along its image's list, which finds
// every wanted label of that image, not from a walk per label: a step that
// names the ten thousand labels of one scene would else walk that list
// ten thousand times.
template <typename Found>
void each_held(const Project& project, const std::vector<LabelChange>& changes,
               Found&& found) {
    std::unordered_map<LabelId, size_t> number;
    number.reserve(changes.size());
    std::vector<const ImageEntry*> images;
    std::unordered_set<const ImageEntry*> seen;
    for (size_t n = 0; n < changes.size(); ++n) {
        number.emplace(changes[n].id, n);
        const ImageEntry* image = project.image_of_label(changes[n].id);
        if (image != nullptr && seen.insert(image).second) {
            images.push_back(image);
        }
    }
    for (const ImageEntry* image : images) {
        for (size_t place = 0; place < image->labels.size(); ++place) {
            const Label& label = image->labels[place];
            const auto at = number.find(label.id);
            if (at != number.end()) found(at->second, *image, place, label);
        }
    }
}

// Runs ``look`` on an image's entry with its labels set aside, and puts
// them back. A snapshot is the entry without its labels - those are kept
// one by one, by id - and taking the whole entry as it then is, not field
// by field, means a field added to ImageEntry later is snapshotted and
// compared without a word here.
template <typename Look>
auto without_labels(ImageEntry& image, Look&& look) {
    struct Aside {
        ImageEntry& image;
        std::vector<Label> labels;
        explicit Aside(ImageEntry& from)
            : image(from), labels(std::move(from.labels)) {
            image.labels.clear();
        }
        ~Aside() { image.labels = std::move(labels); }
    } aside(image);
    return look(std::as_const(image));
}

std::shared_ptr<const ImageEntry> image_state(Project& project,
                                              const std::string& path) {
    ImageEntry* image = project.image(path);
    if (image == nullptr) return nullptr;
    return without_labels(*image, [](const ImageEntry& record) {
        return std::make_shared<const ImageEntry>(record);
    });
}

// The state after the edit: the one from before where the record is as it
// was.
std::shared_ptr<const ImageEntry> image_state_after(
    Project& project, const std::string& path,
    const std::shared_ptr<const ImageEntry>& before) {
    ImageEntry* image = project.image(path);
    if (image == nullptr) return nullptr;
    return without_labels(
        *image,
        [&](const ImageEntry& record) -> std::shared_ptr<const ImageEntry> {
            if (before && *before == record) return before;
            return std::make_shared<const ImageEntry>(record);
        });
}

std::vector<std::string> image_order(const Project& project) {
    std::vector<std::string> order;
    order.reserve(project.image_count());
    for (const auto& image : project.images()) order.push_back(image->path);
    return order;
}

ListStates list_states(const Project& project,
                       const std::vector<ProjectList>& lists) {
    ListStates states;
    for (const ProjectList list : lists) {
        switch (list) {
            case ProjectList::Classes:
                states.classes = project.classes;
                break;
            case ProjectList::Descriptions:
                states.descriptions = project.descriptions;
                break;
            case ProjectList::MaskNames:
                states.mask_names = project.mask_names;
                break;
            case ProjectList::Waypoints:
                states.waypoints = project.waypoints;
                break;
            case ProjectList::NextWaypointId:
                states.next_waypoint_id = project.next_waypoint_id;
                break;
            case ProjectList::ModelReview:
                states.model_review = project.model_review;
                break;
        }
    }
    return states;
}

// -- writing project state --------------------------------------------------------

// Make the project hold one side of a step: its "before" (``undo``) or its
// "after".
//
// An image's record takes back only the fields the step changed between
// its two sides. The record is also written outside the history - a header
// read backfilling the geometry, a location tag set by plain assignment -
// and undoing an older step must not rewind those too.
void apply(Project& project, const Step& step, bool undo) {
    // Each image's list is rebuilt once without the step's labels, not
    // once per label.
    project.remove_labels(step.label_ids());

    // An entry the project no longer has comes back BEFORE the labels do:
    // undoing a removal of images, its labels need somewhere to return to.
    for (const ImageChange& change : step.images) {
        const auto& state = undo ? change.before : change.after;
        if (state && !project.has_image(change.path)) {
            auto entry = std::make_unique<ImageEntry>(*state);
            entry->path = change.path;
            project.insert_image(std::move(entry));
        }
    }

    // Back in list order, so a whole image's labels return to their
    // places: each image's list is rebuilt once, the returning labels
    // merged in at their places, lowest first. Every place on one side is a
    // place in the list as it stood at one moment - EditHistory::merge
    // keeps it so for steps joined together (Python 2.11.7) - so two at one
    // place do not arise; were they to, they return in the order recorded.
    std::vector<std::pair<const std::string*, std::vector<const LabelState*>>>
        returning;
    std::unordered_map<std::string_view, size_t> image_number;
    for (const LabelChange& change : step.labels) {
        const LabelState* state =
            (undo ? change.before : change.after).get();
        if (state == nullptr) continue;
        const auto [at, fresh] =
            image_number.try_emplace(state->image_path, returning.size());
        if (fresh) returning.push_back({&state->image_path, {}});
        returning[at->second].second.push_back(state);
    }
    for (auto& [path, states] : returning) {
        // The image left the project: nothing to hold them.
        if (!project.has_image(*path)) continue;
        std::stable_sort(states.begin(), states.end(),
                         [](const LabelState* a, const LabelState* b) {
                             return a->index < b->index;
                         });
        std::vector<std::pair<size_t, Label>> arriving;
        arriving.reserve(states.size());
        for (const LabelState* state : states) {
            // A copy: the stored one stays as it was recorded.
            arriving.emplace_back(state->index, state->label);
        }
        project.insert_labels(*path, std::move(arriving));
    }

    for (const ImageChange& change : step.images) {
        const ImageEntry* state = (undo ? change.before : change.after).get();
        const ImageEntry* other = (undo ? change.after : change.before).get();
        ImageEntry* image = project.image(change.path);
        if (state == nullptr) {
            if (image != nullptr && image->labels.empty()) {
                project.remove_image(change.path);
            }
            continue;
        }
        if (image == nullptr) continue;
        // The flag and the tag, and the recorded geometry too: re-seating
        // labels on cropped imagery changes it. Field by field, and only
        // what this step changed.
        const auto put_back = [&](auto ImageEntry::*field) {
            if (other != nullptr && other->*field == state->*field) return;
            image->*field = state->*field;
        };
        put_back(&ImageEntry::hard_negative_source);
        put_back(&ImageEntry::location);
        put_back(&ImageEntry::original_width);
        put_back(&ImageEntry::original_height);
        put_back(&ImageEntry::affine);
        put_back(&ImageEntry::crs_epsg);
        put_back(&ImageEntry::crs_wkt);
    }

    if (step.image_order) {
        project.reorder_images(undo ? step.image_order->before
                                    : step.image_order->after);
    }

    const ListStates& lists = undo ? step.lists_before : step.lists_after;
    if (lists.classes) project.classes = *lists.classes;
    if (lists.descriptions) project.descriptions = *lists.descriptions;
    if (lists.mask_names) project.mask_names = *lists.mask_names;
    if (lists.waypoints) project.waypoints = *lists.waypoints;
    if (lists.next_waypoint_id) {
        project.next_waypoint_id = *lists.next_waypoint_id;
    }
    if (lists.model_review) project.model_review = *lists.model_review;
    // The label id counter is left alone: it only ever rises. Redo makes
    // the labels again from the copies, ids included, and the counter is
    // already past them.
}

}  // namespace

// -- Step -------------------------------------------------------------------------

std::vector<LabelId> Step::label_ids() const {
    std::vector<LabelId> ids;
    ids.reserve(labels.size());
    for (const LabelChange& change : labels) ids.push_back(change.id);
    return ids;
}

bool Step::carries(ProjectList list) const {
    const auto either = [&](auto ListStates::*field) {
        return (lists_before.*field).has_value() ||
               (lists_after.*field).has_value();
    };
    switch (list) {
        case ProjectList::Classes:
            return either(&ListStates::classes);
        case ProjectList::Descriptions:
            return either(&ListStates::descriptions);
        case ProjectList::MaskNames:
            return either(&ListStates::mask_names);
        case ProjectList::Waypoints:
            return either(&ListStates::waypoints);
        case ProjectList::NextWaypointId:
            return either(&ListStates::next_waypoint_id);
        case ProjectList::ModelReview:
            return either(&ListStates::model_review);
    }
    return false;
}

bool Step::is_empty() const {
    return does_nothing() && next_id_before == next_id_after;
}

bool Step::does_nothing() const {
    // The lists first: a sweeping step holds every label, and they are the
    // dear ones to compare.
    if (!(lists_before == lists_after)) return false;
    if (image_order && image_order->before != image_order->after) return false;
    for (const ImageChange& change : images) {
        if (!same_state(change.before, change.after)) return false;
    }
    for (const LabelChange& change : labels) {
        if (!same_state(change.before, change.after)) return false;
    }
    return true;
}

bool Step::forget_images(
    const std::function<bool(const std::string&)>& is_gone) {
    bool went = false;
    size_t kept = 0;
    for (size_t i = 0; i < labels.size(); ++i) {
        LabelChange& change = labels[i];
        const bool before_gone =
            change.before && is_gone(change.before->image_path);
        const bool after_gone =
            change.after && is_gone(change.after->image_path);
        if (before_gone || after_gone) {
            went = true;
            // Each side by itself: a label moved between images has one
            // side on an image that stays, and that side is kept.
            if (before_gone) change.before.reset();
            if (after_gone) change.after.reset();
            if (!change.before && !change.after) continue;
        }
        if (kept != i) labels[kept] = std::move(change);
        ++kept;
    }
    labels.erase(labels.begin() + static_cast<std::ptrdiff_t>(kept),
                 labels.end());

    const size_t images_before = images.size();
    std::erase_if(images, [&](const ImageChange& change) {
        return is_gone(change.path);
    });
    went = went || images.size() != images_before;

    if (image_order) {
        const auto remaining = [&](std::vector<std::string>& order) {
            const size_t count = order.size();
            std::erase_if(order, is_gone);
            return order.size() != count;
        };
        const bool before_shorter = remaining(image_order->before);
        const bool after_shorter = remaining(image_order->after);
        went = went || before_shorter || after_shorter;
        // Nothing left to restore.
        if (image_order->before == image_order->after) image_order.reset();
    }
    return went;
}

// -- the history ----------------------------------------------------------------------

EditHistory::EditHistory(size_t limit) : limit_(limit) {}

std::string EditHistory::undo_name() const {
    return undo_.empty() ? std::string() : undo_.back().name;
}

std::string EditHistory::redo_name() const {
    return redo_.empty() ? std::string() : redo_.back().name;
}

EditHistory::Position EditHistory::position() const {
    return {undo_.size(), undo_.empty() ? 0 : undo_.back().serial};
}

void EditHistory::on_change(std::function<void()> listener) {
    listeners_.push_back(std::move(listener));
}

void EditHistory::changed() {
    // A copy: a listener may add another while it is being told.
    const std::vector<std::function<void()>> listeners = listeners_;
    for (const std::function<void()>& listener : listeners) listener();
}

std::uint64_t EditHistory::turn_token() {
    if (!turn_open_) {
        ++turn_;
        turn_open_ = true;
    }
    return turn_;
}

bool EditHistory::edit(Project& project, std::string_view name,
                       const EditScope& scope,
                       const std::function<void()>& change) {
    Step step;
    step.name = std::string(name);
    step.token = scope.coalesce;

    const std::vector<LabelId> named = scope.all_labels
                                           ? all_label_ids(project)
                                           : ascending(scope.labels);
    step.labels.reserve(named.size());
    for (const LabelId id : named) {
        step.labels.push_back({id, nullptr, nullptr});
    }
    each_held(project, step.labels,
              [&](size_t n, const ImageEntry& image, size_t place,
                  const Label& label) {
                  step.labels[n].before = std::make_shared<const LabelState>(
                      LabelState{image.path, place, label});
              });

    // An image named under two spellings is one image.
    std::unordered_set<std::string> named_images;
    for (const std::string& path : scope.images) {
        std::string key = canonical_path(path);
        if (!named_images.insert(key).second) continue;
        step.images.push_back({key, image_state(project, key), nullptr});
    }
    std::optional<std::vector<std::string>> order_before;
    if (!scope.images.empty()) order_before = image_order(project);

    step.lists_before = list_states(project, scope.lists);
    step.next_id_before = project.next_id;

    change();

    // What the edit made: every id the counter gave out meanwhile and, for
    // a sweep, every label the project holds now.
    std::vector<LabelId> created;
    for (LabelId id = step.next_id_before; id < project.next_id; ++id) {
        created.push_back(id);
    }
    if (scope.all_labels) {
        const std::vector<LabelId> held = all_label_ids(project);
        created.insert(created.end(), held.begin(), held.end());
    }
    for (const LabelId id : ascending(std::move(created))) {
        if (!std::binary_search(named.begin(), named.end(), id)) {
            step.labels.push_back({id, nullptr, nullptr});
        }
    }

    each_held(project, step.labels,
              [&](size_t n, const ImageEntry& image, size_t place,
                  const Label& label) {
                  LabelChange& entry = step.labels[n];
                  const LabelState* before = entry.before.get();
                  if (before != nullptr && before->index == place &&
                      before->image_path == image.path &&
                      before->label == label) {
                      entry.after = entry.before;
                      return;
                  }
                  entry.after = std::make_shared<const LabelState>(
                      LabelState{image.path, place, label});
              });
    for (ImageChange& entry : step.images) {
        entry.after = image_state_after(project, entry.path, entry.before);
    }
    if (order_before) {
        std::vector<std::string> order_after = image_order(project);
        if (*order_before != order_after) {
            step.image_order =
                ImageOrder{std::move(*order_before), std::move(order_after)};
        }
    }
    step.lists_after = list_states(project, scope.lists);
    step.next_id_after = project.next_id;
    return push(std::move(step));
}

bool EditHistory::push(Step step) {
    if (step.is_empty()) return false;
    step.serial = ++serial_;
    if (step.token && !undo_.empty() && undo_.back().token == step.token &&
        undo_.back().name == step.name) {
        Step& top = undo_.back();
        merge(top, step);
        top.serial = step.serial;       // a different state than before
        top_places_serial_ = top.serial;
    } else {
        undo_.push_back(std::move(step));
        while (limit_ != 0 && undo_.size() > limit_) undo_.pop_front();
    }
    redo_.clear();
    changed();
    return true;
}

namespace {

// The places, lowest first, of a step's labels on one image: in its list
// before the step (``gone``: the step took them out of the list or
// changed them there) and after it (``arrived``).
struct ListSides {
    std::vector<size_t> gone;
    std::vector<size_t> arrived;
};
using SidesByImage = std::unordered_map<std::string_view, ListSides>;

// The sides of ``labels`` on every image, or on those ``only`` names.
SidesByImage sides_of(const std::vector<LabelChange>& labels,
                      const std::unordered_set<std::string_view>* only) {
    SidesByImage sides;
    const auto wanted = [only](const std::string& path) {
        return only == nullptr || only->count(path) != 0;
    };
    for (const LabelChange& change : labels) {
        if (change.before && wanted(change.before->image_path)) {
            sides[change.before->image_path].gone.push_back(
                change.before->index);
        }
        if (change.after && wanted(change.after->image_path)) {
            sides[change.after->image_path].arrived.push_back(
                change.after->index);
        }
    }
    for (auto& [path, side] : sides) {
        std::sort(side.gone.begin(), side.gone.end());
        std::sort(side.arrived.begin(), side.arrived.end());
    }
    return sides;
}

// Where a label an edit did not touch stands once the edit is made, from
// where it stood before: the edit took out of the label's image the
// labels at ``gone`` (places in the list before) and put in the labels at
// ``arrived`` (places in the list after), both lowest first. The labels it
// did not touch keep their order.
size_t place_through(size_t place, const std::vector<size_t>& gone,
                     const std::vector<size_t>& arrived) {
    size_t rank =
        place - static_cast<size_t>(
                    std::lower_bound(gone.begin(), gone.end(), place) -
                    gone.begin());              // among the untouched
    for (const size_t taken : arrived) {
        if (taken > rank) break;
        ++rank;
    }
    return rank;
}

// ``state`` at another place in the same list.
std::shared_ptr<const LabelState> moved_to(const LabelState& state,
                                           size_t place) {
    return std::make_shared<const LabelState>(
        LabelState{state.image_path, place, state.label});
}

}  // namespace

// ``later`` happened straight after ``into``: one step for both. What was
// before the first of them stays the "before", what the last of them left
// is the "after".
//
// A label's place is a place in its image's list as that list stood when
// it was recorded, and the joined step's two sides each stand for one
// moment: before ``into``, and after ``later``. A label ``later`` touched
// first was recorded in the list as ``into`` left it, so its place is
// taken back through ``into``; and a label only ``into`` touched was
// recorded as ``into`` left the list, so its place is taken on through
// ``later``. Left as recorded, undoing two removals of labels apart on one
// image put them back out of order (A B C D, A then C removed: A C B D),
// and redoing a removal after an edit put the edited label a place too far
// (Python 2.11.7). Only an image whose list ``into`` or ``later`` took
// labels out of or put labels into needs it: edits in place leave every
// other label where it was.
void EditHistory::merge(Step& into, const Step& later) {
    if (top_places_serial_ != into.serial) {
        top_places_.clear();
        for (size_t n = 0; n < into.labels.size(); ++n) {
            top_places_.emplace(into.labels[n].id, n);
        }
    }

    // Later's first touches, back through into: what into put in goes,
    // what it took out comes back. Worked out before anything is joined.
    std::unordered_set<std::string_view> first_touched;
    for (const LabelChange& change : later.labels) {
        if (change.before && top_places_.count(change.id) == 0) {
            first_touched.insert(change.before->image_path);
        }
    }
    std::vector<std::shared_ptr<const LabelState>> earlier(later.labels.size());
    if (!first_touched.empty()) {
        const SidesByImage into_sides = sides_of(into.labels, &first_touched);
        for (size_t n = 0; n < later.labels.size(); ++n) {
            const LabelChange& change = later.labels[n];
            if (!change.before || top_places_.count(change.id) != 0) continue;
            const auto found = into_sides.find(change.before->image_path);
            if (found == into_sides.end()) continue;
            const ListSides& side = found->second;
            if (side.gone == side.arrived) continue;
            const size_t place = place_through(change.before->index,
                                               side.arrived, side.gone);
            if (place != change.before->index) {
                earlier[n] = moved_to(*change.before, place);
            }
        }
    }

    // Into's results that later left alone, on through later.
    SidesByImage later_sides = sides_of(later.labels, nullptr);
    std::erase_if(later_sides, [](const auto& entry) {
        return entry.second.gone == entry.second.arrived;
    });
    if (!later_sides.empty()) {
        std::unordered_set<LabelId> later_ids;
        later_ids.reserve(later.labels.size());
        for (const LabelChange& change : later.labels) {
            later_ids.insert(change.id);
        }
        for (LabelChange& change : into.labels) {
            if (!change.after || later_ids.count(change.id) != 0) continue;
            const auto found = later_sides.find(change.after->image_path);
            if (found == later_sides.end()) continue;
            const size_t place = place_through(
                change.after->index, found->second.gone, found->second.arrived);
            if (place != change.after->index) {
                change.after = moved_to(*change.after, place);
            }
        }
    }

    for (size_t n = 0; n < later.labels.size(); ++n) {
        const LabelChange& change = later.labels[n];
        const auto [at, fresh] =
            top_places_.try_emplace(change.id, into.labels.size());
        if (fresh) {
            into.labels.push_back(change);
            if (earlier[n]) into.labels.back().before = earlier[n];
        } else {
            into.labels[at->second].after = change.after;
        }
    }

    if (!later.images.empty()) {
        std::unordered_map<std::string, size_t> places;
        for (size_t n = 0; n < into.images.size(); ++n) {
            places.emplace(into.images[n].path, n);
        }
        for (const ImageChange& change : later.images) {
            const auto [at, fresh] =
                places.try_emplace(change.path, into.images.size());
            if (fresh) {
                into.images.push_back(change);
            } else {
                into.images[at->second].after = change.after;
            }
        }
    }

    const auto join = [&](auto ListStates::*field) {
        if ((later.lists_before.*field).has_value() &&
            !(into.lists_before.*field).has_value()) {
            into.lists_before.*field = later.lists_before.*field;
        }
        if ((later.lists_after.*field).has_value()) {
            into.lists_after.*field = later.lists_after.*field;
        }
    };
    join(&ListStates::classes);
    join(&ListStates::descriptions);
    join(&ListStates::mask_names);
    join(&ListStates::waypoints);
    join(&ListStates::next_waypoint_id);
    join(&ListStates::model_review);

    into.next_id_after = later.next_id_after;
    if (later.image_order) {
        if (into.image_order) {
            into.image_order->after = later.image_order->after;
        } else {
            into.image_order = later.image_order;
        }
    }
}

const Step* EditHistory::undo(Project& project) {
    if (undo_.empty()) return nullptr;
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
    apply(project, redo_.back(), true);
    changed();
    return &redo_.back();
}

const Step* EditHistory::redo(Project& project) {
    if (redo_.empty()) return nullptr;
    undo_.push_back(std::move(redo_.back()));
    redo_.pop_back();
    apply(project, undo_.back(), false);
    changed();
    return &undo_.back();
}

void EditHistory::clear() {
    if (undo_.empty() && redo_.empty()) return;
    undo_.clear();
    redo_.clear();
    changed();
}

void EditHistory::forget_images(const std::vector<std::string>& paths) {
    std::unordered_set<std::string> gone;
    for (const std::string& path : paths) gone.insert(canonical_path(path));
    if (gone.empty()) return;
    // Paths are compared in one spelling, whichever a step or the caller
    // wrote them in.
    std::unordered_map<std::string, bool> spelled;
    const auto is_gone = [&](const std::string& path) {
        const auto [at, fresh] = spelled.try_emplace(path, false);
        if (fresh) at->second = gone.count(canonical_path(path)) != 0;
        return at->second;
    };

    // The steps are changed in place, so what was known of the newest
    // one's labels no longer holds.
    top_places_serial_ = 0;
    const auto forget = [&](std::deque<Step>& steps) {
        std::deque<Step> kept;
        for (Step& step : steps) {
            if (step.forget_images(is_gone) && step.does_nothing()) continue;
            kept.push_back(std::move(step));
        }
        const bool dropped = kept.size() != steps.size();
        steps = std::move(kept);
        return dropped;
    };
    const bool undo_dropped = forget(undo_);
    const bool redo_dropped = forget(redo_);
    // Only a step dropped changes what the menu names; one that was kept
    // has its name, its place and its serial as before.
    if (undo_dropped || redo_dropped) changed();
}

}  // namespace geolabeller
