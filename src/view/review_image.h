#pragma once

// Model Review's "Show on image" window without its widgets: the Python
// app's ImageWindow and its OverviewReader (app/model_review/image_window.py)
// and the window's glue (window.py: show_on_image, _refresh_image_window).
// One window serves every chip: the chip's whole image, shrunk to at most
// kImageMaxSide pixels a side (raster::read_image_overview reads it), with
// a box the size of the chip round the chip's centre and a mark at the
// centre itself; the line above it says where the chip is, what the model
// called it and its standing.
//
// The reader: the newest request wins, and the last kImageKept pictures
// read are kept (by image and its display settings), so hopping back to
// an image read before shows it at once.
//
// The window wires it so:
//   - M, or Details' button, with a chip in hand (ReviewGrid::show_on_image
//     true): show_chip(chip, chip size, standing_of(chip), the image's
//     display settings now); the window comes up, or forward;
//   - take_reads(): the images to read now, each in the background
//     (raster::read_image_overview with this image's display settings);
//     one finished: read_finished(path, its size and factor or nullopt,
//     the image's display settings at that moment) - a read no longer
//     wanted is kept for later but not shown;
//   - after every call into the ReviewGrid: take_reloads() once (shared
//     with Details), then follow(grid, reloaded) - the box, mark and line
//     follow the chip's verdict, centre and the chip size while the
//     window is up;
//   - Escape or the window closed, and every file opened in the grid:
//     close();
//   - take_events(): Fit (the whole picture in the view: a new picture
//     came in) and Bring (scroll the box into view: shown again on an
//     image already up). The wheel zooms by kImageZoomStep about the
//     pointer within kImageMinZoom..kImageMaxZoom, a drag pans, F fits.

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/display_settings.h"
#include "core/review_source.h"
#include "view/review_grid.h"

namespace geolabeller::view {

// image_window.py's limits.
inline constexpr int kImageMaxSide = 1600;      // the picture's longest side
inline constexpr int kImageKept = 4;            // pictures kept for hopping back
inline constexpr double kImageZoomStep = 1.25;
inline constexpr double kImageMinZoom = 0.02;
inline constexpr double kImageMaxZoom = 64.0;
inline constexpr int kImageMarkGapPx = 6;       // the mark's arms start here...
inline constexpr int kImageMarkPx = 14;         // ...and run this far, on screen
inline constexpr Colour kImageBoxColour{255, 200, 0};       // 2 px, at any zoom
inline constexpr Colour kImageMarkColour{255, 255, 255};    // 2 px on a halo
inline constexpr Colour kImageMovedColour{0, 220, 255};     // the centre moved
inline constexpr Colour kImageHaloColour{0, 0, 0};          // alpha 200, 4 px
inline constexpr Colour kImageBackground{24, 24, 24};
inline constexpr const char* kImageTitle = "Show on image";

// What an overview read gave: the picture's size and how many of the
// image's pixels one of its pixels stands for.
struct ImageOverviewSize {
    int width = 0;
    int height = 0;
    double factor = 1.0;
    bool operator==(const ImageOverviewSize&) const = default;
};

// The box (x, y, w, h) and the mark (x, y) of a chip on a picture of the
// image, in the picture's pixels (_place): the chip size's snippet frame
// round the centre, the image's size the chip's, else the picture's times
// the factor.
struct ImageBoxPlace {
    std::array<double, 4> box{};
    std::array<double, 2> mark{};
};
ImageBoxPlace review_image_place(const Chip& chip, int chip_px, ImageOverviewSize picture);

enum class ImageEvent { Fit, Bring };

class ReviewImage {
public:
    // -- wiring (see the top of the file) ---------------------------------------------
    void show_chip(const Chip& chip, int chip_px, std::string standing,
                   const DisplaySettings& display);
    std::vector<std::string> take_reads();
    void read_finished(const std::string& path, std::optional<ImageOverviewSize> result,
                       const DisplaySettings& display);
    void follow(const ReviewGrid& grid, const std::vector<ChipKey>& reloaded);
    void close();
    std::vector<ImageEvent> take_events();

    // refresh: the box, mark and line again for the chip shown (its
    // verdict, centre or the chip size changed), without coming forward;
    // nothing until its image is up. follow() calls it.
    void refresh(const Chip& chip, int chip_px, std::string standing);

    // -- what the window shows -----------------------------------------------------------
    bool visible() const { return visible_; }
    // "Show on image", then "Show on image - survey_03.tif".
    const std::string& title() const { return title_; }
    // "Reading x.tif...", "Could not read x.tif.", or "x.tif: chip at
    // (12.0, 40.5), model: rock 0.97; verdict: rock".
    const std::string& text() const { return text_; }
    // The image up (nullopt before the first picture), its picture's size
    // and factor, and the display settings it was drawn with.
    const std::optional<std::string>& path() const { return path_; }
    ImageOverviewSize picture() const { return picture_; }
    double factor() const { return picture_.factor; }
    const std::optional<DisplaySettings>& display() const { return display_; }
    // The chip shown (its key), the chip size and the standing words.
    std::optional<ChipKey> chip_key() const;
    int chip_px() const { return size_; }
    const std::string& standing() const { return standing_; }
    // The box and the mark, in picture pixels, and whether each is drawn;
    // the mark in the moved colour when the centre was moved.
    const std::array<double, 4>& box_rect() const { return box_; }
    bool box_visible() const { return box_visible_; }
    const std::array<double, 2>& mark_pos() const { return mark_; }
    bool mark_visible() const { return mark_visible_; }
    bool mark_moved() const { return mark_moved_; }
    // The reader: the image wanted (nullopt when none is), and the pictures
    // kept, oldest first.
    const std::optional<std::string>& wanted() const { return wanted_; }
    struct Kept {
        std::string path;
        DisplaySettings display;
        ImageOverviewSize picture;
    };
    const std::vector<Kept>& kept() const { return kept_; }

private:
    void request(const std::string& path, const DisplaySettings& display);
    void ready(const std::string& path, std::optional<ImageOverviewSize> result,
               const DisplaySettings& display);
    void place(bool bring);

    bool visible_ = false;
    std::string title_ = kImageTitle;
    std::string text_;
    std::optional<std::string> path_;
    std::optional<DisplaySettings> display_;
    ImageOverviewSize picture_{0, 0, 1.0};
    std::optional<Chip> chip_;
    int size_ = 0;
    std::string standing_;
    std::array<double, 4> box_{};
    bool box_visible_ = false;
    std::array<double, 2> mark_{};
    bool mark_visible_ = false;
    bool mark_moved_ = false;

    std::optional<std::string> wanted_;
    std::vector<Kept> kept_;
    std::vector<std::string> reads_;
    std::vector<ImageEvent> events_;

    std::uint64_t seen_refreshes_ = 0;
    std::optional<int> seen_chip_px_;
};

}  // namespace geolabeller::view
