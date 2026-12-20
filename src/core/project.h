#pragma once

// The project: images, the labels on them, classes, waypoints and display
// settings. The C++ counterpart of the Python app's app/labels.py, and it
// holds every field that file format 5.4 carries - also the ones only the
// Snippet Editor edits (masks, headings, sizes, ratings, reviews), so a
// project opened and saved here loses nothing the Python app wrote.

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "core/display_settings.h"
#include "core/geo.h"
#include "core/group_splits.h"
#include "core/json.h"
#include "core/review_ledger.h"

namespace geolabeller {

using LabelId = std::int64_t;

// A label's review, from the Snippet Editor. Rejected labels stay in the
// project and are left out of the exports.
inline constexpr const char* kReviewAccepted = "accepted";
inline constexpr const char* kReviewRejected = "rejected";
inline constexpr const char* kReviewRecheck = "recheck";

// The attribution key of a rating accepted from Suggest Confidence
// Ratings and not corrected: {"by": "model", "at": ...}. A rating given
// by hand takes it away.
inline constexpr const char* kSuggestedKey = "confidence_suggested";

// ``value`` if it is a rating (a whole number 1-5), else 0: unset.
int valid_confidence(const Json& value);
// ``value`` if it is a review status, else "": unreviewed.
std::string valid_review(const Json& value);

struct Label {
    LabelId id = 0;
    std::string class_name;

    // Where it is on its image, in pixels: column and row, fractions
    // allowed, (0, 0) the image's top-left corner.
    double pixel_x = 0.0;
    double pixel_y = 0.0;

    // Where it is on the ground. Both unset for a label whose file gave it
    // no ground position; ImageEntry::ground_of then answers from the
    // image's georeferencing.
    std::optional<double> lon;
    std::optional<double> lat;

    std::string unique_id;      // this label alone
    std::string object_id;      // shared by the labels linked as one object

    std::optional<double> length_m;
    std::optional<double> width_m;

    // Free text about this view of the object. Per label, never copied
    // across a linked object.
    std::string description;

    // The heading drawn in the Snippet Editor: the drawn vector's angle in
    // stored-pixel space (radians), and as a true-north heading (degrees
    // clockwise); derived = propagated from a linked label, not drawn.
    std::optional<double> orientation_px_rad;
    std::optional<double> orientation_deg;
    bool orientation_derived = false;

    int confidence = 0;         // 1-5, or 0 until someone rates it
    std::string review;         // "", accepted, rejected, recheck

    // Who did what: {field: {"by", "at"}}.
    Json attribution = Json::object();

    // The masks painted in the Snippet Editor. Not edited here; kept as
    // read and written back untouched.
    Json masks = Json::array();

    // The readable name of the linked object. Always the same on every
    // label sharing an object_id: only Project::set_group_id changes it.
    std::string group_id;

    // Every field the same. The edit history asks, to tell whether an
    // edit changed a label.
    bool operator==(const Label&) const = default;
};

struct Waypoint {
    std::int64_t id = 0;
    std::string name;
    double lat = 0.0;
    double lon = 0.0;
    bool operator==(const Waypoint&) const = default;
};

// The HDF5 export writes its sliding-window negatives under a class of
// this name. A label class of the same name would come out as a second
// class the reader of an exported dataset cannot tell from the first, so
// the name is refused wherever a class is named.
inline constexpr const char* kReservedClass = "hard_negative";
inline constexpr const char* kReservedClassTitle = "Reserved class name";
// What is said when it is refused.
std::string reserved_class_text();

// One image and the labels on it.
struct ImageEntry {
    std::string path;           // canonical (canonical_path.h)
    std::string name;           // file name without extension
    std::string group;          // "folder/subfolder"
    std::vector<Label> labels;

    int original_width = 0;
    int original_height = 0;

    // {extension: reader name}, e.g. {"tif": "default"}. Empty = default.
    Json reader = Json::object();

    // Pixel -> CRS coordinates: x = a*col + b*row + c, y = d*col + e*row + f.
    std::optional<std::array<double, 6>> affine;
    std::optional<int> crs_epsg;
    std::string crs_wkt;        // only when the CRS has no EPSG code

