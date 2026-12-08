// The raster library against GeoTIFFs written here through GDAL, so no test
// image has to be kept in the repository.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <process.h>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/reporters/catch_reporter_event_listener.hpp>
#include <catch2/reporters/catch_reporter_registrars.hpp>

#include <cpl_string.h>
#include <gdal_priv.h>
#include <ogr_spatialref.h>

#include "core/paths.h"
#include "raster/gdal_env.h"
#include "raster/image_header.h"
#include "raster/preview.h"
#include "scratch.h"

using namespace geolabeller;
using Catch::Matchers::WithinAbs;

namespace {

std::filesystem::path g_folder;

// GDAL and PROJ are started once, and the images live in one folder that
// goes when the run ends. The folder's name is not ASCII on purpose: every
// image is then opened through a path no ANSI code page can hold.
class Fixture : public Catch::EventListenerBase {
public:
    using Catch::EventListenerBase::EventListenerBase;

    void testRunStarting(const Catch::TestRunInfo&) override {
        raster::init_beside_executable();
        // One folder a run: two runs at once (another build of the tests)
        // must not clear each other's images away.
        g_folder = std::filesystem::temp_directory_path() /
                   from_utf8("geolabeller-tests-\xc3\xa9t\xc3\xa9-\xe8\x88\xb9-" +
                             testing::run_token());
        std::error_code ignored;
        std::filesystem::remove_all(g_folder, ignored);
        std::filesystem::create_directories(g_folder);
    }

