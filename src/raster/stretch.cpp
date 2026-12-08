#include "raster/stretch.h"

#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <tuple>
#include <unordered_map>

#include "core/canonical_path.h"
#include "core/numbers.h"
#include "raster/nodata.h"
#include "raster/source_impl.h"

namespace geolabeller::raster {

namespace {

constexpr int kSampleSide = 1024;       // the sample is at most this square
constexpr int kMaxBands = 64;

// numpy.percentile's default (linear) rule on sorted values, for one
// fraction ``q`` in 0..1.
double quantile_of(const std::vector<float>& sorted, double q) {
    const size_t n = sorted.size();
    const double virtual_index = static_cast<double>(n - 1) * q;
    double lower = std::floor(virtual_index);
    if (lower >= static_cast<double>(n - 1)) return sorted[n - 1];
    if (lower < 0.0) lower = 0.0;
    const size_t i = static_cast<size_t>(lower);
    const double t = virtual_index - lower;
    const float a = sorted[i];
    const float b = sorted[i + 1];
    const float difference = b - a;
    if (t >= 0.5) return b - difference * (1.0 - t);
    return a + difference * t;
}

}  // namespace

std::shared_ptr<const QuantileTable> band_quantiles(Source& source) {
    if (source.is_bytes()) return nullptr;
    // Every band, not only the first three: Display Settings can draw any
    // band, and one without a stretch would clip to black.
    const int bands = std::min(source.bands(), kMaxBands);
    const int out_h = std::min(source.height(), kSampleSide);
    const int out_w = std::min(source.width(), kSampleSide);
    const Window whole = source.whole();

    // The file's own word on no data, asked of the values as stored: no
    // band is "used" here, so a value that is not finite is not yet a
    // hole - it is left out below, band by band.
    NoDataByBand told(source, whole, out_w, out_h);
    std::vector<std::vector<float>> samples(bands);
    std::vector<double> plane;
    for (int band = 1; band <= bands; ++band) {
        if (!source.read(band, whole, out_w, out_h, plane)) {
            plane.assign(static_cast<size_t>(out_w) * out_h,
                         std::numeric_limits<double>::quiet_NaN());
        }
        told.add(band, plane, false);
        std::vector<float>& sample = samples[band - 1];
        sample.resize(plane.size());
        for (size_t i = 0; i < plane.size(); ++i) {
            sample[i] = static_cast<float>(plane[i]);
        }
    }
    const std::vector<std::uint8_t> empty = told.result();

    auto table = std::make_shared<QuantileTable>(bands);
    std::vector<float> values;
    for (int band = 0; band < bands; ++band) {
        values.clear();
        const std::vector<float>& sample = samples[band];
        for (size_t i = 0; i < sample.size(); ++i) {
            if (!empty.empty() && empty[i]) continue;
            // No value that is not finite enters a percentile: two
            // percent of -inf - the dB of zero power - made the 2nd
            // percentile -inf and the image drew black.
            if (std::isfinite(sample[i])) values.push_back(sample[i]);
        }
        std::array<float, kQuantiles>& row = (*table)[band];
        if (values.empty()) {
            row.fill(std::numeric_limits<float>::quiet_NaN());
            continue;
        }
        std::sort(values.begin(), values.end());
        for (int i = 0; i < kQuantiles; ++i) {
            row[i] = static_cast<float>(
                quantile_of(values, (i / 10.0) / 100.0));
        }
    }
    return table;
}

std::shared_ptr<const Scaling> scaling_for(const QuantileTable* table,
                                           const Stretch& stretch, int count) {
    auto scaling = std::make_shared<Scaling>();
    if (stretch.kind == Stretch::Kind::Range) {
        const size_t n = static_cast<size_t>(std::max(1, count));
        scaling->lows.assign(n, static_cast<float>(stretch.low));
        scaling->highs.assign(n, static_cast<float>(stretch.high));
        return scaling;
    }
    if (table == nullptr) return nullptr;
    const int last = kQuantiles - 1;
    const auto index_of = [&](double percent) {
        const int index = static_cast<int>(std::nearbyint(percent * 10.0));
        return std::clamp(index, 0, last);
    };
    const int i_low = index_of(stretch.low);
    const int i_high = index_of(stretch.high);
    for (const std::array<float, kQuantiles>& row : *table) {
        float low = row[i_low];
        float high = row[i_high];
        // Degenerate percentiles (a rare bright object on a flat
        // background) widen to the band's whole sampled range, and an
        // empty or flat band gets 0..1.
        if (!(std::isfinite(low) && std::isfinite(high)) || high <= low) {
            low = row[0];
            high = row[last];
        }
        if (!(std::isfinite(low) && std::isfinite(high)) || high <= low) {
            low = 0.0f;
            high = 1.0f;
        }
        scaling->lows.push_back(low);
        scaling->highs.push_back(high);
    }
    return scaling;
}

// -- the caches ------------------------------------------------------------------

namespace {

std::mutex g_lock;
std::condition_variable g_sampled;
// By file. Never invalidated within a session: source imagery does not
// change under the application.
std::unordered_map<std::string, std::shared_ptr<const QuantileTable>>
    g_quantiles;
std::set<std::string> g_sampling;       // files a thread is sampling now
// By (file, stretch): a tile asks on every read, and gets the one object.
std::map<std::tuple<std::string, int, double, double>,
         std::shared_ptr<const Scaling>>
    g_scalings;

}  // namespace

std::shared_ptr<const QuantileTable> cached_band_quantiles(Source& source) {
    const std::string& key = source.path();
    {
        std::unique_lock lock(g_lock);
        // Four threads reaching an untouched file at once - what a strip
        // of tiles on one image does - would all sample it. One samples;
        // the rest wait for its answer.
        g_sampled.wait(lock, [&] { return g_sampling.count(key) == 0; });
        const auto found = g_quantiles.find(key);
        if (found != g_quantiles.end()) return found->second;
        g_sampling.insert(key);
    }
    std::shared_ptr<const QuantileTable> table;
    try {
        table = band_quantiles(source);
    } catch (...) {
        std::lock_guard lock(g_lock);
        g_sampling.erase(key);
        g_sampled.notify_all();
        throw;
    }
    std::lock_guard lock(g_lock);
    g_sampling.erase(key);
    g_quantiles[key] = table;
    g_sampled.notify_all();
    return table;
}

std::shared_ptr<const Scaling> cached_band_scaling(Source& source,
                                                   const Stretch& stretch) {
    if (source.is_bytes()) return nullptr;
    const auto key = std::make_tuple(
        source.path(), static_cast<int>(stretch.kind), stretch.low,
        stretch.high);
    {
        std::lock_guard lock(g_lock);
        const auto found = g_scalings.find(key);
        if (found != g_scalings.end()) return found->second;
    }
    std::shared_ptr<const Scaling> scaling;
    if (stretch.kind == Stretch::Kind::Range) {
        scaling = scaling_for(nullptr, stretch, source.bands());
    } else {
        const auto table = cached_band_quantiles(source);
        scaling = scaling_for(table.get(), stretch, source.bands());
    }
    std::lock_guard lock(g_lock);
    // Two threads may both have derived it; the first in wins.
    return g_scalings.emplace(key, scaling).first->second;
}

// -- what the values look like ---------------------------------------------------

namespace {

std::string numpy_name(const std::string& gdal_name) {
    static const std::map<std::string, std::string> names = {
        {"Byte", "uint8"},       {"Int8", "int8"},
        {"UInt16", "uint16"},    {"Int16", "int16"},
        {"UInt32", "uint32"},    {"Int32", "int32"},
        {"UInt64", "uint64"},    {"Int64", "int64"},
        {"Float32", "float32"},  {"Float64", "float64"},
        {"CInt16", "complex_int16"}, {"CInt32", "complex_int32"},
        {"CFloat32", "complex64"},   {"CFloat64", "complex128"}};
    const auto found = names.find(gdal_name);
    return found != names.end() ? found->second : gdal_name;
}

// A sampled value as a person reads it: 0.000 rather than 6.6e-07, 5590
// rather than 5589.9995, 0.3529 rather than 0.35294118.
std::string readable(double value) {
    if (std::fabs(value) < 5e-4) return value == 0 ? "0" : fixed(value, 3);
    if (std::fabs(value) >= 1000) return fixed(value, 0);
    char text[64];
    std::snprintf(text, sizeof text, "%.4g", value);
    return text;
}

}  // namespace

bool SampledValues::unit_range() const {
    return low && high && *low >= 0.0 && *high <= 1.0;
}

std::pair<double, double> SampledValues::suggested_range() const {
    if (unit_range()) return {0.0, 1.0};
    if (low && high && *high > *low) return {*low, *high};
    return {0.0, 255.0};
}

std::string SampledValues::describe() const {
    if (is_bytes) {
        return name + ": 8-bit, drawn as stored. The stretch applies to "
                      "16-bit and floating-point imagery.";
    }
    if (!low || !high) return name + ": " + dtype + ", no values to sample.";
    std::string text = name + ": " + dtype + ", sampled values " +
                       readable(*low) + " to " + readable(*high);
    if (unit_range()) {
        text += " - within 0 to 1, so Values 0 to 1 draws them as stored "
                "(times 255)";
    }
    return text + ".";
}

SampledValues sampled_values(Source& source) {
    SampledValues values;
    values.name = base_name(source.path());
    values.dtype = numpy_name(source.dtype());
    values.is_bytes = source.is_bytes();
    const auto table = cached_band_quantiles(source);
    if (!table) return values;
    double low = std::numeric_limits<double>::quiet_NaN();
    double high = std::numeric_limits<double>::quiet_NaN();
    for (const std::array<float, kQuantiles>& row : *table) {
        const double first = row.front();
        const double last = row.back();
        if (!std::isnan(first) && !(low <= first)) low = first;
        if (!std::isnan(last) && !(high >= last)) high = last;
    }
    if (std::isfinite(low) && std::isfinite(high)) {
        values.low = low;
        values.high = high;
    }
    return values;
}

}  // namespace geolabeller::raster
