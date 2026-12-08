#include "core/reseat.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <utility>

#include "core/mask_shift.h"

namespace geolabeller {

namespace {

using Affine = std::array<double, 6>;       // a, b, c, d, e, f

// -- Python's arithmetic, to the last bit ------------------------------------

// math.hypot of two numbers, by CPython's own steps: the larger scaled
// near 1 by a power of two, the squares summed without loss, and the
// square root corrected once. The C library's hypot may differ from it in
// the last place.
double scaled_norm(double first, double second, double largest) {
    int exponent = 0;
    std::frexp(largest, &exponent);
    if (exponent < -1023) {
        // Too small to scale in one step: into the normal range first.
        return DBL_MIN * scaled_norm(first / DBL_MIN, second / DBL_MIN,
                                     largest / DBL_MIN);
    }
    const double scale = std::ldexp(1.0, -exponent);
    double sum = 1.0;
    double lost_squaring = 0.0;
    double lost_adding = 0.0;
    const auto add_square = [&](double x, double y) {
        const double product = x * y;
        lost_squaring += std::fma(x, y, -product);
        const double total = sum + product;
        lost_adding += (sum - total) + product;
        sum = total;
    };
    add_square(first * scale, first * scale);
    add_square(second * scale, second * scale);
    double root = std::sqrt(sum - 1.0 + (lost_squaring + lost_adding));
    add_square(-root, root);
    const double error = sum - 1.0 + (lost_squaring + lost_adding);
    root += error / (2.0 * root);
    return root / scale;
}

double python_hypot(double x, double y) {
    x = std::fabs(x);
    y = std::fabs(y);
    const double largest = y > x ? y : x;
    if (std::isinf(x) || std::isinf(y)) return HUGE_VAL;
    if (std::isnan(x) || std::isnan(y)) return std::nan("");
    if (largest == 0.0) return largest;
    return scaled_norm(x, y, largest);
}

// math.isclose.
bool is_close(double a, double b, double relative, double absolute) {
    if (a == b) return true;
    if (std::isinf(a) || std::isinf(b)) return false;
    const double difference = std::fabs(b - a);
    return difference <= std::fabs(relative * b) ||
           difference <= std::fabs(relative * a) || difference <= absolute;
}

// statistics.median: the middle value, or the mean of the middle two.
double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    const size_t middle = values.size() / 2;
    if (values.size() % 2 == 1) return values[middle];
    return (values[middle - 1] + values[middle]) / 2;
}

// round(): the nearest whole number, a half going to the even one. None
// for a number that is not finite, or beyond where every whole number is
// still a double: no count of pixels.
std::optional<std::int64_t> whole_pixels(double value) {
    if (!std::isfinite(value)) return std::nullopt;
    const double rounded = std::nearbyint(value);
    if (std::fabs(rounded) > 9007199254740992.0) return std::nullopt;
    return static_cast<std::int64_t>(rounded);
}

// f"{value:.4g}".
std::string four_figures(double value) {
    char text[64];
    std::snprintf(text, sizeof text, "%.4g", value);
    return text;
}

// -- the affine, as the Python app's affine library computes -----------------

double determinant(const Affine& t) { return t[0] * t[4] - t[1] * t[3]; }

// ~t: CRS coordinates back to pixels. None for a transform that flattens
// the image to a line or a point.
std::optional<Affine> inverse(const Affine& t) {
    const double det = determinant(t);
    if (det == 0.0) return std::nullopt;
    const double idet = 1.0 / det;
    const double ra = t[4] * idet;
    const double rb = -t[1] * idet;
    const double rd = -t[3] * idet;
    const double re = t[0] * idet;
    return Affine{ra, rb, -t[2] * ra - t[5] * rb,
                  rd, re, -t[2] * rd - t[5] * re};
}

// t * (x, y).
std::pair<double, double> apply(const Affine& t, double x, double y) {
    return {x * t[0] + y * t[1] + t[2], x * t[3] + y * t[4] + t[5]};
}

bool is_identity(const Affine& t) {
    static constexpr Affine identity{1.0, 0.0, 0.0, 0.0, 1.0, 0.0};
    for (size_t i = 0; i < t.size(); ++i) {
        if (!(std::fabs(t[i] - identity[i]) < 1e-5)) return false;
    }
    return true;
}

// The same pixel size and rotation: the four coefficients that are not
// the origin.
bool same_grid(const Affine& old, const Affine& now) {
    for (const size_t i : {size_t{0}, size_t{1}, size_t{3}, size_t{4}}) {
        if (!is_close(old[i], now[i], kReseatScaleTolerance, 1e-12)) {
            return false;
        }
    }
    return true;
}

// Where the file's pixel (0, 0) lies in the recorded grid, in pixels.
// None when the record's transform cannot be turned round.
std::optional<std::pair<double, double>> origin_in(const Affine& old,
                                                   const Affine& now) {
    const std::optional<Affine> back = inverse(old);
    if (!back) return std::nullopt;
    return apply(*back, now[2], now[5]);
}

struct Offset {
    std::int64_t dx = 0;
    std::int64_t dy = 0;
};

// (col, row) as a whole number of pixels, when each is within the
// tolerance of one.
std::optional<Offset> whole_offset(double col, double row) {
    const auto dx = whole_pixels(col);
    const auto dy = whole_pixels(row);
    if (!dx || !dy) return std::nullopt;
    if (std::fabs(col - static_cast<double>(*dx)) > kReseatTolerancePx ||
        std::fabs(row - static_cast<double>(*dy)) > kReseatTolerancePx) {
        return std::nullopt;
    }
    return Offset{*dx, *dy};
}

// -- planning ----------------------------------------------------------------

int mask_count(const Label& label) {
    return label.masks.is_array() ? static_cast<int>(label.masks.size()) : 0;
}

bool on_image(double x, double y, const FileHeader& header) {
    return 0 <= x && x < header.width && 0 <= y && y < header.height;
}

// An image entry with the file's georeferencing, for placing by latitude
// and longitude.
ImageEntry as_file(const ImageEntry& image, const FileHeader& header) {
    ImageEntry temp;
    temp.path = image.path;
    temp.name = image.name;
    temp.group = image.group;
    temp.original_width = header.width;
    temp.original_height = header.height;
    temp.affine = header.affine;
    temp.crs_epsg = header.crs.epsg;
    if (!header.crs.epsg) temp.crs_wkt = header.crs.wkt;
    return temp;
}

ReseatPlan start(const ImageEntry& image, ReseatKind kind,
                 const std::optional<FileHeader>& header,
                 const char* reason = "") {
    ReseatPlan plan;
    plan.path = image.path;
    plan.name = image.name;
    plan.kind = kind;
    plan.header = header;
    plan.old_width = image.original_width;
    plan.old_height = image.original_height;
    if (image.affine) {
        plan.old_pixel_size =
            python_hypot((*image.affine)[0], (*image.affine)[3]);
    }
    plan.reason = reason;
    return plan;
}

constexpr const char* kNoGeoreferencing =
    "the file has no georeferencing to go by";

ReseatPlan shift(const ImageEntry& image, const FileHeader& header,
                 Offset offset) {
    ReseatPlan plan = start(image, ReseatKind::Shift, header);
    plan.dx = offset.dx;
    plan.dy = offset.dy;
    for (const Label& label : image.labels) {
        const double x = label.pixel_x - static_cast<double>(offset.dx);
        const double y = label.pixel_y - static_cast<double>(offset.dy);
        if (on_image(x, y, header)) {
            plan.moves.push_back({label.id, x, y});
            plan.masks_moved += mask_count(label);
        } else {
            plan.dropped.push_back(label.id);
        }
    }
    return plan;
}

ReseatPlan regrid(const ImageEntry& image, const FileHeader& header) {
    // A file transform that cannot be turned round places nothing: the
    // labels are not dropped for it.
    if (!image.labels.empty() && header.affine &&
        determinant(*header.affine) == 0.0) {
        return start(image, ReseatKind::Unknown, header, kNoGeoreferencing);
    }
    ReseatPlan plan = start(image, ReseatKind::Regrid, header);
    const ImageEntry temp = as_file(image, header);
    for (const Label& label : image.labels) {
        // ground_of: a label that came without lat / lon of its own is
        // where the record puts its pixel, or nowhere.
        const std::optional<LatLon> ground = image.ground_of(label);
        std::optional<std::array<double, 2>> pixel;
        if (ground) pixel = temp.latlon_to_pixel(ground->lat, ground->lon);
        if (pixel && on_image((*pixel)[0], (*pixel)[1], header)) {
            plan.moves.push_back({label.id, (*pixel)[0], (*pixel)[1]});
            plan.masks_lost += mask_count(label);
        } else {
            plan.dropped.push_back(label.id);
        }
    }
    return plan;
}

ReseatPlan by_affine(const ImageEntry& image, const FileHeader& header,
                     const Affine& old) {
    if (same_grid(old, *header.affine)) {
        // The file's pixel (0, 0), in the old grid: that is the offset.
        if (const auto origin = origin_in(old, *header.affine)) {
            if (const auto offset = whole_offset(origin->first,
                                                 origin->second)) {
                return shift(image, header, *offset);
            }
        }
    }
    return regrid(image, header);
}

// No recorded affine: the labels, placed by their latitude and longitude
// on the file, say how far they moved.
ReseatPlan by_consensus(const ImageEntry& image, const FileHeader& header) {
    const ImageEntry temp = as_file(image, header);
    std::vector<double> across;
    std::vector<double> down;
    for (const Label& label : image.labels) {
        if (!label.lat || !label.lon) continue;     // no ground: no say
        const auto pixel = temp.latlon_to_pixel(*label.lat, *label.lon);
        if (!pixel) return start(image, ReseatKind::Unknown, header);
        across.push_back(label.pixel_x - (*pixel)[0]);
        down.push_back(label.pixel_y - (*pixel)[1]);
    }
    if (across.empty()) return shift(image, header, {});    // the record only
    const auto dx = whole_pixels(median(across));
    const auto dy = whole_pixels(median(down));
    bool agreed = dx && dy;
    for (size_t i = 0; agreed && i < across.size(); ++i) {
        agreed = std::fabs(across[i] - static_cast<double>(*dx)) <=
                     kReseatTolerancePx &&
                 std::fabs(down[i] - static_cast<double>(*dy)) <=
                     kReseatTolerancePx;
    }
    if (agreed) return shift(image, header, Offset{*dx, *dy});
    return regrid(image, header);
}

const char* plural(std::int64_t count) { return count == 1 ? "" : "s"; }

std::string counted(std::int64_t count, const char* what) {
    return std::to_string(count) + " " + what + plural(count);
}

}  // namespace

