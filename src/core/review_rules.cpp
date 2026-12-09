#include "core/review_rules.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

#include "core/geo.h"
#include "core/hypot.h"
#include "core/python_text.h"
#include "core/review_labelled.h"

namespace geolabeller {

namespace {

const Label* label_by_id(const Project& project, LabelId id,
                         const ImageEntry** on = nullptr) {
    const ImageEntry* image = project.image_of_label(id);
    if (image == nullptr) return nullptr;
    if (on != nullptr) *on = image;
    return image->find(id);
}

Chip* chip_by_key(std::vector<Chip>& chips, std::int64_t key) {
    for (Chip& chip : chips) {
        if (chip.key == key) return &chip;
    }
    return nullptr;
}

// notes[key] = note: a key already there keeps its place.
template <typename Value>
void put(std::vector<std::pair<std::int64_t, Value>>& notes, std::int64_t key,
         Value note) {
    for (auto& [have, value] : notes) {
        if (have == key) {
            value = std::move(note);
            return;
        }
    }
    notes.emplace_back(key, std::move(note));
}

// -- datetime.fromisoformat ---------------------------------------------------
//
// CPython's C parser (Modules/_datetimemodule.c: datetime_fromisoformat
// and the functions it calls), which is the one the app runs. It is not
// Lib/_pydatetime.py, which reads some texts otherwise: a separator with
// no time after it, a character before "Z", a fraction with no decimal
// mark, a zone's minutes past 59. Like the C, it reads the text's UTF-8
// bytes as though a NUL followed them.
// tests/oracle/make_review_rules_fixtures.py checks it against the C module
// on thousands of texts.

struct BadIso {};

// The text's bytes, and the NUL a C string has after them.
class IsoBytes {
public:
    explicit IsoBytes(std::string_view text) : text_(text) {}
    unsigned char operator[](size_t i) const {
        return i < text_.size() ? static_cast<unsigned char>(text_[i]) : 0;
    }
    size_t size() const { return text_.size(); }

private:
    std::string_view text_;
};

bool digit(unsigned char c) { return c >= '0' && c <= '9'; }

// parse_digits: ``n`` digits from ``p`` onto ``value``; false at one that
// is not a digit.
bool parse_digits(const IsoBytes& s, size_t& p, int& value, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = s[p++];
        if (!digit(c)) return false;
        value = value * 10 + (c - '0');
    }
    return true;
}

bool is_leap(int year) {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}

int days_in_month(int year, int month) {
    static const int days[] = {0, 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return month == 2 && is_leap(year) ? 29 : days[month];
}

int days_before_month(int year, int month) {
    int days = 0;
    for (int m = 1; m < month; ++m) days += days_in_month(year, m);
    return days;
}

// ymd_to_ord: 0001-01-01 is day 1.
std::int64_t ordinal(int year, int month, int day) {
    const std::int64_t y = year - 1;
    return y * 365 + y / 4 - y / 100 + y / 400 + days_before_month(year, month) + day;
}

struct Ymd {
    int year = 0;
    int month = 0;
    int day = 0;
};

// ord_to_ymd, for an ordinal of 1 or more.
Ymd from_ordinal(std::int64_t n) {
    constexpr std::int64_t k400 = 146097;   // days in 400 years
    constexpr std::int64_t k100 = 36524;
    constexpr std::int64_t k4 = 1461;
    --n;
    const std::int64_t n400 = n / k400;
    n %= k400;
    const std::int64_t n100 = n / k100;
    n %= k100;
    const std::int64_t n4 = n / k4;
    n %= k4;
    const std::int64_t n1 = n / 365;
    n %= 365;
    Ymd out;
    out.year = static_cast<int>(n400 * 400 + 1 + n100 * 100 + n4 * 4 + n1);
    if (n1 == 4 || n100 == 4) {
        // The last day of a leap year.
        out.year -= 1;
        out.month = 12;
        out.day = 31;
        return out;
    }
    out.month = 1;
    while (out.month < 12 &&
           days_before_month(out.year, out.month + 1) <= static_cast<int>(n)) {
        ++out.month;
    }
    out.day = static_cast<int>(n) - days_before_month(out.year, out.month) + 1;
    return out;
}

// iso_to_ymd: a week date's year, month and day.
Ymd from_week(int iso_year, int week, int day) {
    if (iso_year < 1 || iso_year > 9999) throw BadIso();
    if (week <= 0 || week >= 53) {
        bool out_of_range = true;
        if (week == 53) {
            // 53 weeks: a year that starts on a Thursday, or a leap year
            // that starts on a Wednesday.
            const std::int64_t first_weekday = (ordinal(iso_year, 1, 1) + 6) % 7;
            if (first_weekday == 3 || (first_weekday == 2 && is_leap(iso_year))) {
                out_of_range = false;
            }
        }
        if (out_of_range) throw BadIso();
    }
    if (day <= 0 || day >= 8) throw BadIso();
    // iso_week1_monday
    const std::int64_t first_day = ordinal(iso_year, 1, 1);
    const std::int64_t first_weekday = (first_day + 6) % 7;
    std::int64_t week1_monday = first_day - first_weekday;
    if (first_weekday > 3) week1_monday += 7;
    return from_ordinal(week1_monday + (week - 1) * 7 + (day - 1));
}

// _find_isoformat_datetime_separator: where the date ends; -1 for none.
std::ptrdiff_t find_separator(const IsoBytes& s) {
    const size_t length = s.size();
    if (length == 7) return 7;
    if (s[4] == '-') {
        if (s[5] == 'W') {
            if (length < 8) return -1;
            if (length > 8 && s[8] == '-') {
                if (length == 9) return -1;
                if (length > 10 && digit(s[10])) return 8;
                return 10;
            }
            return 8;
        }
        return 10;
    }
    if (s[4] == 'W') {
        size_t index = 7;
        while (index < length && digit(s[index])) ++index;
        if (index < 9) return static_cast<std::ptrdiff_t>(index);
        return index % 2 == 0 ? 7 : 8;
    }
    return 8;
}

// parse_isoformat_date: the date in the first ``length`` bytes.
Ymd parse_date(const IsoBytes& s, size_t length) {
    Ymd date;
    size_t p = 0;
    if (!parse_digits(s, p, date.year, 4)) throw BadIso();
    const bool uses_separator = s[p] == '-';
    if (uses_separator) ++p;
    if (s[p] == 'W') {
        ++p;
        int week = 0;
        int day = 0;
        if (!parse_digits(s, p, week, 2)) throw BadIso();
        if (p < length) {
            if (uses_separator && s[p++] != '-') throw BadIso();
            if (!parse_digits(s, p, day, 1)) throw BadIso();
        } else {
            day = 1;
        }
        return from_week(date.year, week, day);
    }
    if (!parse_digits(s, p, date.month, 2)) throw BadIso();
    if (uses_separator && s[p++] != '-') throw BadIso();
    if (!parse_digits(s, p, date.day, 2)) throw BadIso();
    return date;
}

// parse_hh_mm_ss_ff: HH[:?MM[:?SS[{.,}f...]]] from ``p`` up to ``end``,
// into hours, minutes, seconds and microseconds. -3 or -4 where it cannot
// be read; 0 when the text ends there, 1 when it does not.
int parse_clock(const IsoBytes& s, size_t p, size_t end, std::array<int, 4>& parts) {
    parts = {0, 0, 0, 0};
    bool has_separator = true;
    for (size_t i = 0; i < 3; ++i) {
        if (!parse_digits(s, p, parts[i], 2)) return -3;
        const unsigned char c = s[p++];
        if (i == 0) has_separator = c == ':';
        if (p >= end) {
            if (c == '.' || c == ',') return -3;    // a decimal mark, no digits
            return c != 0 ? 1 : 0;
        }
        if (has_separator && c == ':') {
            if (i == 2) return -4;
            continue;
        }
        if (c == '.' || c == ',') {
            if (i < 2) return -3;                   // on the hour or minute
            break;
        }
        if (!has_separator) {
            --p;            // HHMMSS: the character is the next field's
        } else {
            return -4;
        }
    }
    // The fraction: up to six digits read, any more skipped.
    const size_t to_parse = std::min<size_t>(end - p, 6);
    if (!parse_digits(s, p, parts[3], to_parse)) return -3;
    static const int correction[] = {100000, 10000, 1000, 100, 10};
    if (to_parse >= 1 && to_parse < 6) parts[3] *= correction[to_parse - 1];
    while (digit(s[p])) ++p;
    return s[p] != 0 ? 1 : 0;
}

struct IsoTime {
    std::array<int, 4> clock{};
    std::int64_t offset_us = 0;     // east of UTC
};

// parse_isoformat_time: the time from ``start`` to the end of the text.
IsoTime parse_time(const IsoBytes& s, size_t start, size_t end) {
    // The first "Z", "+" or "-" starts the zone.
    size_t zone = start;
    do {
        const unsigned char c = s[zone];
        if (c == 'Z' || c == '+' || c == '-') break;
    } while (++zone < end);
    IsoTime time;
    const int read = parse_clock(s, start, zone, time.clock);
    if (read < 0) throw BadIso();
    if (zone == end) {
        if (read == 1) throw BadIso();      // more after the time
        return time;
    }
    if (s[zone] == 'Z') {
        if (s[zone + 1] != 0) throw BadIso();
        return time;
    }
    std::array<int, 4> parts{};
    if (parse_clock(s, zone + 1, end, parts) != 0) throw BadIso();
    const std::int64_t offset =
        ((static_cast<std::int64_t>(parts[0]) * 60 + parts[1]) * 60 + parts[2]) *
            1000000 +
        parts[3];
    // timezone(): strictly within a day either way.
    if (offset >= 86400LL * 1000000) throw BadIso();
    time.offset_us = s[zone] == '-' ? -offset : offset;
    return time;
}

}  // namespace

std::optional<std::int64_t> iso_instant(std::string_view text) {
    // _sanitize_isoformat_str: under 7 characters is not one.
    size_t characters = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++characters;
    }
    if (characters < 7) return std::nullopt;
    const IsoBytes s(text);
    try {
        const std::ptrdiff_t found = find_separator(s);
        if (found < 0) return std::nullopt;
        const size_t separator = static_cast<size_t>(found);
        Ymd date = parse_date(s, separator);
        IsoTime time;
        if (s.size() > separator) {
            // The separator skipped whole: its first byte says how long.
            const unsigned char lead = s[separator];
            size_t step = 1;
            if (lead & 0x80) {
                step = (lead & 0xF0) == 0xE0 ? 3 : (lead & 0xF0) == 0xF0 ? 4 : 2;
            }
            if (separator + step > s.size()) return std::nullopt;
            time = parse_time(s, separator + step, s.size());
        }
        auto& [hour, minute, second, micro] = time.clock;
        if (hour == 24 && date.month >= 1 && date.month <= 12) {
            const int in_month = days_in_month(date.year, date.month);
            if (date.day <= in_month) {
                if (minute != 0 || second != 0 || micro != 0) return std::nullopt;
                // Midnight of the next day.
                hour = 0;
                if (++date.day > in_month) {
                    date.day = 1;
                    if (++date.month > 12) {
                        date.month = 1;
                        ++date.year;
                    }
                }
            }
        }
        // The datetime() constructor's checks.
        if (date.year < 1 || date.year > 9999 || date.month < 1 || date.month > 12 ||
            date.day < 1 || date.day > days_in_month(date.year, date.month)) {
            return std::nullopt;
        }
        if (hour > 23 || minute > 59 || second > 59) return std::nullopt;
        const std::int64_t seconds = (ordinal(date.year, date.month, date.day) - 1) * 86400 +
                                     hour * 3600 + minute * 60 + second;
        return seconds * 1000000 + micro - time.offset_us;
    } catch (const BadIso&) {
        return std::nullopt;
    }
}

