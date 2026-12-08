#pragma once

// Internal to the raster library: not for the app to include.
//
// The Python app writes its files through rasterio. A copy written here
// has to be the file rasterio would have left, so the calls rasterio makes
// around GDAL's own - what it takes for a band's no-data value, how it
// opens a file, what it says when a call fails - are made here the same
// way, in one place.

#include <optional>
#include <string>

#include <cpl_conv.h>
#include <gdal_priv.h>

namespace geolabeller::raster {

// A GDAL config option for this thread, until the guard goes.
class ScopedConfig {
public:
    ScopedConfig(const char* key, const char* value);
    ~ScopedConfig();
    ScopedConfig(const ScopedConfig&) = delete;
    ScopedConfig& operator=(const ScopedConfig&) = delete;

private:
    const char* key_;
    bool had_ = false;
    std::string before_;
};

// A message of GDAL's as rasterio passes it on: "`" written "'", and a
// line break a blank.
std::string rasterio_message(std::string message);

// Open ``path`` as a plain rasterio.open(path) does. The folder is listed
// every time, so a mask or a pyramid put beside the image since the app
// started is found. Null with the reason rasterio would give in ``error``
// when it cannot be opened.
GDALDatasetUniquePtr open_as_rasterio(const std::string& path,
                                      std::string* error);

// What rasterio calls a band's nodata: GDAL's value, when one is set and
// the band's type can hold it.
std::optional<double> rasterio_nodata(GDALRasterBand* band);

// True for the types numpy names "float...".
bool is_float_type(GDALDataType type);

// The dataset's coordinate system as rasterio writes it into a copy: the
// WKT read and exported again. Empty when the file has none.
std::string rasterio_crs_wkt(GDALDataset& dataset);

// After a GDAL call that returned ``result``: true, with the message
// rasterio's exception carries in ``message``, when rasterio would have
// raised - the call did not return CE_None and GDAL's last error is a
// failure.
bool gdal_failed(CPLErr result, std::string& message);

}  // namespace geolabeller::raster