const char* reseat_kind_name(ReseatKind kind) {
    switch (kind) {
        case ReseatKind::Same:
            return "same";
        case ReseatKind::Shift:
            return "shift";
        case ReseatKind::Regrid:
            return "regrid";
        case ReseatKind::Declined:
            return "declined";
        case ReseatKind::Unknown:
            break;
    }
    return "unknown";
}

FileHeader header_of(int width, int height,
                     const std::optional<std::array<double, 6>>& transform,
                     const CrsKey& crs) {
    FileHeader header;
    header.width = width;
    header.height = height;
    if (transform && !is_identity(*transform)) header.affine = transform;
    header.crs = crs;
    return header;
}

double pixel_size(const FileHeader& header) {
    if (!header.affine) return 0.0;
    return python_hypot((*header.affine)[0], (*header.affine)[3]);
}

bool ReseatPlan::changes() const {
    return kind == ReseatKind::Shift || kind == ReseatKind::Regrid;
}

void ReseatPlan::decline() {
    if (kind == ReseatKind::Regrid) kind = ReseatKind::Declined;
}

std::string ReseatPlan::describe() const {
    if (kind == ReseatKind::Same) return name + ": matches the record.";
    if (kind == ReseatKind::Unknown) {
        return name + ": not re-seated - " + reason + ".";
    }
    if (kind == ReseatKind::Declined) {
        return name + ": the pixel size changed; left as it was at your word.";
    }
    const FileHeader file = header.value_or(FileHeader{});
    const auto label_count = static_cast<std::int64_t>(moves.size());
    // An image without labels: nothing to move, the record brought up to
    // date with the file.
    const bool unlabelled = moves.empty() && dropped.empty();
    std::string text = name + ": ";
    if (kind == ReseatKind::Shift) {
        const std::int64_t right = old_width - file.width - dx;
        const std::int64_t bottom = old_height - file.height - dy;
        const std::pair<std::int64_t, const char*> sides[] = {
            {dx, "the left"},
            {right, "the right"},
            {dy, "the top"},
            {bottom, "the bottom"}};
        std::string cuts;
        for (size_t i = 0; i < 4; ++i) {
            const std::int64_t amount = sides[i].first;
            if (amount == 0) continue;
            if (!cuts.empty()) cuts += ", ";
            const char* what = i < 2 ? "columns" : "rows";
            cuts += std::to_string(amount > 0 ? amount : -amount) + " " + what +
                    (amount > 0 ? " cut from " : " added at ") +
                    sides[i].second;
        }
        text += cuts.empty() ? "the same extent" : cuts;
        if (unlabelled) {
            text += "; no labels, the record updated";
        } else {
            text += "; " + counted(label_count, "label");
            if (masks_moved != 0) {
                text += " and " + counted(masks_moved, "mask");
            }
            text += " moved";
        }
    } else {
        text += "the grid changed (" + four_figures(old_pixel_size) + " to " +
                four_figures(pixel_size(file)) + " per pixel)";
        if (unlabelled) {
            text += "; no labels, the record updated";
        } else {
            text += "; " + counted(label_count, "label") +
                    " placed by latitude and longitude";
            if (masks_lost != 0) {
                text += "; " + counted(masks_lost, "mask") + " dropped";
            }
        }
    }
    if (!dropped.empty()) {
        text += "; " +
                counted(static_cast<std::int64_t>(dropped.size()), "label") +
                " off the image dropped";
    }
    if (memory_moved != 0) {
        text += "; " + std::to_string(memory_moved) + " review memory entr" +
                (memory_moved == 1 ? "y" : "ies") + " moved";
    }
    return text + ".";
}