// -- the standings ----------------------------------------------------------------

bool pending(const Chip& chip) {
    if (chip.verdict) return true;
    return chip.reviewed_before() && chip.moved_since_import() &&
           chip.earlier->became != kIgnore;
}

std::optional<std::string> effective_verdict(const Chip& chip) {
    if (chip.verdict) return chip.verdict;
    if (chip.reviewed_before()) return chip.earlier->became;
    return std::nullopt;
}

bool passes(const Chip& chip, const std::optional<std::string>& standing) {
    if (standing == "reviewed") return chip.reviewed_before();
    if (standing == "changed") return chip.reviewed_before() && chip.verdict;
    if (standing == "already") return chip.labelled_already();
    std::optional<std::string> verdict = chip.verdict;
    if (!verdict && chip.reviewed_before()) verdict = chip.earlier->became;
    static const std::string kLabelled = "labelled:";
    if (standing && standing->starts_with(kLabelled)) {
        return verdict == standing->substr(kLabelled.size());
    }
    if (standing == "todo") return !verdict;
    if (standing == "labelled") return verdict && *verdict != kIgnore;
    if (standing == "ignored") return verdict == kIgnore;
    return true;
}

bool made_after(const Label& label, const Verdict& note) {
    if (!label.attribution.is_object()) return false;
    const auto created = label.attribution.find("created");
    if (created == label.attribution.end() || !created->is_object()) return false;
    const auto at = created->find("at");
    if (at == created->end() || !at->is_string()) return false;
    const std::optional<std::int64_t> made =
        iso_instant(at->get_ref<const std::string&>());
    const std::optional<std::int64_t> written = iso_instant(note.at);
    if (!made || !written) return false;
    return *made > *written;
}

