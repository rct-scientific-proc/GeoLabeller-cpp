#pragma once

// The Snippet Editor's Single view, as a model: the Python app's
// MaskPaintCanvas (app/snippet_editor/single_view.py) in its QScrollArea,
// and the parts of the MaskEditor that frame a snippet
// (app/snippet_editor/mask_section.py) - with no window.
//
// A snippet is shown at a scale, inside a viewport that scrolls over it
// as Qt's scroll area does: a canvas smaller than the viewport is centred
// in it, a larger one scrolls, and the scroll bars run from 0 to how much
// larger it is. The window draws the canvas where this says and hands it
// the wheel, the drags and the clicks.
//
//   * A zoom the user sets is kept: the next snippet opens at it, its
//     label's point where the last one's was (what the scroll bars could
//     not reach is owed to the next).
//   * Fit gives the kept zoom up: each snippet opens fitted again.
//   * A context window shows the snippet's own frame inside a larger
//     window of the image; only the frame takes a tool.
//
// Brightness and contrast are for the eye alone (apply_display_adjust):
// nothing measured or stored passes through them.

#include <array>
#include <optional>
#include <utility>

#include "raster/snippet_read.h"
#include "raster/source.h"

namespace geolabeller::view {

inline constexpr int kSnippetPx = 224;          // the default snippet size
inline constexpr int kMaxDisplayPx = 448;       // the fitted view's cap
inline constexpr double kMinZoom = 0.25;
inline constexpr double kMaxZoom = 32.0;
inline constexpr double kWheelFactor = 1.25;
inline constexpr int kContextMaxPx = 2048;
inline constexpr std::array<int, 3> kContextFactors{2, 3, 4};
inline constexpr int kDefaultContextFactor = 3;
inline constexpr int kSnippetSizeMin = 16;
inline constexpr int kSnippetSizeMax = 2048;
inline constexpr int kSnippetSizeStep = 32;

// The fitted view's whole-number scale: 32 px snippets 4x, 224 px 2x,
// 512 px and more 1x.
int display_scale(int size_px);

// ``rgb`` brightened and contrast-stretched for the eye: both -100..100,
// 0 untouched; contrast pivots on mid-grey. The Python app's numbers,
// in float32 as numpy works them.
raster::RgbImage apply_display_adjust(const raster::RgbImage& rgb,
                                      int brightness, int contrast);

// Is there room for a context window around a snippet of this size?
inline bool context_room(int size_px) { return size_px * 2 <= kContextMaxPx; }
// The side of the window read: the snippet's, or ``factor`` times it
// (capped) for a context window.
int shown_size(int size_px, int factor);

// The snippet's own frame (snippet_frame at ``size_px``) placed in the
// window shown, ``window`` - kept inside it.
raster::Window frame_in_window(double pixel_x, double pixel_y, int size_px,
                               int image_width, int image_height,
                               const raster::Window& window);

class SingleView {
public:
    // -- the viewport ------------------------------------------------------------
    // Its size, in screen pixels: the scroll bars' room follows.
    void set_viewport(int width, int height);
    int viewport_width() const { return viewport_[0]; }
    int viewport_height() const { return viewport_[1]; }

    // -- the snippet --------------------------------------------------------------
    // A snippet of width x height pixels, the label's own point at
    // ``focus`` in them. Fitted, unless a zoom is kept: then at it, and
    // moved to put this label's point where the last one's was.
    void set_snippet(int width, int height,
                     std::optional<std::pair<double, double>> focus);
    int width() const { return size_[0]; }
    int height() const { return size_[1]; }
    const std::optional<std::pair<double, double>>& focus() const {
        return focus_;
    }
    // The snippet's frame inside a context window, in the pixels shown;
    // none when the window is the snippet.
    void set_frame(std::optional<raster::Window> frame) { frame_ = frame; }
    const std::optional<raster::Window>& frame() const { return frame_; }

    // -- the zoom --------------------------------------------------------------------
    double scale() const { return scale_; }
    bool zoom_kept() const { return kept_.has_value(); }
    // Zoom to ``scale`` (clamped), holding the canvas point ``anchor`` under
    // the same place on the screen; none: the middle, the scroll left be.
    // A zoom set is kept.
    void set_zoom(double scale, std::optional<std::array<int, 2>> anchor);
    // The wheel: a notch in (``in``) or out, at the canvas point ``anchor``.
    void wheel(bool in, std::array<int, 2> anchor);
    // Fit: the kept zoom given up, here and for the snippets that follow.
    void reset_zoom();

    // -- where the canvas is -------------------------------------------------------
    // The canvas, in screen pixels: the snippet at its scale, at least 1.
    int canvas_width() const;
    int canvas_height() const;
    int scroll_x() const { return scroll_[0]; }
    int scroll_y() const { return scroll_[1]; }
    int scroll_max_x() const;
    int scroll_max_y() const;
    // The canvas's top-left in the viewport: centred when it is smaller,
    // else scrolled.
    int canvas_x() const;
    int canvas_y() const;
    // The user moved the view (a scroll bar, a pan): where it is now is
    // where they want it, and nothing is owed.
    void scroll_to(int x, int y);
    void pan(int dx, int dy);
    void view_moved() { owed_ = {0.0, 0.0}; }
    // The snippet point (x, y) to the middle of the viewport, as far as
    // the scroll bars reach.
    void centre_on(double x, double y);
    const std::array<double, 2>& owed() const { return owed_; }

    // -- the canvas's points -----------------------------------------------------------
    // A canvas point in the snippet's pixels: fractional, and the whole
    // pixel it falls in.
    std::pair<double, double> to_snippet(double x, double y) const;
    std::array<int, 2> to_pixel(double x, double y) const;
    // Is the canvas point on the snippet's own frame (always, with no
    // context window)?
    bool in_frame(double x, double y) const;
    // Half the orientation arrow, on screen: by the frame when there is
    // one, else by the window.
    double arrow_half_px() const;

private:
    void resized();
    void set_bar(int axis, double value);
    void scroll_by(double dx, double dy);

    std::array<int, 2> viewport_{360, 360};
    std::array<int, 2> size_{kSnippetPx, kSnippetPx};
    double scale_ = static_cast<double>(display_scale(kSnippetPx));
    std::optional<double> kept_;
    std::optional<std::pair<double, double>> focus_;
    std::array<double, 2> owed_{0.0, 0.0};
    std::array<int, 2> scroll_{0, 0};
    std::optional<raster::Window> frame_;
};

}  // namespace geolabeller::view