bool matches_record(const ImageEntry& image, const FileHeader& header) {
    if (header.width != image.original_width ||
        header.height != image.original_height) {
        return false;
    }
    if (!image.affine || image.crs_key().empty() || !header.affine ||
        header.crs.empty()) {
        return true;
    }
    if (!same_grid(*image.affine, *header.affine)) return false;
    const auto origin = origin_in(*image.affine, *header.affine);
    if (!origin) return true;       // no pixels to measure an offset in
    return std::fabs(origin->first) < 1 && std::fabs(origin->second) < 1;
}

ReseatPlan plan_reseat(const ImageEntry& image,
                       const std::optional<FileHeader>& header) {
    if (!header) {
        return start(image, ReseatKind::Unknown, header,
                     "the file could not be read");
    }
    if (matches_record(image, *header)) {
        return start(image, ReseatKind::Same, header);
    }
    if (image.original_width == 0 || image.original_height == 0) {
        return start(image, ReseatKind::Unknown, header,
                     "the project recorded no size for it");
    }
    if (!header->affine || header->crs.empty()) {
        return start(image, ReseatKind::Unknown, header, kNoGeoreferencing);
    }
    const CrsKey recorded = image.crs_key();
    if (image.affine && !recorded.empty()) {
        if (recorded != header->crs) {
            return start(image, ReseatKind::Unknown, header,
                         "the file's CRS is not the one the project recorded");
        }
        return by_affine(image, *header, *image.affine);
    }
    // A record without georeferencing and a file in a CRS that has no
    // path to the ground (a site grid): the project holds it as a plain
    // picture, and a plan applied would write that CRS into its record.
    if (CrsTransformer::get(header->crs) == nullptr) {
        return start(image, ReseatKind::Unknown, header, kNoGeoreferencing);
    }
    return by_consensus(image, *header);
}

