#include "raster_fixture.h"
#include "scratch.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <string_view>

#include <catch2/catch_test_macros.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <cpl_conv.h>
#include <cpl_multiproc.h>
#include <cpl_string.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include "core/paths.h"
#include "core/sha256.h"
#include "json_compare.h"
#include "raster/gdal_env.h"

namespace geolabeller::testing {

namespace {

std::mutex g_lock;
std::filesystem::path g_root;

std::string posix(const std::filesystem::path& path) {
    std::string text = to_utf8(path);
    std::replace(text.begin(), text.end(), '\\', '/');
    return text;
}

// GDAL is started before any test, and the folder of this run goes when
// the run ends.
class Fixture : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunStarting(const Catch::TestRunInfo&) override {
        raster::init_beside_executable();
    }

    void testRunEnded(const Catch::TestRunStats&) override {
        std::lock_guard lock(g_lock);
        // GEOLABELLER_KEEP_TEST_FILES: the images and copies stay, to be
        // looked at when a comparison fails.
        if (g_root.empty() ||
            CPLGetConfigOption("GEOLABELLER_KEEP_TEST_FILES", nullptr) !=
                nullptr) {
            return;
        }
        std::error_code ignored;
        std::filesystem::remove_all(g_root, ignored);
    }
};
CATCH_REGISTER_LISTENER(Fixture)

// A config option for this thread until the guard goes.
class Config {
public:
    Config(const char* key, const char* value) : key_(key) {
        const char* before = CPLGetThreadLocalConfigOption(key, nullptr);
        had_ = before != nullptr;
        if (had_) before_ = before;
        CPLSetThreadLocalConfigOption(key, value);
    }
    ~Config() {
        CPLSetThreadLocalConfigOption(key_, had_ ? before_.c_str() : nullptr);
    }
    Config(const Config&) = delete;
    Config& operator=(const Config&) = delete;

private:
    const char* key_;
    bool had_ = false;
    std::string before_;
};

struct TypeName {
    GDALDataType type;
    const char* name;
};
constexpr TypeName kTypes[] = {
    {GDT_Byte, "uint8"},     {GDT_Int8, "int8"},
    {GDT_UInt16, "uint16"},  {GDT_Int16, "int16"},
    {GDT_UInt32, "uint32"},  {GDT_Int32, "int32"},
    {GDT_UInt64, "uint64"},  {GDT_Int64, "int64"},
    {GDT_Float32, "float32"}, {GDT_Float64, "float64"},
};

GDALDataType type_named(const std::string& name) {
    for (const TypeName& entry : kTypes) {
        if (name == entry.name) return entry.type;
    }
    FAIL("no such pixel type: " << name);
    return GDT_Unknown;
}

std::string name_of(GDALDataType type) {
    for (const TypeName& entry : kTypes) {
        if (type == entry.type) return entry.name;
    }
    return GDALGetDataTypeName(type);
}

// One value of a buffer of ``type`` as a double, and a double put in.
double value_at(const std::uint8_t* at, GDALDataType type) {
    switch (type) {
#define GEOLABELLER_CASE(gdal, cpp)                                        \
    case gdal: {                                                           \
        cpp v;                                                             \
        std::memcpy(&v, at, sizeof v);                                     \
        return static_cast<double>(v);                                     \
    }
        GEOLABELLER_CASE(GDT_Byte, std::uint8_t)
        GEOLABELLER_CASE(GDT_Int8, std::int8_t)
        GEOLABELLER_CASE(GDT_UInt16, std::uint16_t)
        GEOLABELLER_CASE(GDT_Int16, std::int16_t)
        GEOLABELLER_CASE(GDT_UInt32, std::uint32_t)
        GEOLABELLER_CASE(GDT_Int32, std::int32_t)
        GEOLABELLER_CASE(GDT_UInt64, std::uint64_t)
        GEOLABELLER_CASE(GDT_Int64, std::int64_t)
        GEOLABELLER_CASE(GDT_Float32, float)
        GEOLABELLER_CASE(GDT_Float64, double)
#undef GEOLABELLER_CASE
        default:
            return 0.0;
    }
}

void put_value(std::uint8_t* at, GDALDataType type, double value) {
    switch (type) {
#define GEOLABELLER_CASE(gdal, cpp)                                        \
    case gdal: {                                                           \
        const cpp v = static_cast<cpp>(value);                             \
        std::memcpy(at, &v, sizeof v);                                     \
        return;                                                            \
    }
        GEOLABELLER_CASE(GDT_Byte, std::uint8_t)
        GEOLABELLER_CASE(GDT_Int8, std::int8_t)
        GEOLABELLER_CASE(GDT_UInt16, std::uint16_t)
        GEOLABELLER_CASE(GDT_Int16, std::int16_t)
        GEOLABELLER_CASE(GDT_UInt32, std::uint32_t)
        GEOLABELLER_CASE(GDT_Int32, std::int32_t)
        GEOLABELLER_CASE(GDT_UInt64, std::uint64_t)
        GEOLABELLER_CASE(GDT_Int64, std::int64_t)
        GEOLABELLER_CASE(GDT_Float32, float)
        GEOLABELLER_CASE(GDT_Float64, double)
#undef GEOLABELLER_CASE
        default:
            return;
    }
}

bool given(const Json& recipe, const char* key) {
    return recipe.contains(key) && !recipe[key].is_null();
}

// A recipe's number: "nan", "inf" and "-inf" are spelled out in JSON.
double number(const Json& value) {
    if (value.is_string()) {
        const std::string text = value.get<std::string>();
        if (text == "nan") return std::numeric_limits<double>::quiet_NaN();
        const double inf = std::numeric_limits<double>::infinity();
        return text == "inf" ? inf : -inf;
    }
    return value.get<double>();
}

// Python's %: the sign of the divisor.
std::int64_t floor_mod(std::int64_t a, std::int64_t b) {
    std::int64_t m = a % b;
    if (m != 0 && ((m < 0) != (b < 0))) m += b;
    return m;
}

// One band (1-based) of the recipe's pattern, row by row.
std::vector<double> plane(const Json& recipe, int band) {
    const int width = recipe["width"].get<int>();
    const int height = recipe["height"].get<int>();
    const Json& p = recipe["pattern"];
    const std::string kind = p["kind"].get<std::string>();
    std::vector<double> out(static_cast<size_t>(width) * height);
    for (std::int64_t r = 0; r < height; ++r) {
        for (std::int64_t c = 0; c < width; ++c) {
            std::int64_t v = 0;
            if (kind == "ramp") {
                v = floor_mod(c * p["kx"].get<std::int64_t>() +
                                  r * p["ky"].get<std::int64_t>() +
                                  band * p["kb"].get<std::int64_t>() +
                                  floor_mod(c * r,
                                            p["kd"].get<std::int64_t>()),
                              p["mod"].get<std::int64_t>()) +
                    p["offset"].get<std::int64_t>();
            } else if (kind == "noise") {
                const std::uint64_t mask = 0xFFFFFFFFull;
                std::uint64_t x =
                    (static_cast<std::uint64_t>(c) * 73856093ull) ^
                    (static_cast<std::uint64_t>(r) * 19349663ull) ^
                    static_cast<std::uint64_t>(
                        band * 83492791ll + p["seed"].get<std::int64_t>());
                x &= mask;
                x = (x * 2654435761ull + 12345ull) & mask;
                x ^= x >> 13;
                x = (x * 1274126177ull) & mask;
                x ^= x >> 16;
                v = static_cast<std::int64_t>(
                        x % p["mod"].get<std::uint64_t>()) +
                    p["offset"].get<std::int64_t>();
            } else if (kind == "index") {
                v = r * width + c;
            } else if (kind == "constant") {
                v = p["value"].get<std::int64_t>();
            } else {
                FAIL("no such pattern: " << kind);
            }
            double value = static_cast<double>(v);
            if (p.contains("scale")) {
                value = value * p["scale"][0].get<double>() /
                        p["scale"][1].get<double>();
            }
            out[static_cast<size_t>(r) * width + c] = value;
        }
    }
    return out;
}

// The recipe's rectangles set in ``planes`` (one per band).
void patch(std::vector<std::vector<double>>& planes, const Json& recipe,
           const char* key, int width) {
    if (!given(recipe, key)) return;
    for (const Json& rectangle : recipe[key]) {
        std::vector<int> bands;
        if (given(rectangle, "bands") && !rectangle["bands"].empty()) {
            bands = rectangle["bands"].get<std::vector<int>>();
        } else {
            for (int b = 1; b <= static_cast<int>(planes.size()); ++b) {
                bands.push_back(b);
            }
        }
        const double value = number(rectangle["value"]);
        for (const int band : bands) {
            std::vector<double>& target = planes[static_cast<size_t>(band) - 1];
            for (int r = rectangle["rows"][0]; r < rectangle["rows"][1]; ++r) {
                for (int c = rectangle["cols"][0]; c < rectangle["cols"][1];
                     ++c) {
                    target[static_cast<size_t>(r) * width + c] = value;
                }
            }
        }
    }
}

// rasterio's update_tags: the object's own tags with these set in them.
void update_tags(GDALMajorObject* object, const Json& tags,
                 const char* domain = nullptr) {
    CPLStringList list(CSLDuplicate(object->GetMetadata(domain)));
    for (const auto& item : tags.items()) {
        list.SetNameValue(item.key().c_str(),
                          item.value().get<std::string>().c_str());
    }
    REQUIRE(object->SetMetadata(list.List(), domain) == CE_None);
}

// rasterio's creation options from the keywords it was opened with.
CPLStringList creation_options(const Json& recipe) {
    CPLStringList options;
    if (!given(recipe, "options")) return options;
    Json keywords = recipe["options"];
    bool tiled = false;
    if (keywords.contains("tiled")) {
        tiled = keywords["tiled"].get<bool>();
        keywords.erase("tiled");
    }
    if (tiled) {
        if (!keywords.contains("blockxsize") ||
            !keywords.contains("blockysize")) {
            keywords.erase("blockxsize");
            keywords.erase("blockysize");
        }
        keywords["tiled"] = "TRUE";
    }
    for (const auto& item : keywords.items()) {
        std::string key = item.key();
        std::transform(key.begin(), key.end(), key.begin(), [](char c) {
            return static_cast<char>(
                std::toupper(static_cast<unsigned char>(c)));
        });
        const Json& value = item.value();
        std::string text;
        if (value.is_string()) {
            text = value.get<std::string>();
        } else if (value.is_boolean()) {
            text = value.get<bool>() ? "True" : "False";
        } else {
            text = value.dump();
        }
        options.SetNameValue(key.c_str(), text.c_str());
    }
    return options;
}

// The value rasterio calls a band's nodata: GDAL's, when it is set and a
// value the band's type can hold.
bool nodata_of(GDALRasterBand* band, double& value) {
    int set = 0;
    value = band->GetNoDataValue(&set);
    if (!set) return false;
    switch (band->GetRasterDataType()) {
        case GDT_Float32:
            return std::isnan(value) || std::isinf(value) ||
                   std::abs(value) <=
                       static_cast<double>(std::numeric_limits<float>::max());
        case GDT_Float64:
            return true;
        case GDT_Byte: return value >= 0 && value <= 255;
        case GDT_Int8: return value >= -128 && value <= 127;
        case GDT_UInt16: return value >= 0 && value <= 65535;
        case GDT_Int16: return value >= -32768 && value <= 32767;
        case GDT_UInt32: return value >= 0 && value <= 4294967295.0;
        case GDT_Int32:
            return value >= -2147483648.0 && value <= 2147483647.0;
        case GDT_UInt64: return value >= 0 && value < 18446744073709551616.0;
        case GDT_Int64:
            return value >= -9223372036854775808.0 &&
                   value < 9223372036854775808.0;
        default:
            return true;
    }
}

// A number as the oracle writes it: always a float, NaN and the
// infinities as text.
Json json_number(double value) {
    if (std::isnan(value)) return "nan";
    if (std::isinf(value)) return value > 0 ? "inf" : "-inf";
    return value;
}

constexpr const char* kColourNames[] = {
    "undefined", "gray",  "palette",    "red",       "green",  "blue",
    "alpha",     "hue",   "saturation", "lightness", "cyan",   "magenta",
    "yellow",    "black", "Y",          "Cb",        "Cr"};

Json tags_of(GDALMajorObject* object, const char* domain = nullptr) {
    std::map<std::string, std::string> sorted;
    CSLConstList list = object->GetMetadata(domain);
    for (int i = 0; list != nullptr && list[i] != nullptr; ++i) {
        const std::string_view item(list[i]);
        const size_t equals = item.find('=');
        if (equals == std::string_view::npos) continue;
        sorted[std::string(item.substr(0, equals))] =
            std::string(item.substr(equals + 1));
    }
    Json out = Json::object();
    for (const auto& [key, value] : sorted) out[key] = value;
    return out;
}

// A band's pixels in its own type.
std::vector<std::uint8_t> read_band(GDALRasterBand* band, GDALDataType type) {
    const int width = band->GetXSize();
    const int height = band->GetYSize();
    std::vector<std::uint8_t> values(static_cast<size_t>(width) * height *
                                     GDALGetDataTypeSizeBytes(type));
    REQUIRE(band->RasterIO(GF_Read, 0, 0, width, height, values.data(),
                           width, height, type, 0, 0) == CE_None);
    return values;
}

std::string digest_of(const std::vector<std::uint8_t>& values,
                      GDALDataType type) {
    return digest(values.data(),
                  values.size() / GDALGetDataTypeSizeBytes(type),
                  name_of(type));
}

GDALDatasetUniquePtr open_for_describe(const std::string& path,
                                       int overview_level = -1) {
    CPLStringList options;
    if (overview_level >= 0) {
        options.SetNameValue("OVERVIEW_LEVEL",
                             std::to_string(overview_level).c_str());
    }
    GDALDatasetUniquePtr dataset(GDALDataset::FromHandle(GDALOpenEx(
        path.c_str(), GDAL_OF_RASTER | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR,
        nullptr, options.List(), nullptr)));
    INFO(path << ": " << CPLGetLastErrorMsg());
    REQUIRE(dataset);
    return dataset;
}

}  // namespace