// -- the old project memory ----------------------------------------------------------

bool memory_held(const Verdict& note, const Verdict& entry) {
    return note.became == entry.became && note.label_id == entry.label_id &&
           note.by == entry.by && (entry.by.empty() || note.at == entry.at);
}

MigratedMemory migrate_memory(std::vector<Chip>& chips, const std::vector<Verdict>& memory,
                              double tolerance) {
    MigratedMemory migrated;
    if (memory.empty()) return migrated;
    const LedgerIndex index(memory, tolerance);
    struct Pair {
        LedgerGoodness goodness;
        std::int64_t key = 0;
        Chip* chip = nullptr;
        size_t entry = 0;
    };
    std::vector<Pair> pairs;
    std::vector<const Chip*> noted;
    for (Chip& chip : chips) {
        if (chip.earlier) {
            noted.push_back(&chip);
            continue;
        }
        for (const LedgerMatch& match :
             index.candidates(chip.image_name, chip.source_x, chip.source_y,
                              chip.predicted, chip.group)) {
            pairs.push_back({match.goodness, chip.key, &chip, match.index});
        }
    }
    std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) {
        if (!(a.goodness == b.goodness)) return a.goodness < b.goodness;
        return a.key < b.key;
    });
    std::set<std::int64_t> done;
    std::set<size_t> taken;
    for (const Pair& pair : pairs) {
        if (done.contains(pair.key) || taken.contains(pair.entry)) continue;
        taken.insert(pair.entry);
        const Verdict& entry = memory[pair.entry];
        Chip& chip = *pair.chip;
        Verdict note;
        note.image = chip.image_name;
        note.pixel_x = chip.source_x;
        note.pixel_y = chip.source_y;
        note.predicted = chip.predicted;
        note.score = chip.score;
        note.became = entry.became;
        note.source = entry.source;
        note.label_id = entry.label_id;
        note.by = entry.by;
        note.at = entry.at;
        note.group = chip.group;
        chip.earlier = note;
        done.insert(pair.key);
        migrated.moved.emplace_back(pair.key, std::move(note));
        migrated.moving.emplace_back(pair.key, pair.entry);
    }
    for (const Chip* chip : noted) {
        for (const LedgerMatch& match :
             index.candidates(chip->image_name, chip->source_x, chip->source_y,
                              chip->predicted, chip->group)) {
            if (!taken.contains(match.index) &&
                memory_held(*chip->earlier, memory[match.index])) {
                taken.insert(match.index);
                migrated.held.push_back(match.index);
                break;
            }
        }
    }
    return migrated;
}

