#include "view/snippet_masks.h"

#include <algorithm>
#include <cmath>

#include "core/hypot.h"
#include "core/python_text.h"

namespace geolabeller::view {

namespace {

// A value as a Qt signal hands it on: every object's keys sorted, all
// the way down (PyQt turns a dict into a QVariantMap and back).
Json keys_sorted(const Json& value) {
    if (value.is_array()) {
        Json out = Json::array();
        for (const Json& item : value) out.push_back(keys_sorted(item));
        return out;
    }
    if (!value.is_object()) return value;
    std::vector<std::string> keys;
    for (auto it = value.begin(); it != value.end(); ++it) keys.push_back(it.key());
    std::sort(keys.begin(), keys.end());
    Json out = Json::object();
    for (const std::string& key : keys) out[key] = keys_sorted(value.at(key));
    return out;
}

// Python's round() of a float to a whole number: halves to even.
int round_even(double value) { return static_cast<int>(std::nearbyint(value)); }

// The whole of a bitmap as a window of itself.
raster::Window whole(const Bitmap& bitmap) {
    return raster::Window{0, 0, bitmap.width, bitmap.height};
}

// ``part`` of ``bitmap``, as a bitmap of its own.
Bitmap cut(const Bitmap& bitmap, const raster::Window& part) {
    Bitmap out(part.width, part.height);
    for (int y = 0; y < part.height; ++y) {
        for (int x = 0; x < part.width; ++x) {
            out.set(x, y, bitmap.at(part.x + x, part.y + y));
        }
    }
    return out;
}

// ``piece`` laid over ``bitmap`` at ``part``'s corner.
void paste(Bitmap& bitmap, const raster::Window& part, const Bitmap& piece) {
    for (int y = 0; y < part.height; ++y) {
        for (int x = 0; x < part.width; ++x) {
            bitmap.set(part.x + x, part.y + y, piece.at(x, y));
        }
    }
}

bool any(const Bitmap& bitmap) {
    return std::any_of(bitmap.bits.begin(), bitmap.bits.end(),
                       [](std::uint8_t bit) { return bit != 0; });
}

bool same_size(const Bitmap& a, const Bitmap& b) {
    return a.width == b.width && a.height == b.height;
}

// The window's part a tool works on: the snippet's own frame in a context
// window, else all of it.
raster::Window frame_part(const std::optional<raster::Window>& frame,
                          const Bitmap& layer) {
    return frame ? *frame : whole(layer);
}

// ``part`` of a raw window.
RawWindow cut(const RawWindow& raw, const raster::Window& part) {
    RawWindow out;
    out.width = part.width;
    out.height = part.height;
    for (const std::vector<double>& band : raw.bands) {
        std::vector<double> values;
        values.reserve(static_cast<size_t>(part.width) * part.height);
        for (int y = 0; y < part.height; ++y) {
            const size_t row = static_cast<size_t>(part.y + y) * raw.width + part.x;
            values.insert(values.end(), band.begin() + static_cast<std::ptrdiff_t>(row),
                          band.begin() + static_cast<std::ptrdiff_t>(row + part.width));
        }
        out.bands.push_back(std::move(values));
    }
    return out;
}

// One RGBA pixel drawn over another, as a painter draws it.
void blend(std::uint8_t* into, const std::array<std::uint8_t, 3>& colour,
           std::uint8_t alpha) {
    const double sa = alpha / 255.0;
    const double da = into[3] / 255.0;
    const double oa = sa + da * (1.0 - sa);
    if (oa <= 0.0) return;
    for (int c = 0; c < 3; ++c) {
        const double value = (colour[c] * sa + into[c] * da * (1.0 - sa)) / oa;
        into[c] = static_cast<std::uint8_t>(std::lround(value));
    }
    into[3] = static_cast<std::uint8_t>(std::lround(oa * 255.0));
}

constexpr const char* kPlusMinus = "\xC2\xB1";

}  // namespace

RawWindow raw_window_of(const raster::RawWindow& raw) {
    RawWindow out;
    out.width = raw.frame.width;
    out.height = raw.frame.height;
    const size_t size = static_cast<size_t>(raw.frame.width) * raw.frame.height;
    for (int band = 1; band <= raw.bands; ++band) {
        const double* first = raw.band(band);
        out.bands.emplace_back(first, first + size);
    }
    return out;
}

const char* SnippetMasks::read_only_tip() {
    return "The image could not be read, so its masks are read-only.";
}

const char* SnippetMasks::add_tip() const {
    return editable_ ? "Add a mask with the name above and start painting it."
                     : read_only_tip();
}

const char* SnippetMasks::delete_tip() const {
    return editable_ ? "" : read_only_tip();
}

// -- settings --------------------------------------------------------------------------------

void SnippetMasks::restore_settings(const Settings& settings) {
    set_allow_overlap(settings.flag(kOverlapKey, false));
    const double tolerance = settings.number(kWandToleranceKey, kToleranceDefault);
    tolerance_ = std::isnan(tolerance)
                     ? kToleranceDefault
                     : static_cast<int>(std::clamp(tolerance, 0.0, 255.0));
}

void SnippetMasks::save_settings(Settings& settings) const {
    settings.set_flag(kOverlapKey, allow_overlap_);
    settings.set_number(kWandToleranceKey, tolerance_);
}

// -- the snippet -----------------------------------------------------------------------------

void SnippetMasks::finish_stroke() {
    if (painting_ && current_) {
        abandon_stroke();
        emit_masks();
    }
}

void SnippetMasks::show(const MaskSnippet* snippet) {
    // A stroke still in progress (Space pressed mid-drag) ends here: what
    // it has painted is kept, on the snippet it was painted on.
    finish_stroke();
    layers_.clear();
    order_.clear();
    raw_.reset();
    nodata_.reset();
    stored_.clear();
    unreadable_ = false;
    undecodable_.clear();
    frame_.reset();
    shown_.reset();
    wand_pending_.reset();
    wand_difference_.reset();
    totals_.reset();
    set_tidy_note("");
    // A shape, a wand press or a stroke begun on the last snippet is not
    // one on this.
    polygon_.clear();
    polygon_cursor_.reset();
    wand_.reset();
    preview_.reset();
    abandon_stroke();
    touch();
    if (snippet == nullptr) {
        current_.reset();
        image_path_.clear();
        masks_ = Json::array();
        set_active_row(std::nullopt);
        refresh_stats();
        return;
    }
    current_ = snippet->label_id;
    image_path_ = snippet->image_path;
    masks_ = snippet->masks.is_array() ? snippet->masks : Json::array();
    image_size_ = snippet->image_size;
    window_ = snippet->window;
    // The file would not open: nothing is edited, so nothing can be
    // committed into the wrong place, and the masks are shown where they
    // are on the frame the project recorded.
    unreadable_ = !snippet->readable;
    if (snippet->raw && snippet->raw->width == window_.width &&
        snippet->raw->height == window_.height) {
        raw_ = snippet->raw;
        nodata_ = snippet->nodata;
    }
    // Stored masks re-anchored into the window shown (painted at another
    // snippet size, they may reach past it).
    for (const Json& stored : masks_) {
        std::string name;
        if (stored.is_object() && stored.contains("name")) {
            const Json& value = stored.at("name");
            name = value.is_string() ? value.get<std::string>() : python_str(value);
        }
        std::optional<Bitmap> layer;
        if (stored.is_object()) {
            layer = entry_in_window(stored, window_.x, window_.y, window_.width,
                                    window_.height);
        }
        if (!layer) {
            // Runs that will not decode: kept exactly as stored, listed,
            // never rewritten - dropping it here would delete it for good
            // at the next stroke.
            undecodable_.insert(name);
            stored_[name] = stored;
            order_.push_back(name);
            continue;
        }
        layers_[name] = std::move(*layer);
        order_.push_back(name);
        stored_[name] = stored;
    }
    shown_ = snippet->shown;
    frame_ = snippet->frame;
    // In hand: the mask the picker names, when this snippet carries it -
    // the name chosen on the last snippet is the one meant for this one -
    // else its first.
    const std::string wanted = active_mask_name();
    std::optional<std::string> active;
    if (layers_.count(wanted)) {
        active = wanted;
    } else if (!order_.empty()) {
        active = order_.front();
    }
    set_active_row(active);
    editable_ = !unreadable_;
    read_only_ = unreadable_;
    refresh_stats();
}

void SnippetMasks::set_shown_pixels(const raster::RgbImage& shown) {
    if (!shown_) return;
    shown_ = shown;
    wand_difference_.reset();
}

// -- the section and the tool ---------------------------------------------------------------

void SnippetMasks::set_section_shown(bool shown) {
    section_shown_ = shown;
    touch();
}

void SnippetMasks::set_tool(const std::string& tool) {
    // A brush stroke under way ends as another tool is taken up, what it
    // painted kept and stored, as when the snippet changes under it. (It
    // went on painting with the other tool in hand until 3.0.0.)
    if (painting_ && tool != tool_) {
        abandon_stroke();
        emit_masks();
        refresh_stats();
    }
    tool_ = tool;
    polygon_.clear();
    polygon_cursor_.reset();
    wand_.reset();
    // What a wand press given up would have taken goes with it (it was
    // kept until the next press, 3.0.0).
    wand_pending_.reset();
    preview_.reset();
    touch();
}

// -- the pointer -------------------------------------------------------------------------------

bool SnippetMasks::can_edit() const {
    const auto name = active();
    return !read_only_ && section_shown_ && name && layers_.count(*name);
}

bool SnippetMasks::in_frame(const MaskPointer& pointer) const {
    if (!frame_) return true;
    const int x = static_cast<int>(pointer.x);
    const int y = static_cast<int>(pointer.y);
    return frame_->x <= x && x < frame_->x + frame_->width && frame_->y <= y &&
           y < frame_->y + frame_->height;
}

void SnippetMasks::press(const MaskPointer& pointer) {
    // Shift+left-drag pans, and a middle drag: the window moves the view.
    if (pointer.button == MaskButton::Middle ||
        (pointer.button == MaskButton::Left && pointer.shift)) {
        panning_ = true;
        return;
    }
    if (tool_ != kMaskToolPaint && tool_ != kMaskToolPolygon &&
        tool_ != kMaskToolWand) {
        return;                         // another section's tool, or none
    }
    // The surround of a context window is for looking. A right click still
    // takes a corner back, as anywhere.
    if (pointer.button == MaskButton::Left && !in_frame(pointer)) return;
    if (!can_edit()) return;
    if (tool_ == kMaskToolPolygon) {
        polygon_click(pointer);
        return;
    }
    if (tool_ == kMaskToolWand) {
        wand_press(pointer);
        return;
    }
    if (pointer.button == MaskButton::Left) {
        stroke_value_ = true;
    } else if (pointer.button == MaskButton::Right) {
        stroke_value_ = false;
    } else {
        return;
    }
    painting_ = true;
    last_.reset();
    stroke_to(pointer);
}

void SnippetMasks::double_click(const MaskPointer& pointer) {
    // The first click of the pair put a corner here; the second closes the
    // shape rather than adding the same corner again.
    if (tool_ == kMaskToolPolygon && !polygon_.empty() &&
        pointer.button == MaskButton::Left && !pointer.shift) {
        close_polygon();
        return;
    }
    if (tool_ == "move") return;
    // Every other tool takes it as another press.
    press(pointer);
}

void SnippetMasks::move(const MaskPointer& pointer) {
    // The brush outline follows the pointer whatever else is going on.
    hover_ = std::array<int, 2>{static_cast<int>(pointer.x),
                                static_cast<int>(pointer.y)};
    if (panning_) return;
    if (wand_) {
        wand_drag(pointer);
        return;
    }
    if (painting_) {
        stroke_to(pointer);
    } else if (!polygon_.empty()) {
        polygon_cursor_ = PolygonPoint{pointer.x, pointer.y};
    }
}

void SnippetMasks::release(const MaskPointer& pointer) {
    if (panning_ && (pointer.button == MaskButton::Middle ||
                     pointer.button == MaskButton::Left)) {
        panning_ = false;
        return;
    }
    const bool left_or_right =
        pointer.button == MaskButton::Left || pointer.button == MaskButton::Right;
    if (wand_ && left_or_right) {
        wand_.reset();
        wand_finished();
        return;
    }
    if (painting_ && left_or_right) {
        painting_ = false;
        last_.reset();
        blocked_.reset();
        emit_masks();
        refresh_stats();
    }
}

void SnippetMasks::left() { hover_.reset(); }

// -- strokes --------------------------------------------------------------------------------

std::optional<Bitmap> SnippetMasks::walls(const std::string& name) const {
    // The pixels ``name`` may not take: every other mask's, unless masks
    // may overlap.
    if (allow_overlap_) return std::nullopt;
    const auto own = layers_.find(name);
    if (own == layers_.end()) return std::nullopt;
    std::optional<Bitmap> out;
    for (const auto& [other, layer] : layers_) {
        if (other == name) continue;
        if (!out) out = Bitmap(own->second.width, own->second.height);
        for (size_t i = 0; i < out->bits.size(); ++i) out->bits[i] |= layer.bits[i];
    }
    return out;
}

const Bitmap* SnippetMasks::stroke_wall() {
    // Built at the stroke's first stamp and kept to its end: a drag is
    // hundreds of stamps, and the other masks cannot change under it.
    if (allow_overlap_) return nullptr;
    const auto name = active();
    if (!name) return nullptr;
    if (!blocked_) {
        blocked_ = walls(*name);
        if (!blocked_) return nullptr;
    }
    return &*blocked_;
}

void SnippetMasks::stamp(int cx, int cy) {
    const auto name = active();
    if (!name) return;
    const auto found = layers_.find(*name);
    if (found == layers_.end()) return;
    Bitmap& layer = found->second;
    const double r = std::max(0.5, brush_ / 2.0);
    int x_lo = std::max(0, static_cast<int>(cx - r));
    int x_hi = std::min(layer.width, static_cast<int>(cx + r) + 1);
    int y_lo = std::max(0, static_cast<int>(cy - r));
    int y_hi = std::min(layer.height, static_cast<int>(cy + r) + 1);
    if (frame_) {
        // A stroke stops at the snippet's own frame.
        x_lo = std::max(x_lo, frame_->x);
        x_hi = std::min(x_hi, frame_->x + frame_->width);
        y_lo = std::max(y_lo, frame_->y);
        y_hi = std::min(y_hi, frame_->y + frame_->height);
    }
    if (x_hi <= x_lo || y_hi <= y_lo) return;
    // Erasing is never stopped: it only takes from this mask, so it makes
    // no overlap.
    const Bitmap* wall = stroke_value_ ? stroke_wall() : nullptr;
    const double reach = r * r;
    for (int y = y_lo; y < y_hi; ++y) {
        for (int x = x_lo; x < x_hi; ++x) {
            const std::int64_t dx = x - cx;
            const std::int64_t dy = y - cy;
            if (static_cast<double>(dx * dx + dy * dy) > reach) continue;
            if (wall && wall->at(x, y)) continue;
            layer.set(x, y, stroke_value_);
        }
    }
}

void SnippetMasks::stroke_to(const MaskPointer& pointer) {
    // Stamped along the way from the last point, so a fast drag leaves no
    // gaps.
    const int x = static_cast<int>(pointer.x);
    const int y = static_cast<int>(pointer.y);
    if (!last_) {
        stamp(x, y);
    } else {
        const int lx = (*last_)[0];
        const int ly = (*last_)[1];
        const int steps = std::max(1, std::max(std::abs(x - lx), std::abs(y - ly)));
        for (int i = 0; i <= steps; ++i) {
            const double t = static_cast<double>(i) / static_cast<double>(steps);
            stamp(round_even(static_cast<double>(lx) + static_cast<double>(x - lx) * t),
                  round_even(static_cast<double>(ly) + static_cast<double>(y - ly) * t));
        }
    }
    last_ = std::array<int, 2>{x, y};
    touch();
}

void SnippetMasks::abandon_stroke() {
    painting_ = false;
    last_.reset();
    blocked_.reset();
}

// -- the polygon -----------------------------------------------------------------------------

void SnippetMasks::polygon_click(const MaskPointer& pointer) {
    // The first click begins a shape, to fill in (left) or cut out (right);
    // after it a left click adds a corner, or closes the shape on the first
    // corner, and a right click takes the last corner back.
    const PolygonPoint point{pointer.x, pointer.y};
    if (polygon_.empty()) {
        if (pointer.button != MaskButton::Left && pointer.button != MaskButton::Right) {
            return;
        }
        polygon_erase_ = pointer.button == MaskButton::Right;
        polygon_ = {point};
    } else if (pointer.button == MaskButton::Right) {
        polygon_.pop_back();
    } else if (pointer.button == MaskButton::Left) {
        const PolygonPoint& first = polygon_.front();
        const double near = python_hypot((point.x - first.x) * pointer.scale,
                                         (point.y - first.y) * pointer.scale);
        if (polygon_.size() >= 3 && near <= kPolygonClosePx) {
            close_polygon();
            return;
        }
        polygon_.push_back(point);
    }
    if (polygon_.empty()) {
        polygon_cursor_.reset();
    } else {
        polygon_cursor_ = point;
    }
}

void SnippetMasks::close_polygon() {
    // Fewer than three corners enclose nothing, and are dropped.
    const std::vector<PolygonPoint> points = std::move(polygon_);
    polygon_.clear();
    polygon_cursor_.reset();
    if (points.size() >= 3) polygon_drawn(points, polygon_erase_);
}

bool SnippetMasks::polygon_key(SnippetKey key) {
    if (tool_ != kMaskToolPolygon || polygon_.empty()) return false;
    if (key == SnippetKey::Enter) {
        close_polygon();
    } else if (key == SnippetKey::Backspace) {
        polygon_.pop_back();
        if (polygon_.empty()) polygon_cursor_.reset();
    } else if (key == SnippetKey::Escape) {
        polygon_.clear();
        polygon_cursor_.reset();
    } else {
        return false;
    }
    return true;
}

void SnippetMasks::polygon_drawn(const std::vector<PolygonPoint>& points,
                                 bool erase) {
    // Like a stroke: one commit, stopped at the other masks, and a cut
    // only ever takes from this one.
    const auto name = active();
    if (!name || unreadable_) return;
    const auto found = layers_.find(*name);
    if (found == layers_.end()) return;
    Bitmap& layer = found->second;
    Bitmap shape = polygon_mask(points, layer.width, layer.height);
    if (frame_) {
        // The surround of a context window is for looking.
        Bitmap kept(shape.width, shape.height);
        paste(kept, *frame_, cut(shape, *frame_));
        shape = std::move(kept);
    }
    if (erase) {
        for (size_t i = 0; i < layer.bits.size(); ++i) {
            if (shape.bits[i]) layer.bits[i] = 0;
        }
    } else {
        const std::optional<Bitmap> wall = walls(*name);
        for (size_t i = 0; i < layer.bits.size(); ++i) {
            if (shape.bits[i] && !(wall && wall->bits[i])) layer.bits[i] = 1;
        }
    }
    touch();
    emit_masks();
    refresh_stats();
}

// -- the wand --------------------------------------------------------------------------------

void SnippetMasks::wand_press(const MaskPointer& pointer) {
    if (pointer.button != MaskButton::Left && pointer.button != MaskButton::Right) {
        return;
    }
    const int x = static_cast<int>(pointer.x);
    const int y = static_cast<int>(pointer.y);
    wand_ = WandPress{x, y, pointer.button == MaskButton::Right,
                      pointer.x * pointer.scale, tolerance_};
    wand_changed(x, y, tolerance_, wand_->erase);
}

void SnippetMasks::wand_drag(const MaskPointer& pointer) {
    // Right for more, left for less: by how far from the press, however
    // the pointer got there.
    const int before = tolerance_;
    set_tolerance(wand_->began +
                  round_even((pointer.x * pointer.scale - wand_->pressed_at) /
                             kWandDragPx));
    if (tolerance_ != before) {
        wand_changed(wand_->x, wand_->y, tolerance_, wand_->erase);
    }
}

void SnippetMasks::wand_changed(int x, int y, int tolerance, bool erase) {
    // The patch that looks like pixel (x, y), as shown - to be taken (or
    // taken away) when the button is let go.
    wand_pending_.reset();
    const auto name = active();
    const auto found = name ? layers_.find(*name) : layers_.end();
    if (found == layers_.end() || !shown_ ||
        shown_->width != found->second.width ||
        shown_->height != found->second.height) {
        set_preview(nullptr, false);
        return;
    }
    const Bitmap& layer = found->second;
    // On the snippet's own frame, whole window or not.
    const raster::Window part = frame_part(frame_, layer);
    const int xs = x - part.x;
    const int ys = y - part.y;
    if (!(0 <= xs && xs < part.width && 0 <= ys && ys < part.height)) {
        set_preview(nullptr, false);    // the surround: nothing
        return;
    }
    std::vector<std::uint8_t> pixels;
    pixels.reserve(static_cast<size_t>(part.width) * part.height * 3);
    for (int row = 0; row < part.height; ++row) {
        const std::uint8_t* first = shown_->at(part.x, part.y + row);
        pixels.insert(pixels.end(), first, first + static_cast<size_t>(part.width) * 3);
    }
    const DisplayPixels view{part.width, part.height, 3, pixels.data()};
    // A drag changes the tolerance, not the pixel: how unlike it the rest
    // is was settled at the press.
    if (!wand_difference_ || wand_difference_->x != x || wand_difference_->y != y) {
        wand_difference_ = WandDifference{x, y, *pixel_difference(view, xs, ys)};
    }
    const ByteImage& difference = wand_difference_->difference;
    Bitmap taken;
    if (erase) {
        // Only ever from this mask.
        taken = similar_region(view, xs, ys, tolerance, nullptr, &difference);
        const Bitmap own = cut(layer, part);
        for (size_t i = 0; i < taken.bits.size(); ++i) taken.bits[i] &= own.bits[i];
    } else {
        const std::optional<Bitmap> wall = walls(*name);
        std::optional<Bitmap> barrier;
        if (wall) barrier = cut(*wall, part);
        taken = similar_region(view, xs, ys, tolerance, barrier ? &*barrier : nullptr,
                               &difference);
    }
    Bitmap region(layer.width, layer.height);
    paste(region, part, taken);
    wand_pending_ = WandPending{*name, region, erase};
    set_preview(&region, erase);
}

void SnippetMasks::wand_finished() {
    // What was shown is done: one commit, or none when nothing changes.
    std::optional<WandPending> pending = std::move(wand_pending_);
    wand_pending_.reset();
    set_preview(nullptr, false);
    if (!pending) return;
    const auto found = layers_.find(pending->name);
    if (found == layers_.end() || !same_size(found->second, pending->region)) return;
    Bitmap& layer = found->second;
    const Bitmap& region = pending->region;
    bool changed = false;
    for (size_t i = 0; i < layer.bits.size() && !changed; ++i) {
        changed = pending->erase ? (layer.bits[i] && region.bits[i])
                                 : (region.bits[i] && !layer.bits[i]);
    }
    if (!changed) return;
    for (size_t i = 0; i < layer.bits.size(); ++i) {
        if (!region.bits[i]) continue;
        layer.bits[i] = pending->erase ? 0 : 1;
    }
    touch();
    emit_masks();
    refresh_stats();
}

void SnippetMasks::set_preview(const Bitmap* region, bool erase) {
    touch();
    if (region == nullptr) {
        preview_.reset();
        return;
    }
    preview_ = *region;
    preview_erase_ = erase;
    // Tinted with the mask's colour, or dark: the hole it would leave.
    preview_colour_ = {0, 0, 0, kPreviewAlpha};
    if (!erase) {
        if (const auto name = colour_name()) {
            const auto at = std::find(order_.begin(), order_.end(), *name);
            const auto& colour =
                kMaskColours[static_cast<size_t>(at - order_.begin()) % kMaskColours.size()];
            preview_colour_ = {colour[0], colour[1], colour[2], kPreviewAlpha};
        }
    }
}

std::optional<std::string> SnippetMasks::colour_name() const {
    // The mask in hand, when it is on the list.
    const auto name = active();
    if (!name || std::find(order_.begin(), order_.end(), *name) == order_.end()) {
        return std::nullopt;
    }
    return name;
}

// -- keys ---------------------------------------------------------------------------------------

bool SnippetMasks::key_pressed(SnippetKey key, char character) {
    // Enter, Backspace and Escape, while a shape is being clicked out -
    // and only then.
    if (polygon_key(key)) return true;
    if (key == SnippetKey::LeftBracket || key == SnippetKey::RightBracket) {
        step_brush(key == SnippetKey::RightBracket ? 1 : -1);
        return true;
    }
    if (key == SnippetKey::Character && (character == 'H' || character == 'h')) {
        // Held: the masks are not drawn until it is let go.
        set_peek(true);
        return true;
    }
    return false;
}

void SnippetMasks::key_released(SnippetKey key, char character) {
    if (key == SnippetKey::Character && (character == 'H' || character == 'h')) {
        set_peek(false);
    }
}

void SnippetMasks::set_peek(bool peek) {
    if (peek == peek_) return;
    peek_ = peek;
    touch();
}

// -- the brush, the wand, overlap ----------------------------------------------------------------

void SnippetMasks::set_brush(int px) {
    brush_ = std::max(kBrushMinPx, std::min(kBrushMaxPx, px));
}

void SnippetMasks::step_brush(int direction) {
    const int size = brush_;
    const int step = std::max(1, round_even(size * 0.2));
    set_brush(size + step * (direction > 0 ? 1 : -1));
}

void SnippetMasks::set_tolerance(int tolerance) {
    tolerance_ = std::max(0, std::min(255, tolerance));
}

void SnippetMasks::set_allow_overlap(bool allow) {
    allow_overlap_ = allow;
    blocked_.reset();
}

int SnippetMasks::speck_limit() const {
    const Bitmap cells = footprint_cells(brush_);
    return static_cast<int>(std::count(cells.bits.begin(), cells.bits.end(), 1));
}

Bitmap SnippetMasks::footprint_cells(int brush_px) {
    // MUST be what stamp() paints: the outline drawn is this set's.
    const double r = std::max(0.5, brush_px / 2.0);
    const int reach = static_cast<int>(r) + 1;
    const int side = 2 * reach + 1;
    Bitmap cells(side, side);
    for (int iy = 0; iy < side; ++iy) {
        for (int ix = 0; ix < side; ++ix) {
            const std::int64_t dx = ix - reach;
            const std::int64_t dy = iy - reach;
            cells.set(ix, iy, static_cast<double>(dx * dx + dy * dy) <= r * r);
        }
    }
    return cells;
}

std::vector<std::array<int, 4>> SnippetMasks::footprint_edges(int brush_px) {
    // A segment wherever a painted cell borders an unpainted one: the
    // pixelated edge of the brush.
    const Bitmap cells = footprint_cells(brush_px);
    const int reach = cells.height / 2;
    const int h = cells.height;
    const int w = cells.width;
    std::vector<std::array<int, 4>> edges;
    for (int iy = 0; iy < h; ++iy) {
        for (int ix = 0; ix < w; ++ix) {
            if (!cells.at(ix, iy)) continue;
            const int dx = ix - reach;
            const int dy = iy - reach;
            if (iy == 0 || !cells.at(ix, iy - 1)) edges.push_back({dx, dy, dx + 1, dy});
            if (iy == h - 1 || !cells.at(ix, iy + 1)) {
                edges.push_back({dx, dy + 1, dx + 1, dy + 1});
            }
            if (ix == 0 || !cells.at(ix - 1, iy)) edges.push_back({dx, dy, dx, dy + 1});
            if (ix == w - 1 || !cells.at(ix + 1, iy)) {
                edges.push_back({dx + 1, dy, dx + 1, dy + 1});
            }
        }
    }
    return edges;
}

// -- the masks --------------------------------------------------------------------------------

std::optional<std::string> SnippetMasks::active() const {
    if (!active_row_) return std::nullopt;
    return order_[static_cast<size_t>(*active_row_)];
}

std::vector<MaskRow> SnippetMasks::rows() const {
    std::vector<MaskRow> out;
    for (size_t i = 0; i < order_.size(); ++i) {
        MaskRow row;
        row.name = order_[i];
        row.unreadable = undecodable_.count(order_[i]) != 0;
        row.colour = kMaskColours[i % kMaskColours.size()];
        row.current = active_row_ && static_cast<size_t>(*active_row_) == i;
        out.push_back(std::move(row));
    }
    return out;
}

const Bitmap* SnippetMasks::layer(const std::string& name) const {
    const auto found = layers_.find(name);
    return found == layers_.end() ? nullptr : &found->second;
}

void SnippetMasks::set_active_row(const std::optional<std::string>& select) {
    // The list filled again: ``select``'s row current (the last of that
    // name), else with nothing asked for the first.
    active_row_.reset();
    if (select) {
        for (size_t i = 0; i < order_.size(); ++i) {
            if (order_[i] == *select) active_row_ = static_cast<int>(i);
        }
    } else if (!order_.empty()) {
        active_row_ = 0;
    }
    blocked_.reset();
    touch();
}

void SnippetMasks::pick_mask(int row) {
    if (row < 0 || static_cast<size_t>(row) >= order_.size()) return;
    if (active_row_ && *active_row_ == row) return;     // no change
    active_row_ = row;
    blocked_.reset();
    touch();
    refresh_stats();
}

void SnippetMasks::add_mask() {
    // No prompt: the name is already chosen, in the picker above.
    if (!editable_ || !current_) return;
    const std::string name = active_mask_name();
    if (name.empty()) {
        name_note_ = "Type or pick a mask name first.";
        return;
    }
    name_note_.clear();
    if (layers_.count(name) || undecodable_.count(name)) {
        // Already here: put it in hand rather than refuse.
        set_active_row(name);
        refresh_stats();
        return;
    }
    layers_[name] = Bitmap(window_.width, window_.height);
    order_.push_back(name);
    // A typed name joins the project's, so the next snippet can be given
    // it without typing it again. (The picker keeps its text.)
    if (std::find(mask_names_.begin(), mask_names_.end(), name) == mask_names_.end()) {
        mask_names_.push_back(name);
        if (on_mask_names_changed) on_mask_names_changed(mask_names_);
    }
    set_active_row(name);
    emit_masks();
    // The readout is the new mask's now, not the last one's (3.0.0).
    refresh_stats();
}

void SnippetMasks::delete_mask() {
    if (!editable_) return;
    const auto name = active();
    if (!name || !current_) return;
    layers_.erase(*name);
    stored_.erase(*name);
    undecodable_.erase(*name);
    const auto at = std::find(order_.begin(), order_.end(), *name);
    if (at != order_.end()) order_.erase(at);
    std::optional<std::string> next;
    if (!order_.empty()) next = order_.front();
    set_active_row(next);
    emit_masks();
    refresh_stats();
}

std::optional<std::string> SnippetMasks::tidy_target() {
    // The mask in hand, if it can be edited.
    const auto name = active();
    if (!name || !layers_.count(*name) || unreadable_) return std::nullopt;
    set_tidy_note("");
    return name;
}

template <typename Op>
Bitmap SnippetMasks::tidied_in_frame(const std::string& name, Op op) const {
    // On the frame's part alone: judged on the whole window and cut to the
    // frame after, Remove Specks would keep a blob in the surround as the
    // largest piece and Grow would reach in from it.
    const Bitmap& layer = layers_.at(name);
    const raster::Window part = frame_part(frame_, layer);
    const std::optional<Bitmap> wall = walls(name);
    std::optional<Bitmap> wall_part;
    if (wall) wall_part = cut(*wall, part);
    const Bitmap done = op(cut(layer, part), wall_part ? &*wall_part : nullptr);
    Bitmap out = layer;
    paste(out, part, done);
    return out;
}

bool SnippetMasks::tidied(const std::string& name, const Bitmap& tidied) {
    // One commit, or none when nothing changed.
    Bitmap& layer = layers_.at(name);
    if (tidied == layer) return false;
    layer = tidied;
    touch();
    emit_masks();
    refresh_stats();
    return true;
}

void SnippetMasks::grow() {
    if (!editable_) return;
    if (const auto name = tidy_target()) {
        tidied(*name, tidied_in_frame(*name, [](const Bitmap& part, const Bitmap* wall) {
                   return geolabeller::grow(part, wall);
               }));
    }
}

void SnippetMasks::shrink() {
    if (!editable_) return;
    if (const auto name = tidy_target()) {
        tidied(*name, tidied_in_frame(*name, [](const Bitmap& part, const Bitmap*) {
                   return geolabeller::shrink(part);
               }));
    }
}

void SnippetMasks::remove_specks() {
    if (!editable_) return;
    const auto name = tidy_target();
    if (!name) return;
    const int limit = speck_limit();
    std::int64_t removed = 0;
    tidied(*name, tidied_in_frame(*name, [&](const Bitmap& part, const Bitmap*) {
               Tidied done = geolabeller::remove_specks(part, limit);
               removed = done.changed;
               return done.mask;
           }));
    const std::string brush = " (" + std::to_string(limit) + " px).";
    set_tidy_note(removed ? "Removed " + std::to_string(removed) + " speck" +
                                (removed != 1 ? "s" : "") +
                                " - pieces smaller than the brush" + brush
                          : "No specks: no separate piece of '" + *name +
                                "' is smaller than the brush" + brush);
}

void SnippetMasks::fill_enclosed() {
    // The other masks are walls: a shadow drawn up to the hull is closed
    // by the hull's edge, and the fill stops there.
    if (!editable_) return;
    const auto name = active();
    if (!name || !layers_.count(*name)) return;
    std::int64_t added = 0;
    const Bitmap filled =
        tidied_in_frame(*name, [&](const Bitmap& part, const Bitmap* wall) {
            Tidied done = geolabeller::fill_enclosed(part, wall);
            added = done.changed;
            return done.mask;
        });
    if (added == 0) {
        if (on_message) {
            on_message("Nothing enclosed",
                       "'" + *name +
                           "' does not fully enclose any area - the outline "
                           "probably has a gap. Close the hull and try again.");
        }
        return;
    }
    layers_.at(*name) = filled;
    touch();
    emit_masks();
    refresh_stats();
}

// -- mask names ------------------------------------------------------------------------------

void SnippetMasks::set_mask_names(const std::vector<std::string>& names) {
    mask_names_ = names;
    // Whatever name was in the picker stays; with none, the first.
    if (name_text_.empty() && !mask_names_.empty()) name_text_ = mask_names_.front();
}

std::string SnippetMasks::active_mask_name() const { return python_strip(name_text_); }

void SnippetMasks::set_mask_name_text(const std::string& text) {
    if (text == name_text_) return;
    name_text_ = text;
    name_note_.clear();
}

void SnippetMasks::choose_mask_name(const std::string& name) {
    // Choosing "hull" when the snippet has a hull means paint the hull.
    set_mask_name_text(name);
    const std::string wanted = active_mask_name();
    if (!wanted.empty() && layers_.count(wanted) && wanted != active()) {
        set_active_row(wanted);
        refresh_stats();
    }
}

// -- storing and the readout ----------------------------------------------------------------

void SnippetMasks::emit_masks() {
    if (!current_) return;
    Json entries = Json::array();
    for (const std::string& name : order_) {
        if (undecodable_.count(name)) {
            entries.push_back(stored_.at(name));
            continue;
        }
        const auto layer = layers_.find(name);
        if (layer == layers_.end()) return;
        const auto previous = stored_.find(name);
        const Json* before = previous == stored_.end() ? nullptr : &previous->second;
        std::optional<Json> entry =
            image_size_ ? merged_entry(name, window_.x, window_.y, layer->second, before,
                                       (*image_size_)[0], (*image_size_)[1])
                        : merged_entry(name, window_.x, window_.y, layer->second, before);
        if (!entry) return;             // where Python raises: nothing stored
        entries.push_back(std::move(*entry));
    }
    stored_.clear();
    for (const Json& entry : entries) {
        stored_[entry.at("name").is_string() ? entry.at("name").get<std::string>()
                                             : python_str(entry.at("name"))] = entry;
    }
    masks_ = entries;
    if (on_masks_changed) on_masks_changed(*current_, keys_sorted(masks_));
}

void SnippetMasks::refresh_stats() {
    if (unreadable_) {
        stats_ = "Image unreadable - masks shown read-only.\n" +
                 (current_ ? image_path_ : std::string());
        return;
    }
    const auto name = active();
    if (!name || !raw_ || !layers_.count(*name)) {
        stats_ = "-";
        return;
    }
    Bitmap layer = layers_.at(*name);
    RawWindow raw = *raw_;
    if (frame_) {
        // The snippet's readout: object against the background of its own
        // frame, not of the window round it.
        layer = cut(layer, *frame_);
        raw = cut(raw, *frame_);
    }
    if (!totals_ && any(layer)) totals_ = window_totals(raw, nodata_);
    const std::optional<MaskStatistics> stats =
        mask_statistics(raw, layer, nodata_, totals_ ? &*totals_ : nullptr);
    if (!stats) {
        stats_ = "Paint some pixels to compare the object's raw values with the "
                 "background.";
        return;
    }
    std::string text = "'" + *name + "': " + std::to_string(stats->pixels_object) +
                       " px object, " + std::to_string(stats->pixels_background) +
                       " px background";
    for (size_t band = 0; band < stats->object_mean.size(); ++band) {
        text += "\nB" + std::to_string(band + 1) + ": obj " +
                python_fixed(stats->object_mean[band], 1) + kPlusMinus +
                python_fixed(stats->object_std[band], 1) + "  bg " +
                python_fixed(stats->background_mean[band], 1) + kPlusMinus +
                python_fixed(stats->background_std[band], 1);
    }
    stats_ = std::move(text);
}

// -- drawing ----------------------------------------------------------------------------------

std::vector<std::uint8_t> SnippetMasks::overlay_rgba() const {
    if (!current_) return {};
    const int w = window_.width;
    const int h = window_.height;
    std::vector<std::uint8_t> out(static_cast<size_t>(w) * h * 4, 0);
    if (!section_shown_ || peek_) return out;
    const auto in_hand = active();
    for (const std::string& name : order_) {
        const auto found = layers_.find(name);
        if (found == layers_.end()) continue;
        const Bitmap& layer = found->second;
        if (layer.width != w || layer.height != h) continue;
        const size_t index = static_cast<size_t>(
            std::find(order_.begin(), order_.end(), name) - order_.begin());
        const auto& colour = kMaskColours[index % kMaskColours.size()];
        const std::uint8_t alpha = in_hand && *in_hand == name ? kActiveMaskAlpha
                                                               : kOtherMaskAlpha;
        for (size_t i = 0; i < layer.bits.size(); ++i) {
            if (layer.bits[i]) blend(&out[i * 4], colour, alpha);
        }
    }
    if (preview_ && preview_->width == w && preview_->height == h) {
        const std::array<std::uint8_t, 3> colour{preview_colour_[0], preview_colour_[1],
                                                 preview_colour_[2]};
        for (size_t i = 0; i < preview_->bits.size(); ++i) {
            if (preview_->bits[i]) blend(&out[i * 4], colour, preview_colour_[3]);
        }
    }
    return out;
}

std::array<std::uint8_t, 4> SnippetMasks::polygon_fill() const {
    if (!polygon_erase_) {
        if (const auto name = colour_name()) {
            const auto at = std::find(order_.begin(), order_.end(), *name);
            const auto& colour =
                kMaskColours[static_cast<size_t>(at - order_.begin()) % kMaskColours.size()];
            return {colour[0], colour[1], colour[2], 80};
        }
    }
    return {0, 0, 0, 140};
}

std::vector<MaskSegment> SnippetMasks::brush_outline() const {
    const auto name = active();
    if (tool_ != kMaskToolPaint || !section_shown_ || !hover_ || panning_ || !name ||
        !layers_.count(*name)) {
        return {};
    }
    const double cx = (*hover_)[0];
    const double cy = (*hover_)[1];
    std::vector<MaskSegment> out;
    for (const auto& [x1, y1, x2, y2] : footprint_edges(brush_)) {
        out.push_back({cx + x1, cy + y1, cx + x2, cy + y2});
    }
    return out;
}

}  // namespace geolabeller::view