std::string work_folder(const std::string& name) {
    std::lock_guard lock(g_lock);
    if (g_root.empty()) {
        // A folder of this process's own: CTest runs each test case as a
        // process, several at once, and one must not clear another's files.
        // (run_token: a process's number alone was found again.)
        g_root = std::filesystem::temp_directory_path() /
                 from_utf8("geolabeller-exports-\xc3\xa9t\xc3\xa9-\xe8\x88\xb9-" + run_token());
        std::error_code ignored;
        std::filesystem::remove_all(g_root, ignored);
    }
    const std::filesystem::path folder = g_root / from_utf8(name);
    std::filesystem::create_directories(folder);
    return posix(folder);
}

std::string write_image(const Json& recipe, const std::string& folder) {
    const std::string path = folder + "/" + recipe["name"].get<std::string>();
    std::filesystem::create_directories(from_utf8(path).parent_path());
    const int width = recipe["width"].get<int>();
    const int height = recipe["height"].get<int>();
    const int bands = recipe["bands"].get<int>();
    const GDALDataType type = type_named(recipe["dtype"].get<std::string>());
    const size_t cells = static_cast<size_t>(width) * height;
    const size_t size = static_cast<size_t>(GDALGetDataTypeSizeBytes(type));

    std::vector<std::vector<double>> planes;
    for (int band = 1; band <= bands; ++band) {
        planes.push_back(plane(recipe, band));
    }
    patch(planes, recipe, "patches", width);
    std::vector<std::uint8_t> pixels(cells * size * bands);
    for (int band = 0; band < bands; ++band) {
        for (size_t i = 0; i < cells; ++i) {
            put_value(&pixels[(band * cells + i) * size], type,
                      planes[static_cast<size_t>(band)][i]);
        }
    }

    const bool masked = given(recipe, "mask");
    std::unique_ptr<Config> internal_mask;
    if (masked) {
        internal_mask = std::make_unique<Config>(
            "GDAL_TIFF_INTERNAL_MASK",
            recipe["mask"]["internal"].get<bool>() ? "ON" : "OFF");
    }
    {
        GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
        REQUIRE(driver != nullptr);
        CPLStringList options = creation_options(recipe);
        GDALDatasetUniquePtr dataset(driver->Create(
            path.c_str(), width, height, bands, type, options.List()));
        INFO(path << ": " << CPLGetLastErrorMsg());
        REQUIRE(dataset);
        if (given(recipe, "nodata")) {
            for (int band = 1; band <= bands; ++band) {
                REQUIRE(dataset->GetRasterBand(band)->SetNoDataValue(
                            number(recipe["nodata"])) == CE_None);
            }
        }
        if (given(recipe, "transform") && !recipe["transform"].empty()) {
            const std::vector<double> t =
                recipe["transform"].get<std::vector<double>>();
            double gdal[6] = {t[2], t[0], t[1], t[5], t[3], t[4]};
            REQUIRE(dataset->SetGeoTransform(gdal) == CE_None);
        }
        if (given(recipe, "crs") &&
            !recipe["crs"].get<std::string>().empty()) {
            const std::string crs = recipe["crs"].get<std::string>();
            REQUIRE(crs.rfind("EPSG:", 0) == 0);
            OGRSpatialReference srs;
            REQUIRE(srs.importFromEPSG(std::atoi(crs.c_str() + 5)) ==
                    OGRERR_NONE);
            char* wkt = nullptr;
            REQUIRE(srs.exportToWkt(&wkt) == OGRERR_NONE);
            const CPLErr set = dataset->SetProjection(wkt);
            CPLFree(wkt);
            REQUIRE(set == CE_None);
        }
        REQUIRE(dataset->RasterIO(GF_Write, 0, 0, width, height,
                                  pixels.data(), width, height, type, bands,
                                  nullptr, 0, 0, 0, nullptr) == CE_None);
        if (given(recipe, "colormap") && !recipe["colormap"].empty()) {
            GDALColorTable table(GPI_RGB);
            int index = 0;
            for (const Json& entry : recipe["colormap"]) {
                const GDALColorEntry colour = {
                    entry[0].get<short>(), entry[1].get<short>(),
                    entry[2].get<short>(), entry[3].get<short>()};
                table.SetColorEntry(index++, &colour);
            }
            GDALRasterBand* band = dataset->GetRasterBand(1);
            band->SetColorInterpretation(GCI_PaletteIndex);
            band->SetColorTable(&table);
        }
        if (masked) {
            std::vector<std::vector<double>> valid(
                1, std::vector<double>(cells, 255.0));
            patch(valid, recipe["mask"], "patches", width);
            std::vector<std::uint8_t> mask(cells);
            for (size_t i = 0; i < cells; ++i) {
                mask[i] = static_cast<std::uint8_t>(valid[0][i]);
            }
            GDALRasterBand* band = dataset->GetRasterBand(1);
            bool every = true;
            for (int b = 1; b <= bands; ++b) {
                every = every && (dataset->GetRasterBand(b)->GetMaskFlags() &
                                  GMF_PER_DATASET) != 0;
            }
            if (!every) {
                REQUIRE(band->CreateMaskBand(GMF_PER_DATASET) == CE_None);
            }
            REQUIRE(band->GetMaskBand()->RasterIO(
                        GF_Write, 0, 0, width, height, mask.data(), width,
                        height, GDT_Byte, 0, 0) == CE_None);
        }
        if (given(recipe, "tags") && !recipe["tags"].empty()) {
            update_tags(dataset.get(), recipe["tags"]);
        }
        if (given(recipe, "band_tags")) {
            int band = 1;
            for (const Json& tags : recipe["band_tags"]) {
                if (!tags.empty()) {
                    update_tags(dataset->GetRasterBand(band), tags);
                }
                ++band;
            }
        }
        const auto text_or_empty = [](const Json& value) {
            return value.is_string() ? value.get<std::string>()
                                     : std::string();
        };
        if (given(recipe, "descriptions") &&
            !recipe["descriptions"].empty()) {
            for (int b = 1; b <= bands; ++b) {
                dataset->GetRasterBand(b)->SetDescription(
                    text_or_empty(recipe["descriptions"][b - 1]).c_str());
            }
        }
        if (given(recipe, "scales") && !recipe["scales"].empty()) {
            for (int b = 1; b <= bands; ++b) {
                dataset->GetRasterBand(b)->SetScale(
                    recipe["scales"][b - 1].get<double>());
            }
        }
        if (given(recipe, "offsets") && !recipe["offsets"].empty()) {
            for (int b = 1; b <= bands; ++b) {
                dataset->GetRasterBand(b)->SetOffset(
                    recipe["offsets"][b - 1].get<double>());
            }
        }
        if (given(recipe, "units") && !recipe["units"].empty()) {
            for (int b = 1; b <= bands; ++b) {
                dataset->GetRasterBand(b)->SetUnitType(
                    text_or_empty(recipe["units"][b - 1]).c_str());
            }
        }
        if (given(recipe, "overviews")) {
            std::vector<int> factors =
                recipe["overviews"]["factors"].get<std::vector<int>>();
            std::string method =
                recipe["overviews"]["resampling"].get<std::string>();
            std::transform(method.begin(), method.end(), method.begin(),
                           [](char c) {
                               return static_cast<char>(std::toupper(
                                   static_cast<unsigned char>(c)));
                           });
            dataset->FlushCache();
            REQUIRE(dataset->BuildOverviews(
                        method.c_str(), static_cast<int>(factors.size()),
                        factors.data(), 0, nullptr, nullptr, nullptr) ==
                    CE_None);
        }
    }
    if (given(recipe, "late_tags") && !recipe["late_tags"].empty()) {
        GDALDatasetUniquePtr dataset(GDALDataset::FromHandle(GDALOpenEx(
            path.c_str(), GDAL_OF_RASTER | GDAL_OF_UPDATE, nullptr, nullptr,
            nullptr)));
        REQUIRE(dataset);
        update_tags(dataset.get(), recipe["late_tags"]);
    }
    return path;
}

