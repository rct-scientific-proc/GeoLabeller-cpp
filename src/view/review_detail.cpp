#include "view/review_detail.h"

#include <algorithm>

#include "core/chip_source.h"
#include "core/python_text.h"
#include "core/review_rules.h"
#include "raster/display_read.h"

namespace geolabeller::view {

namespace {

// The first ``n`` characters of a text (Python's text[:n]).
std::string first_characters(const std::string& text, size_t n) {
    const std::u32string characters = code_points(text);
    return utf8(std::u32string_view(characters).substr(0, n));
}

}  // namespace

// -- the pure rules ------------------------------------------------------------------------

std::array<int, 4> review_frame_of(const Chip& chip, int size) {
    if (chip.image_width != 0 && chip.image_height != 0) {
        const raster::Window w = raster::snippet_frame(chip.pixel_x, chip.pixel_y, size,
                                                       chip.image_width, chip.image_height);
        return {w.x, w.y, w.width, w.height};
    }
    // No size known: the square round the rounded centre.
    return {static_cast<int>(python_round_int(chip.pixel_x)) - size / 2,
            static_cast<int>(python_round_int(chip.pixel_y)) - size / 2, size, size};
}

std::optional<DetailGeometry> detail_geometry(int picture_w, int picture_h, int widget_w,
                                              int widget_h) {
    if (picture_w <= 0 || picture_h <= 0) return std::nullopt;
    const double scale = std::min(static_cast<double>(widget_w) / picture_w,
                                  static_cast<double>(widget_h) / picture_h);
    if (!(scale > 0.0)) return std::nullopt;
    const double shown_w = picture_w * scale;
    const double shown_h = picture_h * scale;
    return DetailGeometry{(widget_w - shown_w) / 2.0, (widget_h - shown_h) / 2.0, scale};
}

std::optional<std::array<double, 2>> detail_picture_point(int picture_w, int picture_h,
                                                          int widget_w, int widget_h,
                                                          double x, double y) {
    const auto geometry = detail_geometry(picture_w, picture_h, widget_w, widget_h);
    if (!geometry) return std::nullopt;
    const double col = (x - geometry->left) / geometry->scale;
    const double row = (y - geometry->top) / geometry->scale;
    if (!(0 <= col && col < picture_w && 0 <= row && row < picture_h)) return std::nullopt;
    return std::array<double, 2>{col, row};
}

bool detail_mark_on_picture(int picture_w, int picture_h, int widget_w, int widget_h,
                            double col, double row) {
    const auto g = detail_geometry(picture_w, picture_h, widget_w, widget_h);
    if (!g) return false;
    // QRectF::contains: both edges in, a rectangle of no width holds nothing.
    const double x = g->left + (col + 0.5) * g->scale;
    const double y = g->top + (row + 0.5) * g->scale;
    const double right = g->left + picture_w * g->scale;
    const double bottom = g->top + picture_h * g->scale;
    if (g->left == right || g->top == bottom) return false;
    return !(x < g->left || x > right || y < g->top || y > bottom);
}

std::vector<std::string> python_splitlines(const std::string& text) {
    // The breaks: one byte each in ASCII; U+0085 is C2 85, U+2028 and
    // U+2029 are E2 80 A8 and E2 80 A9.
    const auto break_at = [&text](size_t i) -> size_t {
        const auto byte = [&text](size_t k) {
            return static_cast<unsigned char>(text[k]);
        };
        const unsigned char c = byte(i);
        if (c == '\r') return i + 1 < text.size() && text[i + 1] == '\n' ? 2 : 1;
        if (c == '\n' || c == 0x0b || c == 0x0c || c == 0x1c || c == 0x1d || c == 0x1e) {
            return 1;
        }
        if (c == 0xc2 && i + 1 < text.size() && byte(i + 1) == 0x85) return 2;
        if (c == 0xe2 && i + 2 < text.size() && byte(i + 1) == 0x80 &&
            (byte(i + 2) == 0xa8 || byte(i + 2) == 0xa9)) {
            return 3;
        }
        return 0;
    };
    std::vector<std::string> lines;
    size_t start = 0;
    size_t i = 0;
    while (i < text.size()) {
        const size_t width = break_at(i);
        if (width == 0) {
            ++i;
            continue;
        }
        lines.push_back(text.substr(start, i - start));
        i += width;
        start = i;
    }
    if (start < text.size()) lines.push_back(text.substr(start));
    return lines;
}

std::string html_escape_text(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (const char c : text) {
        if (c == '&') {
            out += "&amp;";
        } else if (c == '<') {
            out += "&lt;";
        } else if (c == '>') {
            out += "&gt;";
        } else {
            out += c;
        }
    }
    return out;
}

// -- the panel -------------------------------------------------------------------------------

ReviewDetail::ReviewDetail(int context, bool shown)
    : context_(std::clamp(context, kDetailMinContext, kDetailMaxContext)), shown_(shown) {}

std::string ReviewDetail::info_text() const {
    std::string out;
    for (size_t i = 0; i < info_lines_.size(); ++i) {
        if (i) out += "<br>";
        out += info_lines_[i];
    }
    return out;
}

std::string ReviewDetail::message() const {
    if (reading_) return kDetailReading;
    return failed_ ? kDetailCouldNotRead : "";
}

std::optional<DetailGeometry> ReviewDetail::geometry(int widget_w, int widget_h) const {
    if (!picture_) return std::nullopt;
    return detail_geometry((*picture_)[0], (*picture_)[1], widget_w, widget_h);
}

std::optional<std::array<double, 2>> ReviewDetail::picture_point(double x, double y,
                                                                 int widget_w,
                                                                 int widget_h) const {
    if (!picture_) return std::nullopt;
    return detail_picture_point((*picture_)[0], (*picture_)[1], widget_w, widget_h, x, y);
}

void ReviewDetail::drop_measure() {
    measure_.clear();
    measure_text_.clear();
    hover_.reset();
}

void ReviewDetail::update_marks() {
    // The labels already there, on the picture, once there is one.
    marks_.clear();
    if (!frame_ || near_.empty()) return;
    for (const Near& n : near_) {
        marks_.push_back({n.pixel_x - (*frame_)[0], n.pixel_y - (*frame_)[1], n.class_name});
    }
}

void ReviewDetail::clear() {
    key_.reset();
    image_.reset();
    frame_.reset();
    near_.clear();
    picture_.reset();
    box_.reset();
    centre_.reset();
    reading_ = failed_ = false;
    drop_measure();
    marks_.clear();
    info_lines_ = {kDetailNothing};
    measure_info_.clear();
    image_button_ = false;
    as_new_checked_ = false;        // Python 3.0.0: stayed ticked
    as_new_shown_ = false;
    moved_ = false;                 // ...and kept the last chip's
    description_.clear();
    description_shown_ = false;
}

bool ReviewDetail::show_chip(const Chip& chip, const ImageEntry* image,
                             const ReviewSuggestion* suggestion) {
    const bool fresh = !key_ || *key_ != chip.key;
    if (fresh) {
        // A chip new to the panel: its picture is on its way.
        picture_.reset();
        box_.reset();
        centre_.reset();
        reading_ = true;
        failed_ = false;
        drop_measure();
        measure_info_.clear();
        frame_.reset();
    }
    key_ = chip.key;
    image_.reset();
    if (image != nullptr) {
        // What latitude, longitude and metres need of the entry; not its
        // labels.
        ImageEntry copy;
        copy.path = image->path;
        copy.name = image->name;
        copy.group = image->group;
        copy.original_width = image->original_width;
        copy.original_height = image->original_height;
        copy.affine = image->affine;
        copy.crs_epsg = image->crs_epsg;
        copy.crs_wkt = image->crs_wkt;
        image_ = std::move(copy);
    }
    near_ = chip.near;
    image_button_ = true;
    as_new_checked_ = chip.as_new;
    as_new_shown_ = chip.labelled_already();
    update_marks();

    // Rich text: every word from a file or a person escaped, so a name
    // with < or & in it reads as written (Python 3.0.0: the image's name,
    // the classes and the user's name went in as markup).
    std::vector<std::string> lines;
    lines.push_back("<b>" + html_escape_text(chip.image_name) + "</b>  (" +
                    python_fixed(chip.pixel_x, 1) + ", " + python_fixed(chip.pixel_y, 1) +
                    ")");
    if (image != nullptr) {
        if (const std::optional<LatLon> at = image->pixel_to_latlon(chip.pixel_x, chip.pixel_y)) {
            lines.push_back("lat " + python_fixed(at->lat, 6) + ", lon " +
                            python_fixed(at->lon, 6));
        }
    }
    lines.push_back(html_escape_text(called(chip)));
    std::string standing = standing_of(chip);
    if (chip.reviewed_before()) {
        const Verdict& earlier = *chip.earlier;
        if (!earlier.by.empty()) standing += " by " + earlier.by;
        if (!earlier.at.empty()) standing += " on " + first_characters(earlier.at, 10);
        if (!earlier.source.empty()) standing += " (" + earlier.source + ")";
    }
    lines.push_back(html_escape_text(standing));
    if (suggestion != nullptr) {
        lines.push_back("suggested: " + html_escape_text(suggestion->describe()));
    }
    if (chip.moved()) {
        lines.push_back("centre moved " + python_fixed(chip.offset(), 0) +
                        " px from the file's (" + python_fixed(chip.source_x, 1) + ", " +
                        python_fixed(chip.source_y, 1) + ")");
    }
    if (chip.rescaled) lines.push_back("scaled from the size the file stated");
    if (!near_.empty()) {
        constexpr size_t kShown = 4;
        std::string line = "<b>Labels already there:</b> ";
        for (size_t i = 0; i < std::min(kShown, near_.size()); ++i) {
            const Near& n = near_[i];
            if (i) line += "; ";
            line += html_escape_text(n.class_name) + " at (" + python_fixed(n.pixel_x, 0) + ", " +
                    python_fixed(n.pixel_y, 0) + "), " + python_fixed(n.distance, 0) +
                    " px off";
        }
        if (near_.size() > kShown) {
            line += "; and " + std::to_string(near_.size() - kShown) + " more";
        }
        lines.push_back(line);
        if (chip.reviewed_before()) {
            // Its own label is the note's; these are others.
        } else if (chip.verdict == kIgnore) {
            lines.push_back("Ignored: the label there stays as it is.");
        } else if (chip.as_new) {
            lines.push_back("A verdict makes a new label here, beside it.");
        } else {
            lines.push_back(
                "A verdict goes onto the nearest of them; tick below for a new label "
                "here instead.");
        }
    }
    info_lines_ = std::move(lines);
    // The file's words, escaped so they read as written, the line breaks
    // kept.
    description_.clear();
    if (!chip.description.empty()) {
        description_ = "<b>Description:</b> ";
        const std::vector<std::string> parts = python_splitlines(chip.description);
        for (size_t i = 0; i < parts.size(); ++i) {
            if (i) description_ += "<br>";
            description_ += html_escape_text(parts[i]);
        }
    }
    description_shown_ = !chip.description.empty();
    return fresh;
}

void ReviewDetail::request(const Chip& chip, int chip_px) {
    asked_ = std::array<double, 2>{chip.pixel_x, chip.pixel_y};
    if (!shown_) return;        // hidden: nothing is read for the panel
    read_ = DetailRead{chip.key, chip.image_path, chip.pixel_x, chip.pixel_y,
                       chip_px * context_};
}

void ReviewDetail::read_now(const ReviewGrid& grid) {
    const std::optional<ChipKey> key = grid.detail_key();
    const Chip* chip = key ? grid.chip(*key) : nullptr;
    if (chip != nullptr) request(*chip, grid.options().chip_px);
}

std::optional<DetailRead> ReviewDetail::take_read() {
    std::optional<DetailRead> out = std::move(read_);
    read_.reset();
    return out;
}

void ReviewDetail::set_picture(const Chip& chip, std::array<int, 2> picture_size,
                               std::array<double, 2> frame, std::array<int, 4> chip_frame) {
    frame_ = frame;
    measure_info_.clear();
    picture_ = picture_size;
    box_ = std::array<double, 4>{chip_frame[0] - frame[0], chip_frame[1] - frame[1],
                                 static_cast<double>(chip_frame[2]),
                                 static_cast<double>(chip_frame[3])};
    centre_ = std::array<double, 2>{chip.pixel_x - frame[0], chip.pixel_y - frame[1]};
    moved_ = chip.moved();
    reading_ = failed_ = false;
    drop_measure();             // a new picture: the line meant the old one
    update_marks();
}

void ReviewDetail::picture_failed() {
    frame_.reset();
    measure_info_.clear();
    picture_.reset();
    box_.reset();
    centre_.reset();
    reading_ = false;
    failed_ = true;
    drop_measure();
    update_marks();             // Python 3.0.0: they stayed, on no picture
}

void ReviewDetail::take_pixels(ChipKey key, std::optional<std::array<int, 2>> size,
                               const ReviewGrid& grid) {
    const Chip* chip = grid.chip(key);
    if (chip == nullptr || grid.detail_key() != key) return;
    if (!size) {
        picture_failed();       // not "Reading..." for good
        return;
    }
    // The picture's own frame, from its size: the chip size may have
    // changed since it was asked for.
    const std::array<int, 4> frame = review_frame_of(*chip, std::max((*size)[0], (*size)[1]));
    set_picture(*chip, *size,
                {static_cast<double>(frame[0]), static_cast<double>(frame[1])},
                review_frame_of(*chip, grid.options().chip_px));
}

void ReviewDetail::follow(const ReviewGrid& grid, const Project* project,
                          const std::vector<ChipKey>& reloaded) {
    const bool rebuilt = grid.rebuilds() != seen_rebuilds_;
    const bool refreshed = grid.refreshes() != seen_refreshes_;
    const int chip_px = grid.options().chip_px;
    const bool resized = seen_chip_px_ && *seen_chip_px_ != chip_px;
    seen_rebuilds_ = grid.rebuilds();
    seen_refreshes_ = grid.refreshes();
    seen_chip_px_ = chip_px;
    const std::optional<ChipKey> key = grid.detail_key();
    const Chip* chip = key ? grid.chip(*key) : nullptr;
    if (chip == nullptr) {
        if (key_) clear();
        return;
    }
    bool read = false;
    if (!key_ || *key_ != chip->key || refreshed) {
        const ImageEntry* image = project ? project->image(chip->image_path) : nullptr;
        const auto found = grid.suggestions().find(chip->key);
        read = show_chip(*chip, image,
                         found == grid.suggestions().end() ? nullptr : &found->second);
    }
    // The picture again: the page rebuilt, the chip size changed, or the
    // chip in hand moved (read again around its new centre).
    read = read || rebuilt || resized ||
           std::find(reloaded.begin(), reloaded.end(), chip->key) != reloaded.end() ||
           !asked_ || (*asked_)[0] != chip->pixel_x || (*asked_)[1] != chip->pixel_y;
    if (read) request(*chip, chip_px);
}

void ReviewDetail::set_context(int value, const ReviewGrid& grid) {
    value = std::clamp(value, kDetailMinContext, kDetailMaxContext);
    if (value == context_) return;
    context_ = value;
    read_now(grid);
}

void ReviewDetail::set_shown(bool on, const ReviewGrid& grid) {
    if (on == shown_) return;
    shown_ = on;
    if (on) read_now(grid);
}

void ReviewDetail::shown_again(const ReviewGrid& grid) {
    if (grid.chips().empty()) return;
    if (grid.detail_key() && !has_picture()) read_now(grid);
}

// -- Measure ---------------------------------------------------------------------------------

void ReviewDetail::toggle_measure() { set_measuring(!measuring_); }

void ReviewDetail::set_measuring(bool on) {
    if (on == measuring_) return;
    measuring_ = on;
    if (!on) {
        drop_measure();
        measure_info_.clear();
    }
}

void ReviewDetail::measured() {
    // The view's two points, in picture pixels, or none.
    if (measure_.size() != 2 || !frame_) {
        measure_info_.clear();
        measure_text_.clear();
        return;
    }
    const auto& [px0, py0] = *frame_;
    const std::string text = length_text(
        image_ ? &*image_ : nullptr, {px0 + measure_[0][0], py0 + measure_[0][1]},
        {px0 + measure_[1][0], py0 + measure_[1][1]});
    measure_info_ = "Measured: " + text;
    measure_text_ = text.substr(0, text.find(" ("));
}

void ReviewDetail::press(double x, double y, DetailButton button, int widget_w,
                         int widget_h) {
    if (!measuring_) return;
    if (button == DetailButton::Right) {
        drop_measure();
        measured();
        return;
    }
    if (button != DetailButton::Left) return;
    const auto point = picture_point(x, y, widget_w, widget_h);
    if (!point) return;
    if (measure_.size() == 1) {
        measure_.push_back(*point);
        hover_.reset();
    } else {
        measure_ = {*point};        // a new line starts
        measure_text_.clear();
    }
    measured();
}

void ReviewDetail::move(double x, double y, int widget_w, int widget_h) {
    if (measuring_ && measure_.size() == 1) hover_ = picture_point(x, y, widget_w, widget_h);
}

bool ReviewDetail::tick_as_new(bool on) {
    if (on == as_new_checked_) return false;
    as_new_checked_ = on;
    return true;
}

}  // namespace geolabeller::view