    bool hard_negative_source = false;
    std::string location;       // free-text tag, e.g. "New York Area"

    CrsKey crs_key() const;
    // True when a pixel can be given a place on the ground.
    bool georeferenced() const;

    // nullopt without georeferencing, or for a pixel that is nowhere on
    // the ground.
    std::optional<LatLon> pixel_to_latlon(double pixel_x, double pixel_y) const;
    // (column, row), fractions allowed; nullopt without georeferencing.
    std::optional<std::array<double, 2>> latlon_to_pixel(double lat,
                                                         double lon) const;
    // A label's place on the ground: its own when it has one, else where
    // its pixel falls by this image's georeferencing, else nullopt.
    // Whoever needs a label's ground place asks here.
    std::optional<LatLon> ground_of(const Label& label) const;

    struct Corners {
        LatLon top_left, top_right, bottom_right, bottom_left;
    };
    std::optional<Corners> corners() const;

    Label* find(LabelId id);
    const Label* find(LabelId id) const;

    // Every field the same, the labels included.
    bool operator==(const ImageEntry&) const = default;
};

class Project {
public:
    Project() = default;
    Project(const Project&) = delete;
    Project& operator=(const Project&) = delete;
    Project(Project&&) = default;
    Project& operator=(Project&&) = default;

    std::vector<std::string> classes;
    std::vector<std::string> descriptions;      // presets for new labels
    std::vector<std::string> mask_names;        // presets, Snippet Editor
    std::vector<Waypoint> waypoints;
    DisplayByGroup display_settings;
    // Which set each group's images are for - train, validate or test -
    // by project group path (format 5.4): only groups that say something
    // of their own; sub-groups inherit (core/group_splits.h). For the
    // software that trains on the project's labels.
    SplitsByGroup group_splits;
    LabelId next_id = 1;
    std::int64_t next_waypoint_id = 1;

    // Model Review's memory as projects of formats 5.0 to 5.2 kept it
    // (core/review_ledger.h): one Verdict per chip of the model team's
    // mistakes that a person looked at. The review window moves each entry
    // into the review file its chip is in as that file is opened, and the
    // entry goes from here once the file holds it (Session::
    // drop_review_memory). Until then it is written back at every save
    // (from 3.0.0: they are kept until moved). A Rename Class renames what an entry became,
    // a re-seat moves the entries on its image, and Combine keeps both
    // projects' entries.
    std::vector<Verdict> model_review;

    // -- images, in the order they were added -------------------------------
    const std::vector<std::unique_ptr<ImageEntry>>& images() const {
        return images_;
    }
    size_t image_count() const { return images_.size(); }
    ImageEntry* image(std::string_view path);
    const ImageEntry* image(std::string_view path) const;
    bool has_image(std::string_view path) const {
        return image(path) != nullptr;
    }

    // The entry for ``path``, made if it is not there yet. The transform
    // is taken only when the entry has none.
    ImageEntry& add_image(std::string_view path, std::string_view name,
                          std::string_view group = {}, int width = 0,
                          int height = 0);
    // Put a whole entry in (a load, an undo); ``position`` = where in the
    // order, or at the end. Replaces nothing: false if the path is taken.
    bool insert_image(std::unique_ptr<ImageEntry> entry,
                      std::optional<size_t> position = std::nullopt);
    // Take an image and all its labels out. The entry, or null.
    std::unique_ptr<ImageEntry> remove_image(std::string_view path);
    // Where ``path`` sits in the order; image_count() when it is not there.
    size_t image_position(std::string_view path) const;
    // Re-key an image to a new path, labels riding along. False when the
    // entry is unknown or the new path is another image's.
    bool relocate_image(std::string_view old_path, std::string_view new_path);
    // Put the images in ``order`` (an undo returns a restored entry to its
    // place); any not named keep their relative order after those that are.
    void reorder_images(const std::vector<std::string>& order);
    void update_image_group(std::string_view path, std::string_view group);
    void set_hard_negative_source(std::string_view path, bool flagged);