std::string digest(const void* values, size_t count,
                   const std::string& type_name) {
    const GDALDataType type = type_named(type_name);
    const size_t size = static_cast<size_t>(GDALGetDataTypeSizeBytes(type));
    std::string bytes(static_cast<const char*>(values), count * size);
    if (type == GDT_Float32) {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        for (size_t i = 0; i < count; ++i) {
            float v;
            std::memcpy(&v, &bytes[i * size], size);
            if (std::isnan(v)) std::memcpy(&bytes[i * size], &nan, size);
        }
    } else if (type == GDT_Float64) {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        for (size_t i = 0; i < count; ++i) {
            double v;
            std::memcpy(&v, &bytes[i * size], size);
            if (std::isnan(v)) std::memcpy(&bytes[i * size], &nan, size);
        }
    }
    return sha256_hex(bytes);
}

Json describe(const std::string& path) {
    // As rasterio opens a file: only the overviews that are stored.
    const Config no_implicit("GTIFF_IMPLICIT_JPEG_OVR", "NO");
    GDALDatasetUniquePtr dataset = open_for_describe(path);
    const int width = dataset->GetRasterXSize();
    const int height = dataset->GetRasterYSize();
    const int count = dataset->GetRasterCount();
    Json out = Json::object();
    out["width"] = width;
    out["height"] = height;
    out["count"] = count;

    Json dtypes = Json::array();
    Json nodata = Json::array();
    Json colours = Json::array();
    Json flags = Json::array();
    Json blocks = Json::array();
    Json band_tags = Json::array();
    Json descriptions = Json::array();
    Json scales = Json::array();
    Json offsets = Json::array();
    Json units = Json::array();
    Json colormaps = Json::array();
    Json pixels = Json::array();
    std::vector<std::vector<std::uint8_t>> data;
    std::vector<GDALDataType> types;
    for (int b = 1; b <= count; ++b) {
        GDALRasterBand* band = dataset->GetRasterBand(b);
        const GDALDataType type = band->GetRasterDataType();
        types.push_back(type);
        dtypes.push_back(name_of(type));
        double value = 0.0;
        nodata.push_back(nodata_of(band, value) ? json_number(value)
                                                 : Json(nullptr));
        const int colour = static_cast<int>(band->GetColorInterpretation());
        colours.push_back(colour < 17 ? std::string(kColourNames[colour])
                                      : std::to_string(colour));
        flags.push_back(band->GetMaskFlags() & 15);
        int block_x = 0;
        int block_y = 0;
        band->GetBlockSize(&block_x, &block_y);
        blocks.push_back(Json::array({block_y, block_x}));
        band_tags.push_back(tags_of(band));
        const std::string description = band->GetDescription();
        descriptions.push_back(description.empty() ? Json(nullptr)
                                                   : Json(description));
        scales.push_back(band->GetScale());
        offsets.push_back(band->GetOffset());
        const std::string unit = band->GetUnitType();
        units.push_back(unit.empty() ? Json(nullptr) : Json(unit));
        const GDALColorTable* table = band->GetColorTable();
        if (table == nullptr) {
            colormaps.push_back(nullptr);
        } else {
            Json entries = Json::array();
            for (int i = 0; i < table->GetColorEntryCount(); ++i) {
                const GDALColorEntry* entry = table->GetColorEntry(i);
                entries.push_back(Json::array(
                    {entry->c1, entry->c2, entry->c3, entry->c4}));
            }
            colormaps.push_back(entries);
        }
        data.push_back(read_band(band, type));
        pixels.push_back(digest_of(data.back(), type));
    }
    out["dtypes"] = dtypes;
    double transform[6] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
    dataset->GetGeoTransform(transform);
    out["transform"] = Json::array();
    for (const double value : transform) out["transform"].push_back(value);
    const char* projection = dataset->GetProjectionRef();
    if (projection == nullptr || *projection == '\0') {
        out["crs"] = nullptr;
    } else {
        OGRSpatialReference srs;
        REQUIRE(srs.importFromWkt(projection) == OGRERR_NONE);
        char* wkt = nullptr;
        REQUIRE(srs.exportToWkt(&wkt) == OGRERR_NONE);
        out["crs"] = std::string(wkt);
        CPLFree(wkt);
    }
    out["nodata"] = nodata;
    out["colorinterp"] = colours;
    out["mask_flags"] = flags;
    out["blocks"] = blocks;
    out["structure"] = tags_of(dataset.get(), "IMAGE_STRUCTURE");
    // GDAL 3.13 says LAYOUT=COG of any file laid out as one; the Python
    // app's GDAL (3.12), which described these images, does not.
    out["structure"].erase("LAYOUT");
    out["tags"] = tags_of(dataset.get());
    out["band_tags"] = band_tags;
    out["rio_overview"] = tags_of(dataset.get(), "rio_overview");
    out["descriptions"] = descriptions;
    out["scales"] = scales;
    out["offsets"] = offsets;
    out["units"] = units;
    out["colormaps"] = colormaps;
    out["pixels"] = pixels;

    constexpr double kSpots[][2] = {{0.0, 0.0},    {0.5, 0.5},
                                    {0.999, 0.25}, {0.3, 0.999},
                                    {0.13, 0.71},  {0.999, 0.999}};
    Json samples = Json::array();
    for (const auto& spot : kSpots) {
        const size_t row = static_cast<size_t>(spot[1] * (height - 1));
        const size_t column = static_cast<size_t>(spot[0] * (width - 1));
        Json values = Json::array();
        for (int b = 0; b < count; ++b) {
            const size_t size =
                static_cast<size_t>(GDALGetDataTypeSizeBytes(types[b]));
            values.push_back(json_number(value_at(
                &data[b][(row * width + column) * size], types[b])));
        }
        samples.push_back(values);
    }
    out["samples"] = samples;
    GDALRasterBand* first = dataset->GetRasterBand(1);
    out["mask"] = digest_of(read_band(first->GetMaskBand(), GDT_Byte),
                            GDT_Byte);
    const int levels = first->GetOverviewCount();
    dataset.reset();

    Json overviews = Json::array();
    for (int level = 0; level < levels; ++level) {
        GDALDatasetUniquePtr overview = open_for_describe(path, level);
        Json entry = Json::object();
        entry["size"] = Json::array(
            {overview->GetRasterXSize(), overview->GetRasterYSize()});
        Json level_pixels = Json::array();
        for (int b = 1; b <= overview->GetRasterCount(); ++b) {
            GDALRasterBand* band = overview->GetRasterBand(b);
            level_pixels.push_back(digest_of(
                read_band(band, band->GetRasterDataType()),
                band->GetRasterDataType()));
        }
        entry["pixels"] = level_pixels;
        entry["mask"] = digest_of(
            read_band(overview->GetRasterBand(1)->GetMaskBand(), GDT_Byte),
            GDT_Byte);
        overviews.push_back(entry);
    }
    out["overviews"] = overviews;
    return out;
}

