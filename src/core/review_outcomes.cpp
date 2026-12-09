#include "core/review_outcomes.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>
#include <system_error>

#include "core/hypot.h"
#include "core/paths.h"
#include "core/python_lower.h"
#include "core/python_text.h"
#include "core/review_source.h"

// Last, and its "near" and "far" taken back: Chip::near is a field.
#include <windows.h>
#undef near
#undef far

namespace geolabeller {

namespace {

template <size_t N>
const Json* first(const Json& record, const std::array<const char*, N>& keys) {
    for (const char* key : keys) {
        const auto found = record.find(key);
        if (found != record.end()) return &*found;
    }
    return nullptr;
}

std::optional<double> number(const Json* value) {
    if (value == nullptr) return std::nullopt;
    const std::optional<double> n = python_float_of(*value);
    if (!n || !std::isfinite(*n)) return std::nullopt;
    return n;
}

// A path as a Windows OSError names it: backslashes, in repr's quotes.
std::string shown(std::filesystem::path path) {
    return python_repr(to_utf8(path.make_preferred()));
}

// What FormatMessage says for ``error``, as Python words a WinError: no
// trailing full stop or line end.
std::string windows_text(const std::error_code& error) {
    std::string text = error.message();
    while (!text.empty() &&
           (static_cast<unsigned char>(text.back()) <= ' ' || text.back() == '.')) {
        text.pop_back();
    }
    return "[WinError " + std::to_string(error.value()) + "] " + text;
}

// os.replace(source, target): MoveFileExW with MOVEFILE_REPLACE_EXISTING,
// as Python calls it. Not std::filesystem::rename, which replaces a
// read-only file - Python refuses one, and the window says why.
std::error_code replace_file(const std::filesystem::path& source,
                             const std::filesystem::path& target) {
    if (MoveFileExW(source.c_str(), target.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return {};
    }
    return {static_cast<int>(GetLastError()), std::system_category()};
}

}  // namespace

Json& records_of(Json& data) {
    if (data.is_object()) {
        for (const char* key : kReviewListKeys) {
            const auto found = data.find(key);
            if (found != data.end() && found->is_array()) return *found;
        }
        throw ReviewFileError("ValueError",
                              "not a list of chips, and no list inside");
    }
    if (!data.is_array()) {
        throw ReviewFileError("ValueError", "not a list of chips");
    }
    return data;
}

void note_into(Json& record, const Verdict& verdict) {
    Json note = outcome_to_dict(verdict);
    const auto old = record.find(kOutcomeKey);
    if (old == record.end() || !old->is_object()) {
        record[kOutcomeKey] = std::move(note);
        return;
    }
    for (const char* key : kNoteKeys) {
        if (!note.contains(key)) old->erase(key);
    }
    for (auto& item : note.items()) (*old)[item.key()] = item.value();
}

bool same_record(const Json& record, const std::optional<std::string>& image,
                 const RecordAnchor* anchor) {
    // The record's image: the first of the spellings that holds text.
    const std::string* name = nullptr;
    for (const char* key : kReviewImageKeys) {
        const auto found = record.find(key);
        if (found != record.end() && found->is_string()) {
            name = &found->get_ref<const std::string&>();
            break;
        }
    }
    if (name != nullptr && image && image_key(*name) != image_key(*image)) {
        return false;
    }
    if (anchor == nullptr) return true;
    const std::optional<double> x = number(first(record, kReviewXKeys));
    const std::optional<double> y = number(first(record, kReviewYKeys));
    if (!x || !y || std::fabs(*x - anchor->x) > 0.5 ||
        std::fabs(*y - anchor->y) > 0.5) {
        return false;
    }
    const Json* found = first(record, kReviewClassKeys);
    return found == nullptr || !found->is_string() ||
           python_strip(found->get_ref<const std::string&>()) == anchor->predicted;
}

std::string outcome_file_bytes(const Json& data) {
    const std::string plain = dump_python(data, 1, false);
    std::string text;
    text.reserve(plain.size() + plain.size() / 8);
    for (const char c : plain) {
        if (c == '\n') text += '\r';
        text += c;
    }
    return text;
}

std::int64_t write_outcomes(
    const std::filesystem::path& path, const ReviewNotes& notes,
    std::vector<std::int64_t>* misplaced,
    const std::unordered_map<std::int64_t, RecordAnchor>& anchors) {
    Json data = load_review_file(path);
    Json& records = records_of(data);
    std::int64_t changed = 0;
    for (const auto& [index, verdict] : notes) {
        if (index < 0 || index >= static_cast<std::int64_t>(records.size()) ||
            !records[static_cast<size_t>(index)].is_object()) {
            if (misplaced != nullptr) misplaced->push_back(index);
            continue;
        }
        Json& record = records[static_cast<size_t>(index)];
        const auto anchor_at = anchors.find(index);
        const RecordAnchor* anchor =
            anchor_at == anchors.end() ? nullptr : &anchor_at->second;
        std::optional<std::string> image;
        if (verdict) {
            image = verdict->image;
        } else if (anchor != nullptr) {
            image = anchor->image;
        }
        if (!same_record(record, image, anchor)) {
            if (misplaced != nullptr) misplaced->push_back(index);
            continue;
        }
        if (!verdict) {
            // record.pop("review", None) is not None: a null note goes
            // without counting as a change.
            const auto old = record.find(kOutcomeKey);
            if (old != record.end()) {
                const bool was_note = !old->is_null();
                record.erase(old);
                if (was_note) ++changed;
            }
        } else {
            note_into(record, *verdict);
            ++changed;
        }
    }
    if (changed == 0) return 0;
    write_file_whole(path, outcome_file_bytes(data));
    return changed;
}

void write_file_whole(const std::filesystem::path& path,
                      const std::string& bytes) {
    std::filesystem::path temporary = path;
    temporary += ".tmp";
    const auto discard = [&] {
        // Only a write that failed leaves one: a read-only file would gain
        // a copy of itself beside it at every attempt.
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
    };
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) {
            discard();
            throw ReviewFileError("PermissionError",
                                  "[Errno 13] Permission denied: " +
                                      shown(temporary));
        }
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        out.flush();
        if (!out) {
            out.close();
            discard();
            throw ReviewFileError("OSError", "[Errno 28] No space left on device");
        }
    }
    const std::error_code failed = replace_file(temporary, path);
    if (failed) {
        discard();
        throw ReviewFileError(
            failed.value() == 5 ? "PermissionError" : "OSError",
            windows_text(failed) + ": " + shown(temporary) + " -> " + shown(path));
    }
}

