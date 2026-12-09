#pragma once

// The Snippet Editor's Masks section, as a model: named binary masks
// painted on the snippet in hand - the Python app's MaskEditor and
// MaskSection (app/snippet_editor/mask_section.py) and the mask half of
// its MaskPaintCanvas (app/snippet_editor/single_view.py), with no window.
//
// A snippet carries any number of masks, each a binary layer over the
// window shown, in its own colour. The tools that make them:
//
//   * Paint (P): left-drag paints the mask in hand, right-drag erases;
//     [ and ] make the brush smaller and larger.
//   * Polygon (G): clicks round a shape, a double-click, Enter or a click
//     on the first corner fills it in; begun with a right-click it is cut
//     out instead. Right-click or Backspace takes the last corner back,
//     Escape gives the shape up.
//   * Wand (D): the connected patch that looks like the pixel pressed (as
//     shown, brightness and contrast included) joins the mask, or with the
//     right button leaves it; a drag right or left while the button is
//     down widens or narrows it (the Tolerance), and letting go does it.
//
// With Allow Overlap off (the default) the other masks are walls: no tool
// paints over them and Grow and Fill Enclosed stop at them. Grow, Shrink,
// Remove Specks (pieces smaller than one stamp of the brush) and Fill
// Enclosed tidy the mask in hand. In a context window every tool works on
// the snippet's own frame and nothing else. H held shows the imagery
// under the masks.
//
// Masks are stored whole-image (core/masks.h): every edit merges the
// window into the stored entry and hands the label's whole new list to
// on_masks_changed at once, so the project is never behind the screen. A
// mask whose runs cannot be read is listed, kept exactly as stored and
// never rewritten; an image that cannot be read shows its masks where
// they are, and nothing can be edited.
//
// How a window drives it:
//
//   * a snippet picked: finish_stroke() at once, then show() with what
//     was read once it is read (show(nullptr) for none);
//   * brightness or contrast moved: set_shown_pixels();
//   * every pointer event over the canvas, whatever the tool, in the
//     snippet's pixels (the canvas point over the scale): press(),
//     double_click() for the second press of a double-click, move(),
//     release(), left() as it leaves the canvas;
//   * the keys the window routes to the sections: key_pressed(), and every
//     key let go: key_released(); set_peek(false) as the window loses the
//     keyboard;
//   * the buttons and boxes of the section and the tool row;
//   * and it draws overlay_rgba() over the snippet, the polygon, the brush
//     outline, the list rows and the texts.

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "core/json.h"
#include "core/masks.h"
#include "core/project.h"
#include "core/settings.h"
#include "raster/snippet_read.h"
#include "raster/source.h"
#include "view/snippet_keys.h"

