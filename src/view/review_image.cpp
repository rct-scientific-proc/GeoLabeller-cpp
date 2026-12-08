#include "view/review_image.h"

#include <algorithm>

#include "core/chip_source.h"
#include "core/python_text.h"
#include "core/review_rules.h"
#include "raster/display_read.h"

namespace geolabeller::view {

ImageBoxPlace review_image_place(const Chip& chip, int chip_px, ImageOverviewSize picture) {
    const double f = picture.factor;
    const int width = chip.image_width != 0
                          ? chip.image_width
                          : static_cast<int>(python_round_int(picture.width * f));
    const int height = chip.image_height != 0
                           ? chip.image_height
                           : static_cast<int>(python_round_int(picture.height * f));
    const raster::Window frame =
        raster::snippet_frame(chip.pixel_x, chip.pixel_y, chip_px, width, height);
    ImageBoxPlace out;
    out.box = {frame.x / f, frame.y / f, frame.width / f, frame.height / f};
    out.mark = {chip.pixel_x / f, chip.pixel_y / f};
    return out;
}

std::optional<ChipKey> ReviewImage::chip_key() const {
    if (!chip_) return std::nullopt;
    return chip_->key;
}

void ReviewImage::show_chip(const Chip& chip, int chip_px, std::string standing,
                            const DisplaySettings& display) {
    chip_ = chip;
    size_ = chip_px;
    standing_ = std::move(standing);
    visible_ = true;
    const std::string name = windows_file_name(chip.image_path);
    title_ = std::string(kImageTitle) + " - " + name;
    // The image up, drawn as its group is drawn now: the box placed at
    // once. Its display settings changed since, it is read again.
    if (path_ && chip.image_path == *path_ && display_ && display == *display_) {
        place(true);
        return;
    }
    box_visible_ = false;
    mark_visible_ = false;
    text_ = "Reading " + name + "...";
    request(chip.image_path, display);
}

void ReviewImage::request(const std::string& path, const DisplaySettings& display) {
    wanted_ = path;
    const auto kept = std::find_if(kept_.begin(), kept_.end(), [&](const Kept& k) {
        return k.path == path && k.display == display;
    });
    if (kept != kept_.end()) {
        // Read before: the newest of those kept now, shown at once.
        Kept entry = *kept;
        kept_.erase(kept);
        kept_.push_back(entry);
        wanted_.reset();
        ready(path, entry.picture, display);
        return;
    }
    reads_.push_back(path);
}

std::vector<std::string> ReviewImage::take_reads() {
    std::vector<std::string> out = std::move(reads_);
    reads_.clear();
    return out;
}

void ReviewImage::read_finished(const std::string& path,
                                std::optional<ImageOverviewSize> result,
                                const DisplaySettings& display) {
    if (result) {
        // Kept whether wanted or not: a list sorted by score hops between
        // images, and back. A picture kept already keeps its place.
        const auto kept = std::find_if(kept_.begin(), kept_.end(), [&](const Kept& k) {
            return k.path == path && k.display == display;
        });
        if (kept != kept_.end()) {
            kept->picture = *result;
        } else {
            kept_.push_back({path, display, *result});
        }
        while (kept_.size() > static_cast<size_t>(kImageKept)) kept_.erase(kept_.begin());
    }
    if (!wanted_ || path != *wanted_) return;   // superseded: a newer read is coming
    wanted_.reset();
    ready(path, result, display);
}

void ReviewImage::ready(const std::string& path, std::optional<ImageOverviewSize> result,
                        const DisplaySettings& display) {
    if (!chip_ || path != chip_->image_path) return;
    if (!result) {
        text_ = "Could not read " + windows_file_name(path) + ".";
        return;
    }
    // The picture as read, fitted to the view.
    picture_ = *result;
    path_ = path;
    display_ = display;
    events_.push_back(ImageEvent::Fit);
    place(false);
}

void ReviewImage::place(bool bring) {
    const Chip& chip = *chip_;
    const ImageBoxPlace at = review_image_place(chip, size_, picture_);
    box_ = at.box;
    box_visible_ = true;
    mark_ = at.mark;
    mark_moved_ = chip.moved();
    mark_visible_ = true;
    text_ = windows_file_name(chip.image_path) + ": chip at (" + python_fixed(chip.pixel_x, 1) +
            ", " + python_fixed(chip.pixel_y, 1) + "), " + called(chip);
    if (!standing_.empty()) text_ += "; " + standing_;
    // The view may be zoomed in on another part of the image.
    if (bring) events_.push_back(ImageEvent::Bring);
}

void ReviewImage::refresh(const Chip& chip, int chip_px, std::string standing) {
    chip_ = chip;
    if (!path_ || chip.image_path != *path_) return;
    size_ = chip_px;
    standing_ = std::move(standing);
    place(false);
}

void ReviewImage::follow(const ReviewGrid& grid, const std::vector<ChipKey>& reloaded) {
    const bool refreshed = grid.refreshes() != seen_refreshes_;
    const int chip_px = grid.options().chip_px;
    const bool resized = seen_chip_px_ && *seen_chip_px_ != chip_px;
    seen_refreshes_ = grid.refreshes();
    seen_chip_px_ = chip_px;
    if (!visible_ || !chip_) return;
    // The chip shown, as the grid has it now - unless it left the grid
    // (its image removed): then as it was.
    const Chip* live = grid.chip(chip_->key);
    if (live == nullptr) return;
    chip_ = *live;
    if (refreshed || resized || !reloaded.empty()) refresh(*live, chip_px, standing_of(*live));
}

void ReviewImage::close() {
    visible_ = false;
    wanted_.reset();            // a read finishing now is not shown
}

std::vector<ImageEvent> ReviewImage::take_events() {
    std::vector<ImageEvent> out = std::move(events_);
    events_.clear();
    return out;
}

}  // namespace geolabeller::view
