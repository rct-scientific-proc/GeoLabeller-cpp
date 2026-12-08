#include "raster/source.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <list>
#include <utility>

#include <cpl_conv.h>
#include <ogr_spatialref.h>

#include "raster/open_dataset.h"
#include "raster/source_impl.h"

namespace geolabeller::raster {

Source::Source() : impl_(std::make_unique<Impl>()) {}
Source::~Source() = default;

std::unique_ptr<Source> Source::open(const std::string& path,
                                     std::string* error) {
    GDALDatasetUniquePtr dataset = open_raster(path, error);
    if (!dataset) return nullptr;
    std::unique_ptr<Source> source(new Source());
    Impl& impl = *source->impl_;
    impl.path = path;
    impl.width = dataset->GetRasterXSize();
    impl.height = dataset->GetRasterYSize();
    impl.bands = dataset->GetRasterCount();
    for (int band = 1; band <= impl.bands; ++band) {
        impl.types.push_back(
            dataset->GetRasterBand(band)->GetRasterDataType());
    }
    impl.dataset = std::move(dataset);
    return source;
}

const std::string& Source::path() const { return impl_->path; }
int Source::width() const { return impl_->width; }
int Source::height() const { return impl_->height; }
int Source::bands() const { return impl_->bands; }

std::string Source::dtype() const {
    return GDALGetDataTypeName(impl_->types.front());
}

bool Source::is_bytes() const { return impl_->types.front() == GDT_Byte; }

bool Source::is_float(int band) const {
    if (band < 1 || band > impl_->bands) return false;
    return GDALDataTypeIsFloating(impl_->types[band - 1]) != 0;
}

std::optional<double> Source::nodata(int band) const {
    if (band < 1 || band > impl_->bands) return std::nullopt;
    int has = 0;
    const double value = impl_->band(band)->GetNoDataValue(&has);
    if (!has) return std::nullopt;
    return value;
}

FileHeader Source::header() const {
    FileHeader header;
    header.width = impl_->width;
    header.height = impl_->height;
    const OGRSpatialReference* srs = impl_->dataset->GetSpatialRef();
    // GDAL's order is (c, a, b, f, d, e); stored as (a, b, c, d, e, f).
    double gt[6] = {0, 1, 0, 0, 0, 1};
    impl_->dataset->GetGeoTransform(gt);
    if (srs == nullptr) return header;
    header.affine = {gt[1], gt[2], gt[0], gt[4], gt[5], gt[3]};
    header.crs = crs_key_of(*srs);
    return header;
}

namespace {

template <typename T>
bool read_plane(Source::Impl& impl, GDALRasterBand* band, GDALDataType type,
                const Window& window, int out_width, int out_height,
                std::vector<T>& out) {
    if (band == nullptr || out_width <= 0 || out_height <= 0 ||
        window.width <= 0 || window.height <= 0 || window.x < 0 ||
        window.y < 0 || window.x + window.width > impl.width ||
        window.y + window.height > impl.height) {
        return false;
    }
    out.resize(static_cast<size_t>(out_width) * out_height);
    return band->RasterIO(GF_Read, window.x, window.y, window.width,
                          window.height, out.data(), out_width, out_height,
                          type, 0, 0, nullptr) == CE_None;
}

}  // namespace

bool Source::read(int band, const Window& window, int out_width,
                  int out_height, std::vector<double>& out) {
    if (band < 1 || band > impl_->bands) return false;
    return read_plane(*impl_, impl_->band(band), GDT_Float64, window,
                      out_width, out_height, out);
}

bool Source::read(int band, const Window& window, int out_width,
                  int out_height, std::vector<std::uint8_t>& out) {
    if (band < 1 || band > impl_->bands) return false;
    return read_plane(*impl_, impl_->band(band), GDT_Byte, window, out_width,
                      out_height, out);
}

bool Source::read_mask(int band, const Window& window, int out_width,
                       int out_height, std::vector<std::uint8_t>& out) {
    if (band < 1 || band > impl_->bands) return false;
    return read_plane(*impl_, impl_->band(band)->GetMaskBand(), GDT_Byte,
                      window, out_width, out_height, out);
}

// -- one handle per thread and file --------------------------------------------

namespace {

std::atomic<unsigned> g_release_count{0};
constexpr size_t kHandlesPerThread = 8;

struct ThreadSources {
    unsigned release_count = 0;
    // Most recently used first.
    std::list<std::pair<std::string, std::unique_ptr<Source>>> open;
};

}  // namespace

Source* thread_source(const std::string& path, std::string* error) {
    thread_local ThreadSources mine;
    const unsigned now = g_release_count.load();
    if (mine.release_count != now) {
        mine.open.clear();
        mine.release_count = now;
    }
    for (auto it = mine.open.begin(); it != mine.open.end(); ++it) {
        if (it->first == path) {
            mine.open.splice(mine.open.begin(), mine.open, it);
            return mine.open.front().second.get();
        }
    }
    std::unique_ptr<Source> source = Source::open(path, error);
    if (!source) return nullptr;
    mine.open.emplace_front(path, std::move(source));
    while (mine.open.size() > kHandlesPerThread) mine.open.pop_back();
    return mine.open.front().second.get();
}

void release_thread_sources() { ++g_release_count; }

HeaderReader file_header_reader() {
    return [](const std::string& path) -> std::optional<FileHeader> {
        std::unique_ptr<Source> source = Source::open(path);
        if (!source) return std::nullopt;
        return source->header();
    };
}

}  // namespace geolabeller::raster