bool is_cropped_version(const ImageEntry& image, const FileHeader& header) {
    if (!image.affine || !header.affine || is_identity(*header.affine) ||
        image.original_width == 0 || image.original_height == 0 ||
        !same_grid(*image.affine, *header.affine)) {
        return false;
    }
    const auto origin = origin_in(*image.affine, *header.affine);
    if (!origin) return false;
    const auto offset = whole_offset(origin->first, origin->second);
    if (!offset) return false;
    return offset->dx >= -1 && offset->dy >= -1 &&
           offset->dx + header.width <= image.original_width + 1 &&
           offset->dy + header.height <= image.original_height + 1;
}

std::int64_t apply_reseat(Project& project, const ReseatPlan& plan) {
    ImageEntry* image = project.image(plan.path);
    if (image == nullptr || !plan.changes() || !plan.header) return 0;
    const FileHeader& header = *plan.header;
    // The Model Review memory remembers chips by pixel centre on the image:
    // they move with it (Python 2.8.9), by the offset or through the old
    // and new georeferencing. A new transform that cannot be turned round
    // leaves the entries where they are (in Python it raises).
    std::int64_t memory_moved = 0;
    const std::string name = image_key(image->path);
    const std::optional<Affine> back =
        header.affine ? inverse(*header.affine) : std::nullopt;
    for (Verdict& entry : project.model_review) {
        if (image_key(entry.image) != name) continue;
        if (plan.kind == ReseatKind::Shift) {
            entry.pixel_x -= static_cast<double>(plan.dx);
            entry.pixel_y -= static_cast<double>(plan.dy);
        } else if (image->affine && back) {
            const auto [gx, gy] = apply(*image->affine, entry.pixel_x, entry.pixel_y);
            const auto [x, y] = apply(*back, gx, gy);
            entry.pixel_x = x;
            entry.pixel_y = y;
        } else {
            continue;
        }
        ++memory_moved;
    }
    for (const LabelId id : plan.dropped) project.remove_label(id);

    std::unordered_map<LabelId, const ReseatMove*> moves;
    for (const ReseatMove& move : plan.moves) moves[move.id] = &move;
    for (Label& label : image->labels) {
        const auto found = moves.find(label.id);
        if (found == moves.end()) continue;
        label.pixel_x = found->second->x;
        label.pixel_y = found->second->y;
        Json masks = Json::array();
        if (plan.kind == ReseatKind::Shift && label.masks.is_array()) {
            for (const Json& mask : label.masks) {
                std::optional<Json> moved = shift_entry(
                    mask, plan.dx, plan.dy, header.width, header.height);
                masks.push_back(moved ? std::move(*moved) : mask);
            }
        }
        label.masks = std::move(masks);
    }
    image->original_width = header.width;
    image->original_height = header.height;
    if (header.affine && !header.crs.empty()) {
        image->affine = header.affine;
        image->crs_epsg = header.crs.epsg;
        image->crs_wkt = header.crs.epsg ? std::string() : header.crs.wkt;
    }
    return memory_moved;
}

