#include "core/detections.h"

#include <filesystem>
#include <system_error>

#include "core/identity.h"
#include "core/numbers.h"
#include "core/paths.h"
#include "core/python_text.h"
#include "core/review_outcomes.h"
#include "core/version.h"

namespace geolabeller::detection {

namespace {

// Path(project_path).with_name(stem + suffix), as str() spells it.
std::string beside(const std::string& project_path, const char* suffix) {
    const std::filesystem::path path = from_utf8(project_path);
    std::filesystem::path out =
        path.parent_path() / from_utf8(to_utf8(path.stem()) + suffix);
    out.make_preferred();
    return to_utf8(out);
}

bool exists(const std::string& path) {
    std::error_code ignored;
    return std::filesystem::exists(from_utf8(path), ignored);
}

}  // namespace

std::string aside_path(const std::string& path) {
    const std::filesystem::path file = from_utf8(path);
    std::string stem = to_utf8(file.filename());
    if (stem.ends_with(".json")) stem.resize(stem.size() - 5);
    for (int number = 1;; ++number) {
        const std::string tail = number == 1 ? "" : "-" + std::to_string(number);
        std::filesystem::path aside =
            file.parent_path() / from_utf8(stem + ".unreadable" + tail + ".json");
        if (!exists(to_utf8(aside))) return to_utf8(aside);
    }
}

std::string proposals_path(const std::string& project_path) {
    return beside(project_path, kProposalsSuffix);
}

std::string detector_path(const std::string& project_path) {
    return beside(project_path, kDetectorSuffix);
}

std::optional<std::string> kept_detector(const std::string& project_path) {
    const std::string path = detector_path(project_path);
    if (exists(path)) return path;
    const std::string old = beside(project_path, kOldDetectorSuffix);
    if (exists(old)) return old;
    return std::nullopt;
}

Json record_of(const Proposal& proposal, const ProposalImage& image,
               double square_px) {
    Json record = Json::object();
    record["image"] = image.path;
    record["image_width"] = image.width;
    record["image_height"] = image.height;
    record["x"] = round_decimal(proposal.x, 2);
    record["y"] = round_decimal(proposal.y, 2);
    record["class"] = proposal.class_name;
    record["score"] = round_decimal(proposal.score, 4);
    record["class_score"] = round_decimal(proposal.class_score, 4);
    record["size_px"] = round_decimal(square_px / 2.0, 1);
    record["description"] = "Detector: " + python_percent(proposal.score, 0) +
                            " sure something is here, " +
                            python_percent(proposal.class_score, 0) +
                            " that it is a " + proposal.class_name;
    return record;
}

Written write(const std::string& path, std::vector<Json> records,
              const std::vector<std::string>& covered,
              const std::vector<std::string>& images, const Json& meta,
              double tolerance, const FileStamp& stamp) {
    const std::filesystem::path file = from_utf8(path);
    std::string set_aside;
    FileRecords earlier;
    try {
        earlier = read_records(file, true);
    } catch (const NotAFileOfChips&) {
        const std::filesystem::path aside = from_utf8(aside_path(path));
        replace_file_or_throw(file, aside);
        set_aside = to_utf8(aside.filename());
    }
    const KeptRecords kept = keep_earlier(
        records, earlier, covered, images.empty() ? covered : images,
        tolerance);
    Json data = Json::object();
    data["created"] = stamp.created.empty() ? utc_now() : stamp.created;
    data["creator"] = stamp.creator.empty()
                          ? std::string(kProductName) + " " + version()
                          : stamp.creator;
    // data.update(meta): a key there already keeps its place.
    if (meta.is_object()) {
        for (const auto& item : meta.items()) data[item.key()] = item.value();
    }
    Json chips = Json::array();
    for (Json& record : records) chips.push_back(std::move(record));
    for (const Json& record : kept.kept) chips.push_back(record);
    const auto count = static_cast<std::int64_t>(chips.size());
    data["chips"] = std::move(chips);
    // json.dump(data, handle, indent=1) to a text-mode file on Windows.
    const std::string plain = dump_python(data, 1, true);
    std::string bytes;
    bytes.reserve(plain.size() + plain.size() / 8);
    for (const char c : plain) {
        if (c == '\n') bytes += '\r';
        bytes += c;
    }
    write_file_whole(file, bytes);
    return {count, kept.answers, kept.elsewhere, set_aside};
}

Notes read_notes(const std::string& path, const std::vector<std::string>& images) {
    Notes out;
    FileRecords file;
    try {
        file = read_records(from_utf8(path));
    } catch (const ReviewFileError&) {
        return out;
    }
    ImageNamer named(images);
    for (const auto& [index, verdict] : file.notes) {
        ++out.noted;
        if (verdict.became == kIgnore) {
            const Json* record =
                index >= 0 && static_cast<size_t>(index) < file.records.size()
                    ? &file.records[static_cast<size_t>(index)]
                    : nullptr;
            // The record's own "image" (as str() spells it), else the
            // note's.
            std::string written = verdict.image;
            if (record != nullptr && record->is_object()) {
                const auto found = record->find("image");
                if (found != record->end()) written = python_str(*found);
            }
            if (const std::optional<std::string> image = named(written)) {
                out.ignored[*image].emplace_back(verdict.pixel_x, verdict.pixel_y);
            }
        } else if (verdict.label_id) {
            out.imported.insert(*verdict.label_id);
        }
    }
    return out;
}

}  // namespace geolabeller::detection