namespace geolabeller::view {

// The tools this model owns, by the ids SnippetEditor::tools() gives them.
inline constexpr const char* kMaskToolPaint = "paint";
inline constexpr const char* kMaskToolPolygon = "polygon";
inline constexpr const char* kMaskToolWand = "wand";

inline constexpr int kBrushDefaultPx = 12;      // diameter, source pixels
inline constexpr int kBrushMinPx = 1;           // the Brush box's range
inline constexpr int kBrushMaxPx = 64;
inline constexpr int kToleranceDefault = 16;    // display levels, 0-255
inline constexpr int kPolygonClosePx = 9;       // on screen: a click this
                                                // near the first corner
inline constexpr int kWandDragPx = 3;           // on screen, per level

// The masks' colours, in the order of a snippet's masks, round again
// after the eighth. Drawn at alpha 150 for the mask in hand, 70 for the
// rest.
inline constexpr std::array<std::array<std::uint8_t, 3>, 8> kMaskColours{{
    {230, 25, 75}, {60, 180, 75}, {0, 130, 200}, {245, 130, 48},
    {145, 30, 180}, {70, 240, 240}, {240, 50, 230}, {230, 190, 60},
}};
inline constexpr std::uint8_t kActiveMaskAlpha = 150;
inline constexpr std::uint8_t kOtherMaskAlpha = 70;
inline constexpr std::uint8_t kPreviewAlpha = 150;

// Where remembered between sessions (the Python app's keys).
inline constexpr const char* kOverlapKey = "mask_editor/allow_overlap";
inline constexpr const char* kWandToleranceKey = "snippet_editor/wand_tolerance";

enum class MaskButton { None, Left, Right, Middle };

// A pointer event over the canvas.
struct MaskPointer {
    double x = 0.0;             // in the snippet's pixels: the canvas point
    double y = 0.0;             // over the scale (SingleView::to_snippet)
    double scale = 1.0;         // screen pixels a snippet pixel
    MaskButton button = MaskButton::None;   // pressed or let go; None: a move
    bool shift = false;
};

// The snippet shown, as the window read it.
struct MaskSnippet {
    LabelId label_id = 0;
    std::string image_path;
    // The label's masks as its entry holds them now.
    Json masks = Json::array();
    // The window shown, in the image's pixels: the snippet, or the context
    // window round it (read_label_window_raw's frame; for an image that
    // cannot be read, snippet_frame on the size the project recorded, else
    // (0, 0, shown, shown)).
    raster::Window window;
    // The snippet's own frame in a context window (frame_in_window), in the
    // window's pixels; none when the window is the snippet.
    std::optional<raster::Window> frame;
    // Did read_label_window_raw read it? If not, nothing is editable.
    bool readable = true;
    // The image's (width, height): recorded, else its header's. Without
    // it masks are stored in the older windowed form.
    std::optional<std::array<int, 2>> image_size;
    // The raw values of the window, for the statistics, and band 1's
    // declared no-data value.
    std::optional<RawWindow> raw;
    std::optional<double> nodata;
    // The window as shown - its display pixels with brightness and
    // contrast applied - which the Wand judges by; none when nothing is
    // drawn (no data at all).
    std::optional<raster::RgbImage> shown;
};

// raster::RawWindow's values, band by band, as the statistics take them.
RawWindow raw_window_of(const raster::RawWindow& raw);

// A row of the section's list of masks.
struct MaskRow {
    std::string name;
    bool unreadable = false;    // its runs will not decode: italic, grey,
                                // kept as stored, not editable
    std::array<std::uint8_t, 3> colour{};
    bool current = false;       // the list's current row: the mask in hand
};

// A line of the brush outline, in the snippet's pixels.
struct MaskSegment {
    double x1 = 0.0;
    double y1 = 0.0;
    double x2 = 0.0;
    double y2 = 0.0;
    bool operator==(const MaskSegment&) const = default;
};

class SnippetMasks {
public:
    // -- told by it -----------------------------------------------------------------
    // The label's whole new list of masks: the window puts it on the
    // label's entry (which show() is given next time) and hands it to
    // Session::set_label_masks - one undo step. Each entry's keys come
    // sorted (height, name, rle, width, x0, y0), as the Python app's
    // masks_changed signal delivers them (a dict through a Qt signal
    // becomes a QVariantMap), so the saved project matches its file.
    std::function<void(LabelId, const Json&)> on_masks_changed;
    // The project's mask names, after a typed one joined them
    // (Session::set_mask_names).
    std::function<void(const std::vector<std::string>&)> on_mask_names_changed;
    // A box to show: Fill Enclosed found nothing enclosed.
    std::function<void(const std::string& title, const std::string& text)>
        on_message;

    // -- settings ---------------------------------------------------------------------
    // Allow Overlap and the Wand's tolerance, as last left.
    void restore_settings(const Settings& settings);
    void save_settings(Settings& settings) const;

    // -- the snippet ------------------------------------------------------------------
    // A stroke still in progress ends here: what it painted is kept and
    // stored, on the snippet it was painted on. Call it as another snippet
    // is picked, before it is read.
    void finish_stroke();
    // The snippet to work on, as read; nullptr for none. A shape, a stroke
    // or a wand press under way on the last one goes.
    void show(const MaskSnippet* snippet);
    // Brightness or contrast moved: the window's pixels as shown now. The
    // Wand judges by them. Nothing happens without a snippet drawn.
    void set_shown_pixels(const raster::RgbImage& shown);
    std::optional<LabelId> current() const { return current_; }
    const raster::Window& window() const { return window_; }
    const std::optional<raster::Window>& frame() const { return frame_; }
    // Can the snippet's masks be changed? The section's buttons follow it
    // (Add, Delete, Fill Enclosed, Grow, Shrink, Remove Specks), with
    // read_only_tip() on Add and Delete when not.
    bool editable() const { return editable_; }
    static const char* read_only_tip();
    // Add Mask's tooltip and Delete's ("" for none): what Add does, and
    // nothing on Delete, while the masks can be changed; read_only_tip()
    // on both when not.
    const char* add_tip() const;
    const char* delete_tip() const;
    // The canvas takes no tool: the image could not be read.
    bool read_only() const { return read_only_; }

    // -- the section and the tool -------------------------------------------------------
    // The Masks section on or off: off, no layer is drawn and no tool takes.
    void set_section_shown(bool shown);
    bool section_shown() const { return section_shown_; }
    // The Single view's tool, by id: a shape or a wand press under way goes,
    // and a brush stroke under way ends there when the tool is another,
    // what it painted kept and stored.
    void set_tool(const std::string& tool);
    const std::string& tool() const { return tool_; }