size_t drop_moved_memory(std::vector<Verdict>& memory, const MigratedMemory& migrated,
                         bool written) {
    std::set<size_t> gone(migrated.held.begin(), migrated.held.end());
    if (written) {
        for (const auto& [key, entry] : migrated.moving) gone.insert(entry);
    }
    if (gone.empty() || memory.empty()) return 0;
    std::vector<Verdict> kept;
    kept.reserve(memory.size());
    for (size_t i = 0; i < memory.size(); ++i) {
        if (!gone.contains(i)) kept.push_back(std::move(memory[i]));
    }
    const size_t dropped = memory.size() - kept.size();
    memory = std::move(kept);
    return dropped;
}

// -- the seat ---------------------------------------------------------------------------

std::string at_its_place(const Chip& chip, const Label& label,
                         const SeatSettings& settings) {
    const Verdict& earlier = *chip.earlier;
    if (earlier.label_x && earlier.label_y &&
        python_hypot(label.pixel_x - *earlier.label_x,
                     label.pixel_y - *earlier.label_y) <= settings.reach) {
        return "place";
    }
    if (python_hypot(label.pixel_x - chip.anchor_x, label.pixel_y - chip.anchor_y) >
            settings.chip_px ||
        made_after(label, earlier)) {
        return "";
    }
    return "chip";
}

