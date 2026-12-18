#pragma once

// The Model Review window's rules that are logic and not widgets: what an
// import has to do for a chip, which chips a Show: entry lists, the old
// project memory moved into a file, the chip seated on its label, and the
// Details panel's words. Ported from the Python app's
// app/model_review/window.py (pending, effective_verdict, _passes,
// _made_after, _migrate_memory, _seat, _at_its_place, _place_labels,
// _note_places, refresh_earlier, record_outcomes, rename_verdicts) and
// detail.py (standing_of, length_text), so the window (Phase 16) only
// draws and asks.

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/project.h"
#include "core/review_ledger.h"
#include "core/review_outcomes.h"
#include "core/review_source.h"

namespace geolabeller {

// pending: has an import something to do for the chip - a verdict given
// here, or a chip reviewed before re-centred (its label moves). One that
// made no label has nothing to move.
bool pending(const Chip& chip);

// effective_verdict: the class an import gives the chip - its verdict, or
// what it became in an earlier round; nullopt for neither.
std::optional<std::string> effective_verdict(const Chip& chip);

// _passes: does the chip belong on the Show: list's ``standing`` -
// "reviewed", "changed", "already", "labelled:<class>", "todo",
// "labelled", "ignored", or anything else (nullopt: All) for every chip.
// A chip reviewed in an earlier round counts by what it became - unless
// given a new verdict here.
bool passes(const Chip& chip, const std::optional<std::string>& standing);

// datetime.fromisoformat(text) as Python 3.14's C datetime module reads it
// (the app's; Lib/_pydatetime.py reads some texts otherwise), as the
// instant it names: microseconds since 0001-01-01T00:00:00 UTC, a time
// with no zone taken as UTC. nullopt where Python raises ValueError.
std::optional<std::int64_t> iso_instant(std::string_view text);

// _made_after: was the label created after the note was written - both
// times known and readable (the label's attribution "created", the note's
// "at")? An import's label carries its note's own stamp, so is never after
// it.
bool made_after(const Label& label, const Verdict& note);

// What _migrate_memory found in the project's old memory.
struct MigratedMemory {
    // The notes for the file, {chip key: note}, in the order taken.
    std::vector<std::pair<std::int64_t, Verdict>> moved;
    // The entry each of those came from: {chip key: its place in the
    // memory}, in the same order (Python's _moving).
    std::vector<std::pair<std::int64_t, size_t>> moving;
    // The entries whose notes the file holds already (Python's
    // _moved_before, by place in the memory): a project not saved after
    // its memory moved. They go at once (drop_moved_memory).
    std::vector<size_t> held;
};

// _holds: does the file's note on a chip say what an entry of the old
// memory says - the same verdict, label, person, and time when it has a
// person: the entry has been moved into the file already.
bool memory_held(const Verdict& note, const Verdict& entry);

// _migrate_memory's pairing: the project's old memory (formats 5.0 to 5.2)
// answering for chips the file has no note on. Each chip takes an entry's
// note, the best matches first - the chip's group, then the class the
// model called it, then the nearest, then the chip's key - and one entry
// answers for one chip. Each chip that took one has it as ``earlier``,
// with the file the verdict was given in (3.0.0). Then each chip the file
// has a note on, in turn, takes the first entry by the same order that is
// not taken and that it holds (memory_held): ``held``.
MigratedMemory migrate_memory(std::vector<Chip>& chips, const std::vector<Verdict>& memory,
                              double tolerance);

// The last of _note_places (from 3.0.0 they are kept until moved): the
// entries the file now holds go from the project's memory - those it held
// already, and, once ``written``, those moved in - and the rest stay, to be
// written back at every save until their own file is opened. The places
// are the memory's as ``migrated`` was found in it. How many went.
size_t drop_moved_memory(std::vector<Verdict>& memory, const MigratedMemory& migrated,
                         bool written);

// What the seat rule needs of the window: the chips held for this session
// only (keys), the Import Options distance, and the chip size in pixels.
struct SeatSettings {
    double reach = 10.0;        // labelled.default_distance()
    double chip_px = 224.0;     // the chip size spin box
};

// _at_its_place: is the label the chip's note names this chip's - "place"
// when within ``reach`` of the position the note stores, else "chip" when
// within a chip's width of the anchor (and not created after the note was
// written), else "" - not this chip's.
std::string at_its_place(const Chip& chip, const Label& label,
                         const SeatSettings& settings);

// _seat: the chip against the file's note on it. A verdict that is what the
// chip became is no verdict; one that differs stays, a class change to
// import. The chip is seated where its label is - the anchor a move is
// measured from - when the label is not there already. A note whose label
// is gone no longer stands: the chip is plain again, measured from the
// file's centre. ``borrowed`` is the window's set of chip keys whose
// label is held for this session only.
void seat_chip(Chip& chip, const Project& project, std::set<std::int64_t>& borrowed,
               const SeatSettings& settings);

// What refresh_earlier found, for the window to act on.
struct EarlierRefresh {
    size_t gone = 0;            // chips dropped: their image left the project
    std::string note;           // "N chips whose image left the project dropped."
    std::vector<std::int64_t> moved;    // chips seated somewhere new (keys)
    bool near_changed = false;  // mark_near: a chip's labelled-already changed
    bool standing_changed = false;      // (key, reviewed before, verdict) changed
};

// refresh_earlier's logic: the chips against the project as it stands - a
// note's label found, or gone; and the labels within ``labelled_px`` of
// each chip, which make it labelled already. Chips whose image left the
// project are dropped from ``chips``. The grid's rebuild is the window's.
EarlierRefresh refresh_earlier(std::vector<Chip>& chips, const Project& project,
                               std::set<std::int64_t>& borrowed,
                               const SeatSettings& settings, double labelled_px);

// _place_labels: each note takes its label's position as it stands
// whenever the file is written - only a note whose chip holds that label
// (seated on it, or given it by the import being noted), and not one held
// for this session only (``borrowed``). In Python every note written is
// its chip's own ``earlier`` object, so the chip's note takes the place
// too: here the chip's copy is set alongside.
void place_labels(ReviewNotes& notes, std::vector<Chip>& chips,
                  const std::set<std::int64_t>& borrowed, const Project& project);

// _note_places' choice: the notes an open writes - those moved in from the
// project's old memory (``moved``; each as its chip's note stands now,
// which the seat may have given a place), then every note the file stores
// no place for (``places``: chip key -> the note's label_x / label_y as
// read) whose chip took a label.
ReviewNotes notes_to_place(const std::vector<Chip>& chips,
                           const std::vector<std::pair<std::int64_t, Verdict>>& moved,
                           const std::unordered_map<std::int64_t,
                                                    std::pair<std::optional<double>,
                                                              std::optional<double>>>&
                               places);

// record_outcomes' chip side: an import went through, and each chip takes
// its note - reviewed now, its verdict spent, holding the label the import
// made or gave it.
void take_outcomes(std::vector<Chip>& chips,
                   const std::vector<std::pair<std::int64_t, Verdict>>& notes,
                   std::set<std::int64_t>& borrowed);

// rename_verdicts' chip side: the verdicts in hand that say ``old_name``
// say ``new_name``, and so do the notes; the notes renamed, to be written
// back.
ReviewNotes rename_verdicts(std::vector<Chip>& chips, const std::string& old_name,
                            const std::string& new_name);

// standing_of: what the chip is, in a few words - its verdict, what it
// became before, that it is labelled already, or nothing yet.
std::string standing_of(const Chip& chip);

// length_text: the length between two source-pixel points as the Measure
// tool says it - metres by the image's georeferencing and pixels, or
// pixels alone when there is none or it cannot be used. ``image`` may be
// null.
std::string length_text(const ImageEntry* image, std::array<double, 2> p1,
                        std::array<double, 2> p2);

}  // namespace geolabeller
