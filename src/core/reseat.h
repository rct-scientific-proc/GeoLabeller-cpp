#pragma once

// Re-seating labels on imagery whose files changed size: the logic of the
// Python app's app/reseat.py.
//
// A project shared with someone whose copies of the same GeoTIFFs were
// cropped - columns cut from the left and the right at widths nobody
// wrote down, the georeferencing updated to match - puts every label and
// mask a fixed number of pixels off. What the project records is enough
// to put them right: each image's size, affine and CRS as they were, and
// each label's latitude and longitude.
//
// Tiers, by what the file's header says against the record:
//
//   shift    the same CRS, pixel size and rotation, the origin moved by a
//            whole number of pixels - or not at all, for a crop on the
//            right or the bottom only: every label and mask moves by that
//            offset, labels now off the image are dropped, and nothing
//            else is lost.
//   regrid   the pixel size or the rotation changed: each label is placed
//            from its latitude and longitude; masks, painted on the old
//            pixels, are dropped.
//   same     the file matches the record: its size, and where it lies.
//   unknown  nothing to go by: no georeferencing on one side or the
//            other, or a file that cannot be read.
//
// Without a recorded affine the labels themselves say: placed from their
// latitude and longitude on the file, they should all land the same whole
// number of pixels from where they were recorded. That consensus is the
// offset; a spread means a regrid.

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "core/file_header.h"
#include "core/project.h"

namespace geolabeller {

enum class ReseatKind {
    Same,
    Shift,
    Regrid,
    Unknown,
    Declined,       // a regrid the user said no to
};

// The Python app's word for a tier: "same", "shift", "regrid", "unknown",
// "declined".
const char* reseat_kind_name(ReseatKind kind);

// How far from a whole pixel an offset may lie and still be a shift.
inline constexpr double kReseatTolerancePx = 0.05;
// Relative: "the same pixel size".
inline constexpr double kReseatScaleTolerance = 1e-6;
// How many files the offer after a project opens reads, to say what Yes
// does (reseat_offer_question's ``plans``).
inline constexpr int kReseatOfferLooks = 20;

// A header from what an opened file holds: a transform that is the
// identity (within 1e-5 on every coefficient, as the Python app's affine
// library has it) is no georeferencing.
FileHeader header_of(int width, int height,
                     const std::optional<std::array<double, 6>>& transform,
                     const CrsKey& crs);

// The length of one pixel's step along a row, in the CRS's units; 0 for a
// file without georeferencing.
double pixel_size(const FileHeader& header);

// Where a label goes.
struct ReseatMove {
    LabelId id = 0;
    double x = 0.0;
    double y = 0.0;
};

// What re-seating one image comes to.
struct ReseatPlan {
    std::string path;
    std::string name;
    ReseatKind kind = ReseatKind::Unknown;
    std::optional<FileHeader> header;
    int old_width = 0;
    int old_height = 0;
    double old_pixel_size = 0.0;
    std::int64_t dx = 0;        // columns cut from the left (negative: added)
    std::int64_t dy = 0;        // rows cut from the top
    std::vector<ReseatMove> moves;      // in the order of the image's labels
    std::vector<LabelId> dropped;       // labels off the image
    int masks_moved = 0;
    int masks_lost = 0;
    // Entries of the project's old Model Review memory moved with the
    // image, counted as the plan is applied (Session::apply_reseat_plans).
    std::int64_t memory_moved = 0;
    std::string reason;         // why not, for Unknown

    // True for a shift or a regrid: applying it changes the project.
    bool changes() const;
    // A regrid the user would not have. Any other plan stays as it is.
    void decline();
    // One line for the report.
    std::string describe() const;
};

// Is the file what the project recorded: its size and, where the record
// and the file both carry georeferencing, its place - the recorded grid
// with its origin less than a pixel from where it was, on both axes?
//
// Less than a pixel is still the same place: a half-pixel convention or a
// sub-pixel correction must not raise a question after every Open. From a
// pixel upwards the tiers decide. Without an affine and a CRS on both
// sides there is nothing to tell a place by, and the size decides. The
// CRS itself is not compared here; the tiers do that.
//
// Arithmetic only (no PROJ): safe on any thread.
bool matches_record(const ImageEntry& image, const FileHeader& header);

// What re-seating ``image`` on the file ``header`` describes calls for;
// nullopt for a file that could not be read. Uses PROJ for a regrid and
// for the labels' consensus: call it on the thread that owns the project.
ReseatPlan plan_reseat(const ImageEntry& image,
                       const std::optional<FileHeader>& header);

// Is this file a crop of the project's image: the same grid, its origin
// a whole number of pixels into the recorded extent, and the whole of it
// within that extent (a pixel of slack)?
bool is_cropped_version(const ImageEntry& image, const FileHeader& header);

// Move the labels and masks, drop what is off the image, record the
// file's size and georeferencing. Nothing happens for a plan that does
// not change anything, or whose image is no longer in the project. A mask
// whose runs cannot be read is kept as stored.
//
// The project's old Model Review memory (Project::model_review) remembers
// chips by their pixel centre on an image named by its file name: the
// entries for this image's file name move with it - by the offset, or
// through the recorded and the new georeferencing. Returns how many moved,
// for the plan's memory_moved (the Python app counts them onto the plan).
std::int64_t apply_reseat(Project& project, const ReseatPlan& plan);

// The question after a project opens: ``count`` images are not what the
// project recorded, ``labelled`` of them with labels. It says what Yes
// does and, where ``plans`` (those of the labelled images the caller
// looked at) come to one whole-pixel offset, by how much: the number is
// what lets the user tell another cut of the scene, where Yes is right,
// from the same pixels with corrected georeferencing, where it is No.
std::string reseat_offer_question(size_t count, size_t labelled,
                                  const std::vector<ReseatPlan>& plans = {});

// The question before labels are placed by latitude and longitude.
std::string reseat_regrid_question(const std::vector<ReseatPlan>& plans);

// A line per image that changed or could not be re-seated, the ones that
// match the record folded into one line at the end.
std::string reseat_report(const std::vector<ReseatPlan>& plans);

// One line for the status bar.
std::string reseat_summary(const std::vector<ReseatPlan>& plans);

// The images whose file is not what the project recorded (matches_record):
// every image with a recorded size, or with ``labelled_only`` the
// labelled ones - the look after a project opens, which must not become a
// read of every file. A file ``read_header`` cannot read is not listed.
// ``should_stop`` is asked before each image; true ends the look with
// what was found so far. Arithmetic only, as matches_record: it may run
// off the UI thread while the project is not being changed.
std::vector<std::string> mismatched_paths(
    const Project& project, const HeaderReader& read_header,
    const std::function<bool()>& should_stop = {}, bool labelled_only = false);

}  // namespace geolabeller
