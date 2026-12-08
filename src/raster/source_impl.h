#pragma once

// Internal to the raster library: not for the app to include.

#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <gdal_priv.h>

#include "raster/nodata.h"
#include "raster/source.h"

namespace geolabeller::raster {

struct Source::Impl {
    GDALDatasetUniquePtr dataset;
    std::string path;
    int width = 0;
    int height = 0;
    int bands = 0;
    std::vector<GDALDataType> types;        // per band, [0] = band 1

    // How the file tells data from no data; worked out on first use.
    std::optional<FileValidity> validity;

    GDALRasterBand* band(int index) const {
        return dataset->GetRasterBand(index);
    }
};

}  // namespace geolabeller::raster