// -- what a detector run keeps -------------------------------------------------

const Verdict* FileRecords::note_at(std::int64_t index) const {
    for (const auto& [at, verdict] : notes) {
        if (at == index) return &verdict;
    }
    return nullptr;
}

FileRecords read_records(const std::filesystem::path& path, bool strict) {
    FileRecords out;
    try {
        Json data = load_review_file(path);
        const Json& records = records_of(data);
        ParsedCandidates parsed = parse_candidates(data);
        out.records.assign(records.begin(), records.end());
        for (const Candidate& candidate : parsed.candidates) {
            if (!candidate.review) continue;
            out.notes.emplace_back(
                candidate.index,
                verdict_of(candidate, candidate.x, candidate.y, candidate.image,
                           ""));
        }
    } catch (const ReviewFileError& failed) {
        // FileNotFoundError, ValueError (JSONDecodeError and
        // UnicodeDecodeError among them) and OverflowError are no file of
        // chips; anything else is a file that cannot be opened. (A note's
        // infinite label id reaches here as parse_candidates' OverflowError.)
        const std::string& type = failed.python_type();
        if (type == "FileNotFoundError") return {};
        if (type == "ValueError" || type == "JSONDecodeError" ||
            type == "UnicodeDecodeError" || type == "OverflowError") {
            if (strict) {
                throw NotAFileOfChips("not a file of chips (" + type + ": " +
                                      failed.what() + ")");
            }
            return {};
        }
        throw;
    }
    return out;
}

