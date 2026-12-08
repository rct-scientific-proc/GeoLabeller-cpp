#include "core/review_outcomes.h"

#include <cmath>
#include <fstream>
#include <system_error>

#include "core/paths.h"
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

    std::filesystem::path temporary = path;
    temporary += ".tmp";
    const std::string bytes = outcome_file_bytes(data);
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
    return changed;
}

}  // namespace geolabeller