std::string reseat_offer_question(size_t count, size_t labelled,
                                  const std::vector<ReseatPlan>& plans) {
    std::string text =
        std::to_string(count) + " image" + (count == 1 ? "" : "s") + " " +
        (count == 1 ? "differs" : "differ") +
        " in size or position from what the project recorded - cropped "
        "since, perhaps - " +
        std::to_string(labelled) +
        " of them with labels. Re-seat the labels now?\n\n";
    bool one_offset = !plans.empty();
    for (const ReseatPlan& plan : plans) {
        one_offset = one_offset && plan.kind == ReseatKind::Shift &&
                     plan.dx == plans.front().dx &&
                     plan.dy == plans.front().dy;
    }
    if (one_offset) {
        const std::int64_t dx = plans.front().dx;
        const std::int64_t dy = plans.front().dy;
        std::string moved;
        if (dx != 0) {
            moved += counted(dx > 0 ? dx : -dx, "column") +
                     (dx > 0 ? " to the left" : " to the right");
        }
        if (dy != 0) {
            if (!moved.empty()) moved += " and ";
            moved += counted(dy > 0 ? dy : -dy, "row") +
                     (dy > 0 ? " up" : " down");
        }
        if (moved.empty()) {
            text += "The labels stay where they are; Yes brings the record "
                    "up to date.";
        } else {
            text += "Yes moves every label " + moved +
                    " on its image, to keep it on the ground it was placed "
                    "on.";
        }
    } else {
        text += "Yes moves each label on its image to keep it on the ground "
                "it was placed on.";
    }
    std::int64_t dropped = 0;
    for (const ReseatPlan& plan : plans) {
        dropped += static_cast<std::int64_t>(plan.dropped.size());
    }
    if (dropped != 0) {
        text += " " + counted(dropped, "label") +
                " now off the image would be dropped.";
    }
    return text + " One undo step. File > Re-seat Labels to Imagery... does "
                  "it any time.";
}