void replace_file_or_throw(const std::filesystem::path& source,
                           const std::filesystem::path& target) {
    const std::error_code failed = replace_file(source, target);
    if (failed) {
        throw ReviewFileError(
            failed.value() == 5 ? "PermissionError" : "OSError",
            windows_text(failed) + ": " + shown(source) + " -> " + shown(target));
    }
}

Verdict verdict_of(const Candidate& candidate, double pixel_x, double pixel_y,
                   const std::string& image, const std::string& group) {
    const ReviewNote& note = candidate.review.value();
    Verdict verdict;
    verdict.image = image;
    verdict.pixel_x = pixel_x;
    verdict.pixel_y = pixel_y;
    verdict.predicted = candidate.predicted;
    verdict.score = candidate.score;
    verdict.became = note.became;
    verdict.label_id = note.label_id;
    verdict.by = note.by;
    verdict.at = note.at;
    verdict.group = group;
    verdict.label_x = note.label_x;
    verdict.label_y = note.label_y;
    return verdict;
}

std::int64_t carry_over(std::vector<Json>& records,
                        const std::vector<Verdict>& previous, double tolerance,
                        std::vector<size_t>* found_again) {
    if (previous.empty()) return 0;
    const LedgerIndex index(previous, tolerance);
    std::vector<bool> taken(previous.size(), false);
    const auto take = [&](size_t at) {
        taken[at] = true;
        if (found_again != nullptr) found_again->push_back(at);
    };
    // The old notes within reach of the record, nearest first: the
    // tolerance, or half the record's size if that is more.
    const auto answers = [&](const Json& record) {
        const auto coordinate = [&](const char* key) {
            const auto found = record.find(key);
            const std::optional<double> value =
                found == record.end() ? std::nullopt : python_float_of(*found);
            if (!value) {
                throw std::invalid_argument(std::string("a record without ") +
                                            key);
            }
            return *value;
        };
        const double x = coordinate("x");
        const double y = coordinate("y");
        // float(record.get("size_px") or 0)
        double size = 0.0;
        const auto size_at = record.find("size_px");
        if (size_at != record.end() && python_truthy(*size_at)) {
            size = python_float_of(*size_at).value_or(0.0);
        }
        // max(tolerance, size / 2): the first unless the second is more.
        double reach = tolerance;
        if (size / 2.0 > reach) reach = size / 2.0;
        const auto image_at = record.find("image");
        std::string image;
        if (image_at != record.end() && python_truthy(*image_at)) {
            image = python_str(*image_at);
        }
        std::vector<std::pair<double, size_t>> found;
        for (const size_t at : index.within(image_key(image), x, y, reach)) {
            found.emplace_back(python_hypot(previous[at].pixel_x - x,
                                            previous[at].pixel_y - y),
                               at);
        }
        std::stable_sort(found.begin(), found.end(),
                         [](const auto& a, const auto& b) {
                             return a.first < b.first;
                         });
        std::vector<size_t> nearest;
        nearest.reserve(found.size());
        for (const auto& item : found) nearest.push_back(item.second);
        return nearest;
    };
    // A record written with its note already answers for a spot the file
    // had: the nearest note in reach that no other record took is spent on
    // it, and it reads as the file has it now.
    for (Json& record : records) {
        if (!record.is_object()) continue;
        const auto note = record.find(kOutcomeKey);
        if (note == record.end() || note->is_null()) continue;
        for (const size_t at : answers(record)) {
            if (taken[at]) continue;
            take(at);
            note_into(record, previous[at]);
            break;
        }
    }
    std::int64_t given = 0;
    for (Json& record : records) {
        if (!record.is_object()) continue;
        const auto note = record.find(kOutcomeKey);
        if (note != record.end() && !note->is_null()) continue;
        for (const size_t at : answers(record)) {
            if (taken[at]) continue;
            take(at);
            record[kOutcomeKey] = outcome_to_dict(previous[at]);
            ++given;
            break;
        }
    }
    return given;
}

