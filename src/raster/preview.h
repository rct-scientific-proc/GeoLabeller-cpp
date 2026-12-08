#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace geolabeller::raster {

// A small picture of a whole image, ready for a texture: RGBA, 8 bits a
// channel, row 0 at the top as stored in the file.
struct Preview {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;
};

// The image shrunk so its longer side is at most ``max_side`` pixels (read
// from an overview when the file has one). Bands 1-3 as red, green, blue,
// or band 1 as grey. Byte data is shown as it is; anything else through a
// 2-98 percentile stretch per band. No-data pixels are transparent.
//
// A first look only: the real display path (Display Settings, colour
// tables, background loading) is Phase 2 of cpp/PLAN.md.
std::optional<Preview> read_preview(const std::string& path, int max_side,
                                    std::string* error = nullptr);

}  // namespace geolabeller::raster