std::string reseat_regrid_question(const std::vector<ReseatPlan>& plans) {
    std::int64_t masks = 0;
    for (const ReseatPlan& plan : plans) masks += plan.masks_lost;
    std::string text =
        counted(static_cast<std::int64_t>(plans.size()), "image") +
        " changed pixel size, not just extent. The labels can be placed by "
        "their latitude and longitude";
    if (masks != 0) {
        text += ", but " + counted(masks, "mask") +
                " painted on the old pixels would be dropped";
    }
    return text + ". Place them?";
}

std::string reseat_report(const std::vector<ReseatPlan>& plans) {
    std::string text;
    std::int64_t same = 0;
    const auto line = [&text](const std::string& one) {
        if (!text.empty()) text += '\n';
        text += one;
    };
    for (const ReseatPlan& plan : plans) {
        if (plan.kind == ReseatKind::Same) {
            ++same;
        } else {
            line(plan.describe());
        }
    }
    if (same != 0) {
        line(counted(same, "image") + " match" + (same == 1 ? "es" : "") +
             " the record.");
    }
    return text;
}

std::string reseat_summary(const std::vector<ReseatPlan>& plans) {
    std::int64_t changed = 0;
    std::int64_t labelled = 0;
    std::int64_t labels = 0;
    std::int64_t dropped = 0;
    std::int64_t same = 0;
    std::int64_t unknown = 0;
    std::int64_t declined = 0;
    for (const ReseatPlan& plan : plans) {
        if (plan.kind == ReseatKind::Same) ++same;
        if (plan.kind == ReseatKind::Unknown) ++unknown;
        if (plan.kind == ReseatKind::Declined) ++declined;
        if (!plan.changes()) continue;
        ++changed;
        if (plan.moves.empty() && plan.dropped.empty()) continue;
        ++labelled;
        labels += static_cast<std::int64_t>(plan.moves.size());
        dropped += static_cast<std::int64_t>(plan.dropped.size());
    }
    const std::int64_t records = changed - labelled;    // unlabelled images
    std::vector<std::string> parts;
    if (labelled != 0) {
        parts.push_back("Re-seated " + counted(labels, "label") + " on " +
                        counted(labelled, "image"));
        if (dropped != 0) parts.push_back(std::to_string(dropped) + " dropped");
    }
    if (records != 0) {
        parts.push_back(counted(records, "record") +
                        " of unlabelled images updated");
    }
    // Only a re-seat that moved labels is a step to undo; the records of
    // unlabelled images are brought up to date without one, so promising
    // Ctrl+Z for them would undo the user's last edit instead (Python
    // 2.11.7).
    if (labelled != 0) parts.push_back("Ctrl+Z takes it back");
    // Three different things, each said: an image that matches the
    // record, one that could not be re-seated, a regrid declined.
    if (same != 0) {
        parts.push_back(std::to_string(same) + " match" +
                        (same == 1 ? "es" : "") + " the record");
    }
    if (unknown != 0) {
        parts.push_back(std::to_string(unknown) +
                        " could not be re-seated (the report says why)");
    }
    if (declined != 0) {
        parts.push_back(std::to_string(declined) + " left as " +
                        (declined == 1 ? "it was" : "they were"));
    }
    if (parts.empty()) return "Nothing to re-seat.";
    std::string text;
    for (const std::string& part : parts) {
        if (!text.empty()) text += "; ";
        text += part;
    }
    return text;
}

std::vector<std::string> mismatched_paths(
    const Project& project, const HeaderReader& read_header,
    const std::function<bool()>& should_stop, bool labelled_only) {
    std::vector<std::string> paths;
    if (!read_header) return paths;
    for (const auto& image : project.images()) {
        if (should_stop && should_stop()) break;
        if (image->original_width == 0 ||
            (labelled_only && image->labels.empty())) {
            continue;
        }
        const std::optional<FileHeader> read = read_header(image->path);
        if (!read) continue;
        const FileHeader header =
            header_of(read->width, read->height, read->affine, read->crs);
        if (!matches_record(*image, header)) paths.push_back(image->path);
    }
    return paths;
}

}  // namespace geolabeller
