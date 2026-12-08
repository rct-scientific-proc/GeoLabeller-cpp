#pragma once

// One open image file, and the plain reads everything else is built on.
//
// A Source belongs to the thread that opened it: GDAL's handles are not
// shared between threads. A worker thread keeps its own (thread_source).

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "core/file_header.h"

namespace geolabeller::raster {

// A rectangle of stored pixels: column and row of its top-left corner,
// and its size.
struct Window {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool operator==(const Window&) const = default;
};

class Source {
public:
    // nullptr when the file cannot be opened as an image, with the reason
    // in ``error``.
    static std::unique_ptr<Source> open(const std::string& path,
                                        std::string* error = nullptr);
    ~Source();
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;

    const std::string& path() const;    // as given to open (UTF-8)
    int width() const;
    int height() const;
    int bands() const;
    // GDAL's name for band 1's type: Byte, UInt16, Float32...
    std::string dtype() const;
    // Band 1 is stored as unsigned bytes: drawn as stored, never stretched.
    bool is_bytes() const;
    // The band (1-based) stores floating-point values.
    bool is_float(int band) const;
    // The band's declared no-data value.
    std::optional<double> nodata(int band) const;

    Window whole() const { return {0, 0, width(), height()}; }
    FileHeader header() const;

    // ``band`` (1-based) over ``window``, shrunk or stretched to
    // out_width x out_height by taking the nearest stored pixel (from an
    // overview where the file has one that fits). False when the read
    // fails.
    bool read(int band, const Window& window, int out_width, int out_height,
              std::vector<double>& out);
    bool read(int band, const Window& window, int out_width, int out_height,
              std::vector<std::uint8_t>& out);
    // The band's validity mask as GDAL keeps it: 0 = no data.
    bool read_mask(int band, const Window& window, int out_width,
                   int out_height, std::vector<std::uint8_t>& out);

    struct Impl;
    Impl& impl() { return *impl_; }
    const Impl& impl() const { return *impl_; }

private:
    Source();
    std::unique_ptr<Impl> impl_;
};

// This thread's own handle on ``path``, opened on first use and kept for
// the next read (a handful of files per thread). nullptr when it cannot be
// opened. The pointer holds until this thread next calls thread_source.
Source* thread_source(const std::string& path, std::string* error = nullptr);

// Every thread lets go of its handles before its next read (a project was
// closed; files are about to be moved or written).
void release_thread_sources();

// A HeaderReader (core/file_header.h) that reads real files.
HeaderReader file_header_reader();

}  // namespace geolabeller::raster