namespace {

// str(path).replace("\\", "/").lower()
std::string spelled(std::string_view path) {
    std::string text(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    return python_lower(text);
}

}  // namespace

ImageNamer::ImageNamer(const std::vector<std::string>& paths) {
    // {spelled(path): path}: a spelling met again keeps its place and
    // takes the later path.
    for (const std::string& path : paths) {
        const std::string key = spelled(path);
        const auto found = exact_at_.find(key);
        if (found == exact_at_.end()) {
            exact_at_.emplace(key, exact_.size());
            exact_.emplace_back(key, path);
        } else {
            exact_[found->second].second = path;
        }
    }
    for (const auto& [key, path] : exact_) by_name_[image_key(path)].push_back(path);
}

std::optional<std::string> ImageNamer::operator()(const std::string& written) {
    const auto known = known_.find(written);
    if (known != known_.end()) return known->second;
    std::optional<std::string> found;
    const auto exact = exact_at_.find(spelled(written));
    if (exact != exact_at_.end()) {
        found = exact_[exact->second].second;
    } else {
        const auto named = by_name_.find(image_key(written));
        std::vector<std::string> same;
        if (named != by_name_.end()) same = named->second;
        if (same.size() > 1) {
            std::vector<int> shared;
            int best = 0;
            for (const std::string& path : same) {
                shared.push_back(review_tail_overlap(path, written));
                best = std::max(best, shared.back());
            }
            std::vector<std::string> closest;
            for (size_t i = 0; i < same.size(); ++i) {
                if (best != 0 && shared[i] == best) closest.push_back(same[i]);
            }
            same = std::move(closest);
        }
        if (same.size() == 1) found = same.front();
    }
    known_.emplace(written, found);
    return found;
}

KeptRecords keep_earlier(std::vector<Json>& records, const FileRecords& earlier,
                         const std::vector<std::string>& covered,
                         const std::vector<std::string>& images,
                         double tolerance) {
    ImageNamer named(images);
    std::set<std::string> looked;
    for (const std::string& path : covered) {
        if (const std::optional<std::string> image = named(path)) {
            looked.insert(*image);
        }
    }
    const auto looked_at = [&](const Json& record) {
        if (!record.is_object()) return false;
        const Json* image = first(record, kReviewImageKeys);
        if (image == nullptr || !image->is_string()) return false;
        const std::optional<std::string> path =
            named(image->get_ref<const std::string&>());
        return path && looked.count(*path) > 0;
    };
    std::vector<bool> there;
    there.reserve(earlier.records.size());
    for (const Json& record : earlier.records) there.push_back(looked_at(record));
    // The notes on images looked at, and which of the file's notes each is.
    std::vector<Verdict> previous;
    std::vector<size_t> note_of;
    for (size_t n = 0; n < earlier.notes.size(); ++n) {
        const std::int64_t index = earlier.notes[n].first;
        if (index >= 0 && static_cast<size_t>(index) < there.size() &&
            there[static_cast<size_t>(index)]) {
            previous.push_back(earlier.notes[n].second);
            note_of.push_back(n);
        }
    }
    std::vector<size_t> found_again;
    carry_over(records, previous, tolerance, &found_again);
    std::set<size_t> gone;
    for (const size_t at : found_again) gone.insert(note_of[at]);
    // Has the record a note that no new record took over. One that cannot
    // be read counts: it is not this run's to throw away.
    const auto answered = [&](size_t index, const Json& record) {
        const auto note = record.find(kOutcomeKey);
        if (note == record.end() || note->is_null()) return false;
        for (size_t n = 0; n < earlier.notes.size(); ++n) {
            if (earlier.notes[n].first == static_cast<std::int64_t>(index)) {
                return gone.count(n) == 0;
            }
        }
        return true;
    };
    KeptRecords out;
    for (size_t index = 0; index < earlier.records.size(); ++index) {
        const Json& record = earlier.records[index];
        if (!there[index]) {
            ++out.elsewhere;
        } else if (answered(index, record)) {
            ++out.answers;
        } else {
            continue;           // found again, or replaced by the run's
        }
        out.kept.push_back(record);
    }
    return out;
}

}  // namespace geolabeller
