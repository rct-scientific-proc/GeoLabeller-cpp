#include "raster/nodata.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <unordered_map>

#include "raster/source_impl.h"

namespace geolabeller::raster {

namespace {

// Is the band GDAL tags as alpha - the last of 2 or of 4 - an alpha band?
// GDAL tags the fourth band of a 4-band byte GeoTIFF written with its
// defaults as alpha, whatever it holds: an RGB+NIR file from a script.
// Its NIR, 0 over water, then made the water no data. An alpha band is 0
// and the type's maximum and little else, so the band is taken for one
// only when at least this share of a sample of it is 0 or the maximum and
// some of it is the maximum. Decided once per file.
constexpr double kAlphaShare = 0.98;
constexpr int kAlphaGrid = 4;       // windows a side, over the whole raster
constexpr int kAlphaWindow = 16;    // pixels a side

std::mutex g_alpha_lock;
std::unordered_map<std::string, bool> g_alpha_answers;

std::optional<double> integer_top(GDALDataType type) {
    switch (type) {
        case GDT_Byte: return 255.0;
        case GDT_Int8: return 127.0;
        case GDT_UInt16: return 65535.0;
        case GDT_Int16: return 32767.0;
        case GDT_UInt32: return 4294967295.0;
        case GDT_Int32: return 2147483647.0;
        case GDT_UInt64:
            return static_cast<double>(
                std::numeric_limits<std::uint64_t>::max());
        case GDT_Int64:
            return static_cast<double>(
                std::numeric_limits<std::int64_t>::max());
        default: return std::nullopt;   // a float band has no "opaque"
    }
}

// numpy.unique(numpy.linspace(0, last, kAlphaGrid).astype(int))
std::vector<int> spread(int last) {
    std::vector<int> at;
    const double step = static_cast<double>(last) / (kAlphaGrid - 1);
    for (int i = 0; i < kAlphaGrid; ++i) {
        at.push_back(i == kAlphaGrid - 1 ? last
                                         : static_cast<int>(i * step));
    }
    std::sort(at.begin(), at.end());
    at.erase(std::unique(at.begin(), at.end()), at.end());
    return at;
}

bool alpha_is_alpha(Source& source) {
    const std::string& key = source.path();
    {
        std::lock_guard lock(g_alpha_lock);
        const auto found = g_alpha_answers.find(key);
        if (found != g_alpha_answers.end()) return found->second;
    }
    Source::Impl& impl = source.impl();
    const int band = impl.bands;
    bool known = false;
    if (const auto top = integer_top(impl.types[band - 1])) {
        const int w = std::min(kAlphaWindow, impl.width);
        const int h = std::min(kAlphaWindow, impl.height);
        size_t opaque = 0, clear = 0, total = 0;
        std::vector<double> sample;
        for (const int y : spread(impl.height - h)) {
            for (const int x : spread(impl.width - w)) {
                if (!source.read(band, {x, y, w, h}, w, h, sample)) continue;
                for (const double value : sample) {
                    opaque += value == *top;
                    clear += value == 0.0;
                }
                total += sample.size();
            }
        }
        const double share =
            total ? static_cast<double>(opaque + clear) / total : 0.0;
        known = opaque > 0 && share >= kAlphaShare;
    }
    std::lock_guard lock(g_alpha_lock);
    return g_alpha_answers.emplace(key, known).first->second;
}

FileValidity work_out_validity(Source& source) {
    Source::Impl& impl = source.impl();
    std::vector<int> flags;
    for (int band = 1; band <= impl.bands; ++band) {
        flags.push_back(impl.band(band)->GetMaskFlags());
    }
    for (int band = 1; band <= impl.bands; ++band) {
        if (flags[band - 1] & GMF_PER_DATASET) {
            if ((flags[band - 1] & GMF_ALPHA) && !alpha_is_alpha(source)) {
                break;      // a data band GDAL calls alpha: no mask at all
            }
            return {ValidityKind::Mask, band, {}};
        }
    }
    for (const int band_flags : flags) {
        // A band with no no-data value always holds data.
        if (!(band_flags & GMF_NODATA)) return {};
    }
    if ((impl.bands == 2 || impl.bands == 4) &&
        impl.band(impl.bands)->GetColorInterpretation() == GCI_AlphaBand &&
        alpha_is_alpha(source)) {
        return {ValidityKind::Alpha, impl.bands, {}};
    }
    FileValidity validity{ValidityKind::NoData, 0, {}};
    for (int band = 1; band <= impl.bands; ++band) {
        int has = 0;
        double value = impl.band(band)->GetNoDataValue(&has);
        if (!has) value = std::numeric_limits<double>::quiet_NaN();
        // A float32 band is compared as float32, as the value was stored.
        if (impl.types[band - 1] == GDT_Float32 && std::isfinite(value)) {
            value = static_cast<double>(static_cast<float>(value));
        }
        validity.values.push_back(value);
    }
    return validity;
}

bool any(const std::vector<std::uint8_t>& mask) {
    return std::find(mask.begin(), mask.end(), std::uint8_t{1}) != mask.end();
}

}  // namespace

const FileValidity& file_validity(Source& source) {
    Source::Impl& impl = source.impl();
    if (!impl.validity) impl.validity = work_out_validity(source);
    return *impl.validity;
}

bool told_from_bands(Source& source) {
    if (file_validity(source).kind == ValidityKind::NoData) return true;
    for (int band = 1; band <= source.bands(); ++band) {
        if (source.is_float(band)) return true;
    }
    return false;
}

NoDataByBand::NoDataByBand(Source& source, const Window& window,
                           int out_width, int out_height)
    : source_(source), window_(window), width_(out_width),
      height_(out_height), validity_(file_validity(source)),
      seen_(static_cast<size_t>(source.bands()) + 1, false) {}

template <typename T>
void NoDataByBand::compare(int band, const std::vector<T>& plane) {
    if (band >= 1 && band < static_cast<int>(seen_.size())) seen_[band] = true;
    if (validity_.kind == ValidityKind::NoData && !settled_ &&
        band >= 1 && band <= static_cast<int>(validity_.values.size())) {
        const double value = validity_.values[band - 1];
        const bool nan_value = std::isnan(value);
        bool any_left = false;
        if (!have_every_) {
            every_.assign(plane.size(), 0);
            for (size_t i = 0; i < plane.size(); ++i) {
                const double here = static_cast<double>(plane[i]);
                // A NaN sentinel equals nothing: asked by isnan.
                every_[i] = nan_value ? std::isnan(here) : here == value;
                any_left |= every_[i] != 0;
            }
            have_every_ = true;
        } else {
            for (size_t i = 0; i < plane.size() && i < every_.size(); ++i) {
                if (!every_[i]) continue;
                const double here = static_cast<double>(plane[i]);
                every_[i] = nan_value ? std::isnan(here) : here == value;
                any_left |= every_[i] != 0;
            }
        }
        if (!any_left) {
            every_.clear();
            have_every_ = false;
            settled_ = true;
        }
    } else if (validity_.kind == ValidityKind::Alpha &&
               band == validity_.band) {
        alpha_.assign(plane.size(), 0);
        for (size_t i = 0; i < plane.size(); ++i) {
            alpha_[i] = static_cast<double>(plane[i]) == 0.0;
        }
    }
}

void NoDataByBand::add(int band, const std::vector<double>& plane, bool used) {
    compare(band, plane);
    if (!used || !source_.is_float(band)) return;
    for (size_t i = 0; i < plane.size(); ++i) {
        if (std::isfinite(plane[i])) continue;
        if (bad_.empty()) bad_.assign(plane.size(), 0);
        bad_[i] = 1;
    }
}

void NoDataByBand::add(int band, const std::vector<std::uint8_t>& plane) {
    compare(band, plane);
}

std::vector<std::uint8_t> NoDataByBand::result() {
    std::vector<std::uint8_t> empty;
    std::vector<std::uint8_t> mask;
    const auto zeros_of = [&](int band, bool as_mask) {
        std::vector<std::uint8_t> here;
        const bool ok =
            as_mask ? source_.read_mask(band, window_, width_, height_, mask)
                    : source_.read(band, window_, width_, height_, mask);
        if (!ok) return here;
        here.resize(mask.size());
        for (size_t i = 0; i < mask.size(); ++i) here[i] = mask[i] == 0;
        return here;
    };
    switch (validity_.kind) {
        case ValidityKind::None: break;
        case ValidityKind::NoData: {
            bool have = !settled_ && have_every_;
            if (have) empty = every_;
            // The bands not in hand: their masks, where the bands in hand
            // leave a pixel in doubt. With no band in hand there is
            // nothing to doubt, and nothing is read.
            for (int band = 1;
                 have && band <= static_cast<int>(validity_.values.size());
                 ++band) {
                if (seen_[band]) continue;
                const std::vector<std::uint8_t> here = zeros_of(band, true);
                if (here.size() != empty.size()) continue;
                for (size_t i = 0; i < empty.size(); ++i) empty[i] &= here[i];
                if (!any(empty)) have = false;
            }
            if (!have) empty.clear();
            break;
        }
        case ValidityKind::Mask:
            empty = zeros_of(validity_.band, true);
            break;
        case ValidityKind::Alpha:
            empty = !alpha_.empty() ? alpha_ : zeros_of(validity_.band, false);
            break;
    }
    if (!empty.empty() && !any(empty)) empty.clear();
    if (!bad_.empty()) {
        if (empty.empty()) {
            empty = bad_;
        } else {
            for (size_t i = 0; i < empty.size() && i < bad_.size(); ++i) {
                empty[i] |= bad_[i];
            }
        }
    }
    return empty;
}

}  // namespace geolabeller::raster