std::vector<double> band_values(const std::string& path, int band,
                                int overview_level, int* width, int* height) {
    const Config no_implicit("GTIFF_IMPLICIT_JPEG_OVR", "NO");
    GDALDatasetUniquePtr dataset = open_for_describe(path, overview_level);
    *width = dataset->GetRasterXSize();
    *height = dataset->GetRasterYSize();
    std::vector<double> values(static_cast<size_t>(*width) * *height);
    REQUIRE(dataset->GetRasterBand(band)->RasterIO(
                GF_Read, 0, 0, *width, *height, values.data(), *width, *height,
                GDT_Float64, 0, 0) == CE_None);
    return values;
}

std::string with_tokens(std::string text, const Tokens& tokens) {
    for (const auto& [token, value] : tokens) {
        size_t at = 0;
        while ((at = text.find(token, at)) != std::string::npos) {
            text.replace(at, token.size(), value);
            at += value.size();
        }
    }
    return text;
}

std::string as_tokens(std::string text, const Tokens& tokens) {
    for (const auto& [token, value] : tokens) {
        size_t at = 0;
        while ((at = text.find(value, at)) != std::string::npos) {
            text.replace(at, value.size(), token);
            at += token.size();
        }
    }
    return text;
}

std::vector<std::string> files_under(const std::string& folder) {
    std::vector<std::string> out;
    const std::filesystem::path root = from_utf8(folder);
    std::error_code failed;
    for (std::filesystem::recursive_directory_iterator entries(root, failed);
         !failed && entries != std::filesystem::recursive_directory_iterator();
         entries.increment(failed)) {
        if (entries->is_regular_file()) {
            out.push_back(posix(entries->path().lexically_relative(root)));
        }
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::string differences(Json mine, const Json& theirs) {
    CompareOptions options;
    options.any_number_kind = true;
    std::vector<std::string> lines;
    compare(mine, theirs, options, lines);
    return joined(lines);
}

}  // namespace geolabeller::testing