    void testRunEnded(const Catch::TestRunStats&) override {
        std::error_code ignored;
        std::filesystem::remove_all(g_folder, ignored);
    }
};
CATCH_REGISTER_LISTENER(Fixture)

struct Recipe {
    int width = 64;
    int height = 48;
    int bands = 1;
    GDALDataType type = GDT_Byte;
    int epsg = 32633;               // 0 = no coordinate system
    // GDAL order: west, pixel width, row skew, north, column skew, -height.
    double transform[6] = {500000.0, 0.5, 0.0, 4649776.0, 0.0, -0.5};
    std::vector<std::string> options;
    bool has_nodata = false;
    double nodata = 0.0;
    bool overviews = false;
    bool colour_table = false;
};

// The value written at (column, row) of band ``band`` (1-based).
double value_at(const Recipe& recipe, int band, int column, int row) {
    if (recipe.type == GDT_Byte) {
        // A smooth ramp: the lossy codecs keep it within a few levels.
        return static_cast<double>((column + row + band * 20) % 256);
    }
    return 1000.0 + column * 10.0 + row * 7.0 + band * 100.0;
}

std::string write_tiff(const std::string& name, const Recipe& recipe) {
    const std::string path = to_utf8(g_folder / name);
    GDALDriver* driver = GetGDALDriverManager()->GetDriverByName("GTiff");
    REQUIRE(driver != nullptr);
    CPLStringList options;
    for (const std::string& option : recipe.options) {
        options.AddString(option.c_str());
    }
    GDALDatasetUniquePtr dataset(driver->Create(
        path.c_str(), recipe.width, recipe.height, recipe.bands, recipe.type,
        options.List()));
    REQUIRE(dataset);
    if (recipe.epsg != 0) {
        OGRSpatialReference srs;
        REQUIRE(srs.importFromEPSG(recipe.epsg) == OGRERR_NONE);
        REQUIRE(dataset->SetSpatialRef(&srs) == CE_None);
        REQUIRE(dataset->SetGeoTransform(
                    const_cast<double*>(recipe.transform)) == CE_None);
    }
    if (recipe.colour_table) {      // before any pixel: it is a header tag
        GDALColorTable table;
        const GDALColorEntry red = {255, 0, 0, 255};
        table.SetColorEntry(0, &red);
        REQUIRE(dataset->GetRasterBand(1)->SetColorTable(&table) == CE_None);
    }
    std::vector<double> plane(static_cast<size_t>(recipe.width) *
                              static_cast<size_t>(recipe.height));
    for (int band = 1; band <= recipe.bands; ++band) {
        for (int row = 0; row < recipe.height; ++row) {
            for (int column = 0; column < recipe.width; ++column) {
                plane[static_cast<size_t>(row) * recipe.width + column] =
                    value_at(recipe, band, column, row);
            }
        }
        GDALRasterBand* target = dataset->GetRasterBand(band);
        if (recipe.has_nodata) {
            REQUIRE(target->SetNoDataValue(recipe.nodata) == CE_None);
            // The left quarter of the image is no data.
            for (int row = 0; row < recipe.height; ++row) {
                for (int column = 0; column < recipe.width / 4; ++column) {
                    plane[static_cast<size_t>(row) * recipe.width + column] =
                        recipe.nodata;
                }
            }
        }
        REQUIRE(target->RasterIO(GF_Write, 0, 0, recipe.width, recipe.height,
                                 plane.data(), recipe.width, recipe.height,
                                 GDT_Float64, 0, 0, nullptr) == CE_None);
    }
    if (recipe.overviews) {
        const int levels[] = {2, 4};
        REQUIRE(dataset->BuildOverviews("AVERAGE", 2, levels, 0, nullptr,
                                        nullptr, nullptr) == CE_None);
    }
    dataset.reset();        // written and closed
    return path;
}

bool has(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

}  // namespace

TEST_CASE("GDAL is built for GeoTIFF and little else", "[raster]") {
    const raster::Versions versions = raster::versions();
    CHECK(versions.gdal.rfind("3.", 0) == 0);
    CHECK(versions.proj.rfind("9.", 0) == 0);
    CHECK(has(versions.drivers, "GTiff"));
    CHECK(has(versions.drivers, "COG"));
    CHECK(has(versions.drivers, "VRT"));
    CHECK(has(versions.drivers, "MEM"));
    // The bulk the port leaves behind. A format that turns up here means
    // the triplet's switches stopped working. (vcpkg's own choice is well
    // over a hundred formats.)
    for (const char* bulky : {"netCDF", "HDF5", "HDF4", "PostgreSQL", "PDF",
                              "JP2OpenJPEG", "GRIB", "NITF", "PNG", "JPEG",
                              "GPKG", "SQLite", "HFA", "GNMFile"}) {
        INFO(bulky);
        CHECK_FALSE(has(versions.drivers, bulky));
    }
    // GTiff, COG, VRT, MEM and the vector formats GDAL always builds
    // (Shapefile and the GeoJSON family).
    INFO("formats: " << versions.drivers.size());
    CHECK(versions.drivers.size() <= 12);
}

TEST_CASE("A header is read without the pixels", "[raster]") {
    Recipe recipe;
    recipe.width = 300;
    recipe.height = 200;
    recipe.bands = 3;
    recipe.type = GDT_UInt16;
    recipe.options = {"TILED=YES", "BLOCKXSIZE=128", "BLOCKYSIZE=128",
                      "COMPRESS=DEFLATE"};
    recipe.has_nodata = true;
    recipe.nodata = 0.0;
    recipe.overviews = true;
    const std::string path = write_tiff("header.tif", recipe);

    std::string error;
    const auto header = raster::read_header(path, &error);
    INFO(error);
    REQUIRE(header);
    CHECK(header->path == path);
    CHECK(header->width == 300);
    CHECK(header->height == 200);
    CHECK(header->bands == 3);
    CHECK(header->dtype == "UInt16");
    CHECK(header->block_width == 128);
    CHECK(header->block_height == 128);
    CHECK(header->compression == "DEFLATE");
    REQUIRE(header->nodata);
    CHECK(*header->nodata == 0.0);
    CHECK_FALSE(header->has_colour_table);
    REQUIRE(header->overviews.size() == 2);
    CHECK(header->overviews[0] == std::pair<int, int>{150, 100});
    CHECK(header->overviews[1] == std::pair<int, int>{75, 50});

    CHECK(header->georeferenced);
    REQUIRE(header->epsg);
    CHECK(*header->epsg == 32633);
    CHECK(header->crs_name == "WGS 84 / UTM zone 33N");
    CHECK(header->crs_wkt.find("UTM zone 33N") != std::string::npos);
    // rasterio's order: a, b, c, d, e, f.
    CHECK(header->affine ==
          std::array<double, 6>{0.5, 0.0, 500000.0, 0.0, -0.5, 4649776.0});
}

TEST_CASE("A rotated image keeps its skew terms in place", "[raster]") {
    Recipe recipe;
    recipe.transform[0] = 431200.0;     // c
    recipe.transform[1] = 0.4;          // a
    recipe.transform[2] = 0.3;          // b
    recipe.transform[3] = 4582100.0;    // f
    recipe.transform[4] = 0.3;          // d
    recipe.transform[5] = -0.4;         // e
    const auto header =
        raster::read_header(write_tiff("rotated.tif", recipe));
    REQUIRE(header);
    CHECK(header->affine ==
          std::array<double, 6>{0.4, 0.3, 431200.0, 0.3, -0.4, 4582100.0});
}

TEST_CASE("An image with no coordinate system is not georeferenced",
          "[raster]") {
    Recipe recipe;
    recipe.epsg = 0;
    const auto header = raster::read_header(write_tiff("plain.tif", recipe));
    REQUIRE(header);
    CHECK_FALSE(header->georeferenced);
    CHECK_FALSE(header->epsg);
    CHECK(header->crs_name.empty());
    CHECK(header->compression.empty());
    CHECK_FALSE(header->nodata);
    CHECK(header->overviews.empty());
    CHECK_FALSE(raster::pixel_to_lonlat(*header, 10.0, 10.0));
}

TEST_CASE("A colour table is noticed", "[raster]") {
    Recipe recipe;
    recipe.colour_table = true;
    const auto header = raster::read_header(write_tiff("palette.tif", recipe));
    REQUIRE(header);
    CHECK(header->has_colour_table);
}

TEST_CASE("A file that is not an image gives a reason, not a crash",
          "[raster]") {
    std::string error;
    CHECK_FALSE(raster::read_header(to_utf8(g_folder / "missing.tif"), &error));
    CHECK_FALSE(error.empty());
    error.clear();
    CHECK_FALSE(raster::read_preview(to_utf8(g_folder / "missing.tif"), 64,
                                     &error));
    CHECK_FALSE(error.empty());

    // A file that exists and is not an image.
    const std::filesystem::path text = g_folder / "notes.tif";
    {
        std::ofstream out(text);
        out << "not a TIFF at all";
    }
    error.clear();
    CHECK_FALSE(raster::read_header(to_utf8(text), &error));
    CHECK_FALSE(error.empty());
}

TEST_CASE("A pixel's ground place matches pyproj", "[raster]") {
    // pyproj 3.8.0 (PROJ 9.8.1), Transformer.from_crs(32633, 4326,
    // always_xy=True). 1e-9 degrees is about a tenth of a millimetre.
    Recipe recipe;
    const auto header = raster::read_header(write_tiff("utm.tif", recipe));
    REQUIRE(header);

    const auto corner = raster::pixel_to_lonlat(*header, 0.0, 0.0);
    REQUIRE(corner);
    CHECK_THAT((*corner)[0], WithinAbs(14.999999999999982, 1e-9));
    CHECK_THAT((*corner)[1], WithinAbs(41.99999797512836, 1e-9));

    const auto inside = raster::pixel_to_lonlat(*header, 100.0, 200.0);
    REQUIRE(inside);
    CHECK_THAT((*inside)[0], WithinAbs(15.00060372771615, 1e-9));
    CHECK_THAT((*inside)[1], WithinAbs(41.999097306695596, 1e-9));
}

TEST_CASE("Longitude comes first whatever the authority's axis order",
          "[raster]") {
    // EPSG:4326 lists latitude first. A file in it must still give
    // (lon, lat), as rasterio and pyproj's always_xy do.
    Recipe recipe;
    recipe.epsg = 4326;
    recipe.transform[0] = -74.0;
    recipe.transform[1] = 0.001;
    recipe.transform[3] = 40.7;
    recipe.transform[5] = -0.001;
    const auto header = raster::read_header(write_tiff("degrees.tif", recipe));
    REQUIRE(header);
    const auto place = raster::pixel_to_lonlat(*header, 10.0, 20.0);
    REQUIRE(place);
    CHECK_THAT((*place)[0], WithinAbs(-73.99, 1e-9));
    CHECK_THAT((*place)[1], WithinAbs(40.68, 1e-9));

    // Web Mercator, against pyproj: (-8237642.25, 4970241.5).
    Recipe mercator;
    mercator.epsg = 3857;
    mercator.transform[0] = -8237642.25;
    mercator.transform[1] = 1.0;
    mercator.transform[3] = 4970241.5;
    mercator.transform[5] = -1.0;
    const auto other =
        raster::read_header(write_tiff("mercator.tif", mercator));
    REQUIRE(other);
    const auto origin = raster::pixel_to_lonlat(*other, 0.0, 0.0);
    REQUIRE(origin);
    CHECK_THAT((*origin)[0], WithinAbs(-73.99999938283723, 1e-9));
    CHECK_THAT((*origin)[1], WithinAbs(40.713957002778706, 1e-9));
}

TEST_CASE("Every compression the users' imagery comes in can be read",
          "[raster]") {
    // GDAL takes libtiff with its codecs off unless the manifest names
    // them. One that is missing fails here, not on a user's file.
    const std::string codec = GENERATE("NONE", "LZW", "PACKBITS", "DEFLATE",
                                       "ZSTD", "LZMA", "LERC", "LERC_DEFLATE",
                                       "LERC_ZSTD", "WEBP", "JPEG");
    CAPTURE(codec);
    Recipe recipe;
    recipe.width = 96;
    recipe.height = 80;
    recipe.bands = 3;
    recipe.options = {"COMPRESS=" + codec, "TILED=YES", "BLOCKXSIZE=64",
                      "BLOCKYSIZE=64"};
    const std::string path = write_tiff("codec-" + codec + ".tif", recipe);

    const auto header = raster::read_header(path);
    REQUIRE(header);
    if (codec != "NONE") CHECK(header->compression == codec);

    std::string error;
    const auto preview = raster::read_preview(path, 256, &error);
    INFO(error);
    REQUIRE(preview);
    CHECK(preview->width == 96);
    CHECK(preview->height == 80);
    // Lossless codecs give back the bytes written; the lossy two come
    // close (WebP at its default quality is 17 levels off at worst on this
    // ramp). LERC is written with no error allowed by default.
    const int tolerance = (codec == "JPEG" || codec == "WEBP") ? 24 : 0;
    int worst = 0;
    for (int row = 0; row < 80; row += 7) {
        for (int column = 0; column < 96; column += 5) {
            const size_t at = (static_cast<size_t>(row) * 96 + column) * 4;
            for (int channel = 0; channel < 3; ++channel) {
                const int expected = static_cast<int>(
                    value_at(recipe, channel + 1, column, row));
                worst = std::max(
                    worst, std::abs(preview->rgba[at + channel] - expected));
            }
            CHECK(preview->rgba[at + 3] == 255);
        }
    }
    CHECK(worst <= tolerance);
}

TEST_CASE("A preview is shrunk to fit and keeps the image's shape",
          "[raster]") {
    Recipe recipe;
    recipe.width = 400;
    recipe.height = 100;
    const std::string path = write_tiff("wide.tif", recipe);

    const auto small = raster::read_preview(path, 100);
    REQUIRE(small);
    CHECK(small->width == 100);
    CHECK(small->height == 25);
    CHECK(small->rgba.size() == 100u * 25u * 4u);

    // Never enlarged.
    const auto whole = raster::read_preview(path, 4096);
    REQUIRE(whole);
    CHECK(whole->width == 400);
    CHECK(whole->height == 100);
}

TEST_CASE("One band is shown as grey", "[raster]") {
    Recipe recipe;
    const auto preview =
        raster::read_preview(write_tiff("grey.tif", recipe), 256);
    REQUIRE(preview);
    for (size_t at = 0; at < preview->rgba.size(); at += 4 * 37) {
        CHECK(preview->rgba[at] == preview->rgba[at + 1]);
        CHECK(preview->rgba[at] == preview->rgba[at + 2]);
    }
    // Byte data is shown as stored: no stretch.
    CHECK(preview->rgba[0] == static_cast<std::uint8_t>(
                                  value_at(recipe, 1, 0, 0)));
}

TEST_CASE("No-data pixels are transparent, the rest are not", "[raster]") {
    Recipe recipe;
    recipe.type = GDT_Float32;
    recipe.has_nodata = true;
    recipe.nodata = -9999.0;
    const auto preview =
        raster::read_preview(write_tiff("nodata.tif", recipe), 256);
    REQUIRE(preview);
    REQUIRE(preview->width == 64);
    const auto alpha = [&](int column, int row) {
        return preview->rgba[(static_cast<size_t>(row) * 64 + column) * 4 + 3];
    };
    CHECK(alpha(0, 0) == 0);
    CHECK(alpha(15, 47) == 0);          // the left quarter: columns 0-15
    CHECK(alpha(16, 0) == 255);
    CHECK(alpha(63, 47) == 255);
}

TEST_CASE("Data that is not 8-bit is stretched over the whole range",
          "[raster]") {
    Recipe recipe;
    recipe.type = GDT_UInt16;           // values 1100 .. 2059: all near black
    const auto preview =                // if shown unstretched
        raster::read_preview(write_tiff("sixteen.tif", recipe), 256);
    REQUIRE(preview);
    std::uint8_t darkest = 255;
    std::uint8_t brightest = 0;
    for (size_t at = 0; at < preview->rgba.size(); at += 4) {
        darkest = std::min(darkest, preview->rgba[at]);
        brightest = std::max(brightest, preview->rgba[at]);
    }
    CHECK(darkest == 0);
    CHECK(brightest == 255);
    // Brighter to the right and downwards, as written.
    const auto grey = [&](int column, int row) {
        return preview->rgba[(static_cast<size_t>(row) * 64 + column) * 4];
    };
    CHECK(grey(10, 24) < grey(50, 24));
    CHECK(grey(32, 5) < grey(32, 40));
}