    // -- classes ------------------------------------------------------------------
    bool add_class(std::string_view name);
    // The class and every label of it.
    void remove_class(std::string_view name);
    // ``old_name`` becomes ``new_name`` on the list, on every label and in
    // what the old review memory says a chip became (what the model called
    // it is the model's own word and stays); a name already on the list
    // merges the two. How many labels changed.
    int rename_class(std::string_view old_name, std::string_view new_name);

    // -- labels -------------------------------------------------------------------
    struct Found {
        ImageEntry* image = nullptr;
        Label* label = nullptr;
        explicit operator bool() const { return label != nullptr; }
    };
    Found find_label(LabelId id);
    // The image a label is on, or null. The lookup alone: find_label goes
    // on to walk that image's list for the label itself.
    const ImageEntry* image_of_label(LabelId id) const;
    size_t label_count() const;

    // A new label on ``image_path`` (the image is added if need be).
    // The reference holds until the image's labels next change.
    Label& add_label(std::string_view class_name, double pixel_x,
                     double pixel_y, std::optional<double> lon,
                     std::optional<double> lat, std::string_view image_name,
                     std::string_view image_group, std::string_view image_path,
                     std::string_view description = {});
    // Put a whole label on an image as it is (an import, an undo): its id
    // is kept, and the counter moves past it.
    Label& put_label(std::string_view image_path, Label label);
    // Somewhere else on its own image, or - given another image's path -
    // onto that image. False when there is no such label.
    bool move_label(LabelId id, double pixel_x, double pixel_y,
                    std::optional<double> lon, std::optional<double> lat,
                    std::string_view image_path = {},
                    std::string_view image_name = {},
                    std::string_view image_group = {});
    void remove_label(LabelId id);
    // Many labels at once: each image's list is rebuilt once, however many
    // of its labels go. Ids the project does not have are passed over.
    void remove_labels(const std::vector<LabelId>& ids);
    // Put whole labels onto an image at places in its list (an undo):
    // {place, label} in ascending order of place, none of them a label the
    // project already has. Each lands at its place, or at the end of the
    // list when the list is shorter; two given one place keep the order
    // they are given in. False, and nothing put, without such an image.
    bool insert_labels(std::string_view image_path,
                       std::vector<std::pair<size_t, Label>> labels);
    // Every label gone; images, classes and the id counter stay.
    void clear_labels();

    // -- linked objects --------------------------------------------------------
    // The two labels become one object. The object_id used; "" when either
    // label is not there.
    std::string link_labels(LabelId first, LabelId second);
    // Out of its object: a new object_id of its own, and no group name.
    void unlink_label(LabelId id);
    // The group name on the label's whole object. The ids changed.
    std::vector<LabelId> set_group_id(LabelId id, std::string_view group_id);
    // Every label of the same object as ``id`` (itself included), when
    // there are two or more; else none.
    std::vector<Found> linked_labels(LabelId id);
    // The ids of the labels sharing ``object_id``, ascending.
    std::vector<LabelId> object_label_ids(const std::string& object_id) const;
    // How many labels share the object of label ``id`` (1 = not linked).
    size_t object_size(const std::string& object_id) const;

    // -- waypoints ----------------------------------------------------------------
    Waypoint& add_waypoint(double lat, double lon, std::string_view name = {});
    Waypoint* waypoint(std::int64_t id);
    bool remove_waypoint(std::int64_t id);
    bool rename_waypoint(std::int64_t id, std::string_view name);

    // After the images or their labels were changed from outside (a load,
    // an undo): bring the lookups up to date.
    void rebuild_index();

private:
    void index_label(const Label& label, const std::string& image_path);
    void unindex_label(const Label& label);
    void index_object(const Label& label);
    void unindex_object(const Label& label);
    void apply_group_id(const std::string& object_id,
                        const std::string& group_id);

    std::vector<std::unique_ptr<ImageEntry>> images_;
    std::unordered_map<std::string, ImageEntry*> by_path_;
    std::unordered_map<LabelId, std::string> label_image_;
    std::unordered_map<std::string, std::unordered_set<LabelId>> by_object_;
};

// Every mask name actually painted in the project, first seen first.
std::vector<std::string> mask_names_in_use(const Project& project);

}  // namespace geolabeller
