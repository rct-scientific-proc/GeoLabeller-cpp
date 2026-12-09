#pragma once

// The verdicts into the project. The C++ counterpart of the Python app's
// app/model_review/importer.py.
//
// Every chip given a class becomes a label on its image: at the chip's
// centre, with lon/lat through the image's georeferencing where it has
// any, attributed to the current user, and carrying a description that
// says what the model said - "model: vessel 0.97, round3.json" - and,
// after " - ", whatever the file said of the chip in words. Ignored chips
// make no label.
//
// A chip labelled already - a label on its image within the distance, not
// its own - gives its verdict to that label: the label takes the class,
// if different, and the chip is tied to it; unless the chip asks for a new
// label beside it (``as_new``). Ignore on such a chip leaves the label
// alone.
//
// A chip the file's note says was reviewed before, given a new verdict:
// the label it made changes class, is removed for Ignore, or is made for a
// chip ignored before; one re-centred has its label moved.
//
// Every chip given a verdict comes back in VerdictImport::outcomes as the
// note the window writes into the review file (review_outcomes.h);
// nothing is written to the project but the labels. Nothing here is
// undoable by itself: the window wraps apply_verdicts in one history step
// ("Model review import") that carries the labels it creates or changes.

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "core/duplicates.h"
#include "core/json.h"
#include "core/project.h"
#include "core/review_ledger.h"
#include "core/review_source.h"

namespace geolabeller {

// The importer's ImportResult. Its name differs from Python's because
// gt_import.h already has a geolabeller::ImportResult: two classes of one
// name are one class to the linker, and each would destroy the other's.
struct VerdictImport {
    std::int64_t labels_added = 0;
    std::int64_t ignored = 0;
    std::int64_t skipped = 0;           // the image left the project meanwhile
    // class -> labels, in the order each class was first counted (a
    // Counter: the summary's ties keep that order).
    std::vector<std::pair<std::string, std::int64_t>> classes;
    std::vector<LabelId> label_ids;     // made or changed
    std::int64_t labels_changed = 0;    // a second look: class changed...
    std::int64_t labels_removed = 0;    // ...or the label gone, for Ignore
    std::int64_t labels_moved = 0;      // ...or moved, the chip re-centred
    std::int64_t adopted = 0;           // verdicts given to a label already there
    std::int64_t as_new = 0;            // new labels beside one already there
    std::vector<LabelId> changed_ids;
    std::vector<LabelId> removed_ids;
    std::vector<LabelId> as_new_ids;    // spared the duplicate check
    // chip key -> its note, in the order given (a dict).
    std::vector<std::pair<std::int64_t, Verdict>> outcomes;

    // One more label of ``name``.
    void count_class(const std::string& name);
    // "3 labels from round3.json (2 vessel, 1 buoy); 1 ignored; ..." -
    // word for word as the Python app says it.
    std::string summary(const std::string& source) const;
};

// description_for: what the model said, as the label's description, and
// the file's own words on the chip after " - ", when it has any.
std::string description_for(const Chip& chip, const std::string& source);

// _describe: the file's words onto a label already there, once: appended
// after " - " unless the label's description already holds them as a
// segment of its own, whole and case folded.
void describe_label(Label& label, const std::string& description);

// outcome_for: the note for the chip's verdict, as the review file keeps
// it: the centre as the file gave it, what the chip became, the label it
// made or took over, who and when (``stamp``: {"by", "at"} or null).
Verdict outcome_for(const Chip& chip, std::optional<LabelId> label_id,
                    const Json& stamp, const std::string& became);

// _label_for: a label where the chip is, in ``verdict``'s class (the
// class is added to the project when it lacks it). The reference holds
// until the image's labels next change.
Label& label_for(Project& project, ImageEntry& image, const Chip& chip,
                 const std::string& source, const Json& stamp,
                 const std::string& verdict);

// apply_verdicts: add the labels the chips' verdicts call for, and give
// back a note per chip for the review file. ``stamp`` is the attribution,
// {"by", "at"}, or null when no user name is set (identity::stamp).
//
// Chips with no verdict are left alone - unless reviewed before and
// re-centred: the label they made moves. A chip reviewed before given a
// new verdict: the label it made changes class, is removed for Ignore, or
// is made for a chip ignored before. A chip labelled already gives its
// verdict to the nearest label, or makes a new one beside it when it asks
// to.
VerdictImport apply_verdicts(Project& project, const std::vector<Chip>& chips,
                            const std::string& source, const Json& stamp);

// name_kept_labels: after the duplicates are settled (core/duplicates.h), a
// chip whose new label went as a duplicate of one already here - the
// setting, or the user in its window, keeping the label already here - is
// noted as having that label, the one kept (3.0.0: its note named the label
// removed). ``overlaps`` are the pairs the settling found (find_overlaps of
// the new labels, before it ran, or the window's answers), ``removed_new``
// the new labels it removed. A kept label gone too - another new label kept
// over it - leaves the note as it was. The note still says the chip's
// verdict: where the label kept is of another class, the note does not stand
// and the chip is labelled already by that label. How many notes changed.
std::int64_t name_kept_labels(VerdictImport& result, const Project& project,
                              const std::vector<Overlap>& overlaps,
                              const std::vector<LabelId>& removed_new);

// The undo step of Model Review's Import.
inline constexpr const char* kReviewImportStepName = "Model review import";

}  // namespace geolabeller
