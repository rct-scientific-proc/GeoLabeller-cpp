#pragma once

// Where the map is looked at from: the place at the middle of the view and
// how much of the map a screen pixel covers. Positions stay in doubles
// here; the drawing subtracts the camera before anything becomes a float.

#include "view/geometry.h"

namespace geolabeller::view {

class Camera {
public:
    // The smallest the view may be across, in map units (metre-scale is
    // fine), and the largest: a few worlds.
    static constexpr double kMinViewSize = 0.5;
    static constexpr double kMaxViewSize = 4.0 * kWorldWidth;
    // One notch of a classic wheel.
    static constexpr double kWheelStep = 1.15;

    Point centre() const { return centre_; }
    // Map units across one screen pixel.
    double scale() const { return scale_; }
    double width() const { return width_; }
    double height() const { return height_; }

    // The view's size in screen pixels; what is at its middle stays there.
    void resize(double width, double height);

    // Screen pixels (x right, y down, from the view's top-left corner) to
    // the map and back.
    Point to_world(double sx, double sy) const;
    Point to_screen(double wx, double wy) const;
    Rect bounds() const;

    void centre_on(double wx, double wy);
    void set_scale(double scale);
    // Drag: the map follows the pointer by this many screen pixels.
    void pan(double dx, double dy);
    // ``factor`` above 1 zooms in. The place under (sx, sy) stays under
    // it. False at the limit of the zoom, with nothing changed.
    bool zoom_about(double sx, double sy, double factor);
    // ``notches`` of the wheel (120 units each; fractions for a fine
    // wheel), positive in.
    bool wheel(double sx, double sy, double notches);
    // The whole of ``rect`` in view, as large as the view's shape allows.
    void fit(const Rect& rect);

    bool operator==(const Camera&) const = default;

private:
    double clamp_scale(double scale) const;

    Point centre_{};
    double scale_ = 1.0;
    double width_ = 1.0;
    double height_ = 1.0;
};

}  // namespace geolabeller::view