    // -- the pointer, in the snippet's pixels ------------------------------------------------
    void press(const MaskPointer& pointer);
    void double_click(const MaskPointer& pointer);
    void move(const MaskPointer& pointer);
    void release(const MaskPointer& pointer);
    void left();                // the pointer left the canvas

    // -- keys ---------------------------------------------------------------------------------
    // A key routed to the section (view::KeyAction::Sections): Enter,
    // Backspace and Escape while a shape is being clicked out, [ and ],
    // and H. True if it was used.
    bool key_pressed(SnippetKey key, char character = 0);
    // Any key let go (H ends the look under the masks).
    void key_released(SnippetKey key, char character = 0);
    // Enter, Backspace or Escape for the shape being clicked out: false
    // with none.
    bool polygon_key(SnippetKey key);
    // A look under the masks: none drawn while it lasts.
    void set_peek(bool peek);
    bool peeking() const { return peek_; }

    // -- the brush, the wand, overlap ----------------------------------------------------------
    int brush() const { return brush_; }
    void set_brush(int px);             // the Brush box: 1-64
    // [ and ]: a fifth of the size larger or smaller, at least a pixel.
    void step_brush(int direction);
    int tolerance() const { return tolerance_; }
    void set_tolerance(int tolerance);  // the Tolerance box: 0-255
    bool allow_overlap() const { return allow_overlap_; }
    void set_allow_overlap(bool allow);
    // How small a speck is: fewer pixels than one stamp of the brush.
    int speck_limit() const;

    // -- the masks --------------------------------------------------------------------------
    const std::vector<std::string>& order() const { return order_; }
    std::vector<MaskRow> rows() const;
    std::optional<int> current_row() const { return active_row_; }
    // The mask in hand: the list's current row's.
    std::optional<std::string> active() const;
    // A click on a row of the list.
    void pick_mask(int row);
    // The buttons.
    void add_mask();
    void delete_mask();
    void fill_enclosed();
    void grow();
    void shrink();
    void remove_specks();
    // A mask's pixels over the window shown; nullptr for none or one that
    // will not decode.
    const Bitmap* layer(const std::string& name) const;

    // -- mask names ------------------------------------------------------------------------
    // The project's names, for the picker.
    void set_mask_names(const std::vector<std::string>& names);
    const std::vector<std::string>& mask_names() const { return mask_names_; }
    // The picker's text, as typed, and the name Add Mask uses (stripped).
    const std::string& mask_name_text() const { return name_text_; }
    std::string active_mask_name() const;
    // Typing in the picker.
    void set_mask_name_text(const std::string& text);
    // A name picked from the picker: the text, and the mask of that name
    // in hand when the snippet has it.
    void choose_mask_name(const std::string& name);

    // -- texts ----------------------------------------------------------------------------
    // Object against background (raw values), under the list.
    const std::string& stats_text() const { return stats_; }
    // What Remove Specks did; "" for nothing to say.
    const std::string& tidy_note() const { return tidy_note_; }
    // Why Add Mask did nothing, under the picker; "" for nothing.
    const std::string& name_note() const { return name_note_; }

    // -- drawing ----------------------------------------------------------------------------
    // Counts every change to what overlay_rgba() draws.
    std::uint64_t revision() const { return revision_; }
    // The masks over the window, and what the tool in hand would do, as one
    // picture (RGBA, unpremultiplied, row by row, window width by height)
    // to draw over the snippet: transparent while the section is off or H
    // is held.
    std::vector<std::uint8_t> overlay_rgba() const;
    // What the Wand would take (or, erasing, take away) if let go now.
    const std::optional<Bitmap>& preview() const { return preview_; }
    bool preview_erases() const { return preview_erase_; }
    std::array<std::uint8_t, 4> preview_colour() const { return preview_colour_; }
    // The shape being clicked out: its corners, in the snippet's pixels,
    // and where the next would go; drawn whether the section is on or not.
    bool has_polygon() const { return !polygon_.empty(); }
    const std::vector<PolygonPoint>& polygon() const { return polygon_; }
    const std::optional<PolygonPoint>& polygon_cursor() const {
        return polygon_cursor_;
    }
    bool polygon_erases() const { return polygon_erase_; }
    // Its fill: the mask's colour faintly, or dark for a cut. With three
    // corners or more a ring of kPolygonClosePx on screen round the first
    // says where a click closes it.
    std::array<std::uint8_t, 4> polygon_fill() const;
    // The outline of the pixels the next stamp of the brush would paint,
    // round the pixel under the pointer (drawn dark, then light); empty
    // when there is none to draw.
    std::vector<MaskSegment> brush_outline() const;
    const std::optional<std::array<int, 2>>& hover_cell() const { return hover_; }
    bool painting() const { return painting_; }
    bool wand_down() const { return wand_.has_value(); }
    // A patch the Wand has found, to be taken when the button is let go.
    bool wand_pending() const { return wand_pending_.has_value(); }
    bool panning() const { return panning_; }