void seat_chip(Chip& chip, const Project& project, std::set<std::int64_t>& borrowed,
               const SeatSettings& settings) {
    if (!chip.earlier) {
        chip.label_gone = false;
        return;
    }
    Verdict& earlier = *chip.earlier;
    if (earlier.became == kIgnore) {
        chip.label_gone = false;
        if (chip.verdict == earlier.became) chip.verdict.reset();
        chip.unseat();
        return;
    }
    const Label* label = nullptr;
    if (earlier.label_id) {
        const ImageEntry* on = nullptr;
        label = label_by_id(project, *earlier.label_id, &on);
        // On another image: not this chip's.
        if (label != nullptr && project.image(chip.image_path) != on) label = nullptr;
        // Given another class since - by hand on the map, or an import onto
        // it undone: the note is stale, and the chip is labelled already by
        // that label.
        if (label != nullptr && label->class_name != earlier.became) label = nullptr;
        if (label != nullptr && chip.held != label->id) {
            const std::string taken = at_its_place(chip, *label, settings);
            if (taken.empty()) {
                // Neither where the note left it nor within the chip: not
                // this chip's label, whatever its id says.
                label = nullptr;
            } else if (taken == "chip" && earlier.label_x && earlier.label_y) {
                // Away from the place the note stores: moved on the map
                // since, or a stranger of the same id - no telling which.
                // The chip's for this session; its place is not written.
                borrowed.insert(chip.key);
            } else {
                borrowed.erase(chip.key);
            }
        }
    }
    if (label == nullptr) {
        if (!chip.label_gone) {
            chip.label_gone = true;
            chip.unseat();
        }
        return;
    }
    chip.held = label->id;
    if (chip.label_gone) chip.label_gone = false;     // back (an undo undone)
    if (chip.verdict == earlier.became) chip.verdict.reset();
    const double where_x = label->pixel_x;
    const double where_y = label->pixel_y;
    // The note knows where its label is now - but not a label held for the
    // session only: its note keeps the file's place.
    if (!borrowed.contains(chip.key)) {
        earlier.label_x = where_x;
        earlier.label_y = where_y;
    }
    if (where_x == chip.anchor_x && where_y == chip.anchor_y) return;
    if (chip.moved_since_import()) {
        chip.anchor_at(where_x, where_y);       // a staged move stays staged
    } else {
        chip.seat(where_x, where_y);
    }
}

EarlierRefresh refresh_earlier(std::vector<Chip>& chips, const Project& project,
                               std::set<std::int64_t>& borrowed,
                               const SeatSettings& settings, double labelled_px) {
    EarlierRefresh out;
    const size_t before_drop = chips.size();
    std::erase_if(chips, [&](const Chip& chip) {
        return project.image(chip.image_path) == nullptr;
    });
    out.gone = before_drop - chips.size();
    if (out.gone != 0) {
        // Their image left the project (a group removed, say): nothing to
        // label on, nothing to show.
        out.note = std::to_string(out.gone) + " chip" + (out.gone == 1 ? "" : "s") +
                   " whose image left the project dropped.";
    }
    struct Standing {
        std::int64_t key;
        bool reviewed;
        std::optional<std::string> verdict;
        bool operator==(const Standing&) const = default;
    };
    std::vector<Standing> before;
    std::vector<std::pair<double, double>> placed;
    for (const Chip& chip : chips) {
        before.push_back({chip.key, chip.reviewed_before(), chip.verdict});
        placed.emplace_back(chip.pixel_x, chip.pixel_y);
    }
    for (Chip& chip : chips) seat_chip(chip, project, borrowed, settings);
    for (size_t i = 0; i < chips.size(); ++i) {
        if (chips[i].pixel_x != placed[i].first ||
            chips[i].pixel_y != placed[i].second) {
            out.moved.push_back(chips[i].key);
        }
    }
    out.near_changed = mark_near(chips, project, labelled_px);
    std::vector<Standing> after;
    for (const Chip& chip : chips) {
        after.push_back({chip.key, chip.reviewed_before(), chip.verdict});
    }
    out.standing_changed = before != after;
    return out;
}

// -- the notes written -----------------------------------------------------------

void place_labels(ReviewNotes& notes, std::vector<Chip>& chips,
                  const std::set<std::int64_t>& borrowed, const Project& project) {
    for (auto& [key, verdict] : notes) {
        Chip* chip = chip_by_key(chips, key);
        if (!verdict || !verdict->label_id || chip == nullptr ||
            chip->held != verdict->label_id || borrowed.contains(key)) {
            continue;
        }
        const Label* label = label_by_id(project, *verdict->label_id);
        if (label == nullptr) continue;
        verdict->label_x = label->pixel_x;
        verdict->label_y = label->pixel_y;
        if (chip->earlier) {
            chip->earlier->label_x = label->pixel_x;
            chip->earlier->label_y = label->pixel_y;
        }
    }
}

