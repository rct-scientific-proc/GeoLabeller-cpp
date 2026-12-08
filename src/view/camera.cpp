#include "view/camera.h"

namespace geolabeller::view {

void Camera::resize(double width, double height) {
    width_ = std::max(1.0, width);
    height_ = std::max(1.0, height);
}

Point Camera::to_world(double sx, double sy) const {
    return {centre_.x + (sx - width_ / 2.0) * scale_,
            centre_.y - (sy - height_ / 2.0) * scale_};
}

Point Camera::to_screen(double wx, double wy) const {
    return {(wx - centre_.x) / scale_ + width_ / 2.0,
            (centre_.y - wy) / scale_ + height_ / 2.0};
}

Rect Camera::bounds() const {
    const double half_w = width_ * scale_ / 2.0;
    const double half_h = height_ * scale_ / 2.0;
    return {centre_.x - half_w, centre_.y - half_h, centre_.x + half_w,
            centre_.y + half_h};
}

void Camera::centre_on(double wx, double wy) { centre_ = {wx, wy}; }

double Camera::clamp_scale(double scale) const {
    const double smaller = std::min(width_, height_);
    const double larger = std::max(width_, height_);
    const double low = kMinViewSize / smaller;
    const double high = kMaxViewSize / larger;
    if (!(scale > 0.0) || !std::isfinite(scale)) return scale_;
    return std::clamp(scale, low, high);
}

void Camera::set_scale(double scale) { scale_ = clamp_scale(scale); }

void Camera::pan(double dx, double dy) {
    centre_.x -= dx * scale_;
    centre_.y += dy * scale_;
}

bool Camera::zoom_about(double sx, double sy, double factor) {
    if (!(factor > 0.0)) return false;
    const double wanted = scale_ / factor;
    const double scale = clamp_scale(wanted);
    // At the limit a notch does nothing at all, rather than a part of one.
    if (std::fabs(scale - wanted) > wanted * 1e-12) return false;
    const Point anchor = to_world(sx, sy);
    scale_ = scale;
    centre_.x = anchor.x - (sx - width_ / 2.0) * scale_;
    centre_.y = anchor.y + (sy - height_ / 2.0) * scale_;
    return true;
}

bool Camera::wheel(double sx, double sy, double notches) {
    if (notches == 0.0) return false;
    const double factor = std::pow(kWheelStep, std::fabs(notches));
    return zoom_about(sx, sy, notches > 0.0 ? factor : 1.0 / factor);
}

void Camera::fit(const Rect& rect) {
    const double w = std::max(rect.width(), 1e-9);
    const double h = std::max(rect.height(), 1e-9);
    centre_ = rect.centre();
    scale_ = clamp_scale(std::max(w / width_, h / height_));
}

}  // namespace geolabeller::view