    // The pixels one stamp of a brush paints, centred in a square of
    // 2 * (int(r) + 1) + 1 (r the radius, at least half a pixel); and its
    // edge as unit segments (x1, y1, x2, y2) relative to the top-left of
    // the centre cell.
    static Bitmap footprint_cells(int brush_px);
    static std::vector<std::array<int, 4>> footprint_edges(int brush_px);

private:
    struct WandPress {
        int x = 0;
        int y = 0;
        bool erase = false;
        double pressed_at = 0.0;    // on screen
        int began = 0;              // the tolerance at the press
    };
    struct WandPending {
        std::string name;
        Bitmap region;
        bool erase = false;
    };
    struct WandDifference {
        int x = 0;
        int y = 0;
        ByteImage difference;
    };

    void touch() { ++revision_; }
    bool can_edit() const;
    bool in_frame(const MaskPointer& pointer) const;
    std::optional<Bitmap> walls(const std::string& name) const;
    const Bitmap* stroke_wall();
    void stamp(int cx, int cy);
    void stroke_to(const MaskPointer& pointer);
    void abandon_stroke();
    void polygon_click(const MaskPointer& pointer);
    void close_polygon();
    void polygon_drawn(const std::vector<PolygonPoint>& points, bool erase);
    void wand_press(const MaskPointer& pointer);
    void wand_drag(const MaskPointer& pointer);
    void wand_changed(int x, int y, int tolerance, bool erase);
    void wand_finished();
    void set_preview(const Bitmap* region, bool erase);
    void set_active_row(const std::optional<std::string>& select);
    void refresh_stats();
    void emit_masks();
    void set_tidy_note(const std::string& text) { tidy_note_ = text; }
    std::optional<std::string> tidy_target();
    // op(part, walls) on the frame's part of ``name`` (and of its walls),
    // put back in a copy of the whole layer.
    template <typename Op>
    Bitmap tidied_in_frame(const std::string& name, Op op) const;
    bool tidied(const std::string& name, const Bitmap& tidied);
    std::optional<std::string> colour_name() const;

    // The snippet.
    std::optional<LabelId> current_;
    std::string image_path_;
    Json masks_ = Json::array();            // the entry's, as last stored
    raster::Window window_{0, 0, 224, 224};
    std::optional<raster::Window> frame_;
    std::optional<std::array<int, 2>> image_size_;
    bool unreadable_ = false;
    std::set<std::string> undecodable_;
    std::map<std::string, Json> stored_;    // as stored, by name
    std::map<std::string, Bitmap> layers_;
    std::vector<std::string> order_;
    std::optional<int> active_row_;
    std::optional<RawWindow> raw_;
    std::optional<double> nodata_;
    std::optional<WindowTotals> totals_;
    std::optional<raster::RgbImage> shown_;
    bool editable_ = true;
    bool read_only_ = false;

    // The canvas.
    std::string tool_ = kMaskToolPaint;
    bool section_shown_ = true;
    bool peek_ = false;
    bool panning_ = false;
    std::optional<std::array<int, 2>> hover_;
    int brush_ = kBrushDefaultPx;
    int tolerance_ = kToleranceDefault;
    bool allow_overlap_ = false;
    bool painting_ = false;
    bool stroke_value_ = true;
    std::optional<std::array<int, 2>> last_;
    std::optional<Bitmap> blocked_;         // a stroke's wall, at its start
    std::vector<PolygonPoint> polygon_;
    bool polygon_erase_ = false;
    std::optional<PolygonPoint> polygon_cursor_;
    std::optional<WandPress> wand_;
    std::optional<WandPending> wand_pending_;
    std::optional<WandDifference> wand_difference_;
    std::optional<Bitmap> preview_;
    bool preview_erase_ = false;
    std::array<std::uint8_t, 4> preview_colour_{0, 0, 0, kPreviewAlpha};

    // The section.
    std::vector<std::string> mask_names_;
    std::string name_text_;
    std::string stats_ = "-";
    std::string tidy_note_;
    std::string name_note_;
    std::uint64_t revision_ = 0;
};

}  // namespace geolabeller::view