ReviewNotes notes_to_place(
    const std::vector<Chip>& chips,
    const std::vector<std::pair<std::int64_t, Verdict>>& moved,
    const std::unordered_map<std::int64_t,
                             std::pair<std::optional<double>, std::optional<double>>>&
        places) {
    ReviewNotes notes;
    for (const auto& [key, note] : moved) {
        // The moved note is the chip's own: as it stands now.
        const Chip* chip = nullptr;
        for (const Chip& candidate : chips) {
            if (candidate.key == key) chip = &candidate;
        }
        notes.emplace_back(key, chip != nullptr && chip->earlier
                                    ? *chip->earlier
                                    : note);
    }
    for (const Chip& chip : chips) {
        if (!chip.earlier || !chip.held) continue;
        const auto place = places.find(chip.key);
        const bool stored = place != places.end() && place->second.first &&
                            place->second.second;
        if (!stored) put(notes, chip.key, std::optional<Verdict>(*chip.earlier));
    }
    return notes;
}

void take_outcomes(std::vector<Chip>& chips,
                   const std::vector<std::pair<std::int64_t, Verdict>>& notes,
                   std::set<std::int64_t>& borrowed) {
    for (const auto& [key, verdict] : notes) {
        Chip* chip = chip_by_key(chips, key);
        if (chip == nullptr) continue;
        chip->earlier = verdict;
        chip->label_gone = false;
        chip->verdict.reset();
        chip->as_new = false;
        // The label the import made for the chip, or gave it, is the
        // chip's from here on (none, for an Ignore).
        chip->held = verdict.label_id;
        borrowed.erase(key);
    }
}

ReviewNotes rename_verdicts(std::vector<Chip>& chips, const std::string& old_name,
                            const std::string& new_name) {
    ReviewNotes renamed;
    for (Chip& chip : chips) {
        if (chip.verdict == old_name) chip.verdict = new_name;
        if (chip.earlier && chip.earlier->became == old_name) {
            chip.earlier->became = new_name;
            put(renamed, chip.key, std::optional<Verdict>(*chip.earlier));
        }
    }
    return renamed;
}

// -- the Details panel's words ----------------------------------------------------

std::string standing_of(const Chip& chip) {
    std::string earlier;
    if (chip.reviewed_before()) {
        const std::string& became = chip.earlier->became;
        earlier = "earlier: " + (became == kIgnore ? std::string("Ignore") : became);
        if (!chip.verdict) return earlier;
    }
    if (!chip.verdict) {
        if (chip.labelled_already()) {
            return "already in project: " + chip.nearest()->describe();
        }
        return "no verdict yet";
    }
    std::string text = "verdict: " + (*chip.verdict == kIgnore
                                          ? std::string("Ignore")
                                          : *chip.verdict);
    if (!earlier.empty()) return text + " (" + earlier + ")";
    if (chip.labelled_already() && *chip.verdict != kIgnore) {
        return text + (chip.as_new ? " (as a new label beside the one there)"
                                   : " (onto the label there)");
    }
    return text;
}

std::string length_text(const ImageEntry* image, std::array<double, 2> p1,
                        std::array<double, 2> p2) {
    const double px = python_hypot(p2[0] - p1[0], p2[1] - p1[1]);
    const std::string pixels = python_fixed(px, 1) + " px";
    const std::string none = pixels + " (no georeferencing to give metres)";
    if (image == nullptr || !image->affine || image->crs_key().empty()) return none;
    const std::optional<LatLon> a = image->pixel_to_latlon(p1[0], p1[1]);
    const std::optional<LatLon> b = image->pixel_to_latlon(p2[0], p2[1]);
    if (!a || !b) return none;
    const double metres = geodesic_distance(a->lat, a->lon, b->lat, b->lon);
    if (!std::isfinite(metres)) return none;
    std::string ground;
    if (metres >= 1000) {
        ground = python_fixed(metres / 1000, 2) + " km";
    } else if (metres >= 10) {
        ground = python_fixed(metres, 1) + " m";
    } else {
        ground = python_fixed(metres, 2) + " m";
    }
    return ground + " (" + pixels + ")";
}

}  // namespace geolabeller
