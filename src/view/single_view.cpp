#include "view/single_view.h"

#include <algorithm>
#include <cmath>

#include "raster/display_read.h"

namespace geolabeller::view {

namespace {

// Python's round() of a float to a whole number: halves to even.
int round_even(double value) { return static_cast<int>(std::nearbyint(value)); }

}  // namespace

int display_scale(int size_px) {
    return std::max(1, std::min(4, kMaxDisplayPx / std::max(1, size_px)));
}

raster::RgbImage apply_display_adjust(const raster::RgbImage& rgb,
                                      int brightness, int contrast) {
    if (brightness == 0 && contrast == 0) return rgb;
    // -100..100 to 0..(near) 2: -100 flattens, +100 about doubles the
    // spread; below 1 it is capped short of 0.
    const double gain = contrast >= 0 ? 1.0 + contrast / 100.0
                                      : std::max(0.02, 1.0 + contrast / 110.0);
    // numpy's float32 throughout: each Python number cast to it first.
    const float gain32 = static_cast<float>(gain);
    const float lift = static_cast<float>(brightness * 1.27);
    raster::RgbImage out = rgb;
    for (std::uint8_t& value : out.rgb) {
        float v = (static_cast<float>(value) - 128.0f) * gain32;
        v = v + 128.0f;
        v = v + lift;
        v = std::min(255.0f, std::max(0.0f, v));
        value = static_cast<std::uint8_t>(v);
    }
    return out;
}

int shown_size(int size_px, int factor) {
    return factor > 1 ? std::min(size_px * factor, kContextMaxPx) : size_px;
}

raster::Window frame_in_window(double pixel_x, double pixel_y, int size_px,
                               int image_width, int image_height,
                               const raster::Window& window) {
    const raster::Window own = raster::snippet_frame(
        pixel_x, pixel_y, size_px, image_width, image_height);
    // The record's size places the frame and the file's gives the window:
    // a cropped copy could put the one past the other.
    const int w = std::min(own.width, window.width);
    const int h = std::min(own.height, window.height);
    return raster::Window{
        std::max(0, std::min(own.x - window.x, window.width - w)),
        std::max(0, std::min(own.y - window.y, window.height - h)), w, h};
}

// -- the viewport and the snippet ------------------------------------------------------

void SingleView::set_viewport(int width, int height) {
    viewport_ = {std::max(1, width), std::max(1, height)};
    resized();
}

void SingleView::set_snippet(int width, int height,
                             std::optional<std::pair<double, double>> focus) {
    size_ = {width, height};
    frame_.reset();             // the host sets a context frame after
    const auto before = focus_;
    focus_ = focus;
    scale_ = kept_ ? *kept_
                   : static_cast<double>(display_scale(std::max(width, height)));
    resized();
    if (kept_ && before && focus) {
        scroll_by((focus->first - before->first) * scale_,
                  (focus->second - before->second) * scale_);
    }
}

// -- the zoom ----------------------------------------------------------------------------

void SingleView::set_zoom(double scale,
                          std::optional<std::array<int, 2>> anchor) {
    scale = std::max(kMinZoom, std::min(kMaxZoom, scale));
    if (scale == scale_) return;
    kept_ = scale;
    view_moved();
    const double old = scale_;
    // Where the anchor sits in the viewport, before the canvas changes size.
    std::array<int, 2> in_viewport{0, 0};
    if (anchor) {
        in_viewport = {(*anchor)[0] + canvas_x(), (*anchor)[1] + canvas_y()};
    }
    const double ax = anchor ? (*anchor)[0] / old : size_[0] / 2.0;
    const double ay = anchor ? (*anchor)[1] / old : size_[1] / 2.0;
    scale_ = scale;
    resized();
    if (anchor) {
        set_bar(0, round_even(ax * scale - in_viewport[0]));
        set_bar(1, round_even(ay * scale - in_viewport[1]));
    }
}

void SingleView::wheel(bool in, std::array<int, 2> anchor) {
    set_zoom(scale_ * (in ? kWheelFactor : 1.0 / kWheelFactor), anchor);
}

void SingleView::reset_zoom() {
    kept_.reset();
    view_moved();
    scale_ = static_cast<double>(display_scale(std::max(size_[0], size_[1])));
    resized();
}

// -- where the canvas is ---------------------------------------------------------------

int SingleView::canvas_width() const {
    return std::max(1, round_even(size_[0] * scale_));
}

int SingleView::canvas_height() const {
    return std::max(1, round_even(size_[1] * scale_));
}

int SingleView::scroll_max_x() const {
    return std::max(0, canvas_width() - viewport_[0]);
}

int SingleView::scroll_max_y() const {
    return std::max(0, canvas_height() - viewport_[1]);
}

int SingleView::canvas_x() const {
    // QStyle::alignedRect's centring: each half taken on its own.
    const int width = canvas_width();
    return width < viewport_[0] ? viewport_[0] / 2 - width / 2 : -scroll_[0];
}

int SingleView::canvas_y() const {
    const int height = canvas_height();
    return height < viewport_[1] ? viewport_[1] / 2 - height / 2 : -scroll_[1];
}

void SingleView::resized() {
    // The scroll bars' range follows the canvas; a value past it comes in.
    scroll_[0] = std::max(0, std::min(scroll_max_x(), scroll_[0]));
    scroll_[1] = std::max(0, std::min(scroll_max_y(), scroll_[1]));
}

void SingleView::set_bar(int axis, double value) {
    const int most = axis == 0 ? scroll_max_x() : scroll_max_y();
    scroll_[axis] = std::max(0, std::min(most, static_cast<int>(value)));
}

void SingleView::scroll_to(int x, int y) {
    set_bar(0, x);
    set_bar(1, y);
    view_moved();
}

void SingleView::pan(int dx, int dy) {
    set_bar(0, scroll_[0] - dx);
    set_bar(1, scroll_[1] - dy);
    view_moved();
}

void SingleView::scroll_by(double dx, double dy) {
    // With whatever the last move was left owing.
    const double deltas[2] = {dx, dy};
    for (int axis = 0; axis < 2; ++axis) {
        const double wanted = scroll_[axis] + deltas[axis] + owed_[axis];
        set_bar(axis, round_even(wanted));
        owed_[axis] = wanted - scroll_[axis];
    }
}

void SingleView::centre_on(double x, double y) {
    // Qt's ensureVisible, with half the viewport for its margins.
    const int at[2] = {round_even(x * scale_), round_even(y * scale_)};
    for (int axis = 0; axis < 2; ++axis) {
        const int view = viewport_[axis];
        const int margin = view / 2;
        const int most = axis == 0 ? scroll_max_x() : scroll_max_y();
        if (at[axis] - margin < scroll_[axis]) {
            set_bar(axis, std::max(0, at[axis] - margin));
        } else if (at[axis] > scroll_[axis] + view - margin) {
            set_bar(axis, std::min(at[axis] - view + margin, most));
        }
    }
    owed_ = {0.0, 0.0};
}

// -- the canvas's points ------------------------------------------------------------------

std::pair<double, double> SingleView::to_snippet(double x, double y) const {
    return {x / scale_, y / scale_};
}

std::array<int, 2> SingleView::to_pixel(double x, double y) const {
    return {static_cast<int>(x / scale_), static_cast<int>(y / scale_)};
}

bool SingleView::in_frame(double x, double y) const {
    if (!frame_) return true;
    const auto [px, py] = to_pixel(x, y);
    return frame_->x <= px && px < frame_->x + frame_->width &&
           frame_->y <= py && py < frame_->y + frame_->height;
}

double SingleView::arrow_half_px() const {
    const int w = frame_ ? frame_->width : size_[0];
    const int h = frame_ ? frame_->height : size_[1];
    return 0.35 * std::min(w, h) * scale_;
}

}  // namespace geolabeller::view
