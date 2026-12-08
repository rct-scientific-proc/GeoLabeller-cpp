#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>

namespace geolabeller {

// A place on the ground, WGS84 degrees. A struct, not a pair: the Python
// app passes (lat, lon) in some places and (lon, lat) in others, and that
// has been a bug more than once.
struct LatLon {
    double lat = 0.0;
    double lon = 0.0;
};

// Where PROJ finds proj.db. Set once at start, before any transform is
// made (raster::init does it).
void set_proj_data_dir(const std::filesystem::path& dir);

// -- the ellipsoid ---------------------------------------------------------
// One ellipsoid in the application, WGS84: label distances, the exported
// geodesic_* fields and headings all measure on it.

// Distance in metres between two places.
double geodesic_distance(double lat1, double lon1, double lat2, double lon2);

// ``x`` - a longitude in a geographic CRS's own units - where a file has
// it. A file written past 180 degrees runs on past it (179.99 to 180.01),
// a whole turn away from the longitude a click stores: x is brought to
// the turn nearest the file's middle. Every other file - one that lies
// within half a turn either way, or a projected one (``turn`` 0) - keeps
// x. ``affine`` as GDAL orders it for pixel to CRS: a, b, c, d, e, f.
double own_x(double x, const std::array<double, 6>& affine, double width,
             double height, double turn);

struct GeodesicLine {
    double distance_m = 0.0;
    double azimuth_deg = 0.0;       // at the first place, clockwise from north
    double back_azimuth_deg = 0.0;  // at the second, the same way round
};
GeodesicLine geodesic_inverse(double lat1, double lon1, double lat2,
                              double lon2);

// The place ``distance_m`` from (lat, lon) along ``azimuth_deg``.
LatLon geodesic_direct(double lat, double lon, double azimuth_deg,
                       double distance_m);

// -- Web Mercator (EPSG:3857), the map's own coordinates ---------------------

constexpr double kEarthRadius = 6378137.0;
constexpr double kMercatorMax = 20037508.342789244;     // pi * radius
constexpr double kMercatorMaxLat = 85.0511287798066;

void lonlat_to_mercator(double lon, double lat, double& x, double& y);
void mercator_to_lonlat(double x, double y, double& lon, double& lat);

// -- an image's coordinate system ---------------------------------------------

// What names a CRS: an EPSG code, else its WKT.
struct CrsKey {
    std::optional<int> epsg;
    std::string wkt;

    bool empty() const { return !epsg && wkt.empty(); }
    std::string text() const;       // "EPSG:32618", or the WKT
    bool operator==(const CrsKey&) const = default;
};

// Transforms between one CRS and WGS84 longitude / latitude, x first both
// ways (pyproj's always_xy). Made at most once per CRS and thread; use the
// pointer on the thread that asked for it.
class CrsTransformer {
public:
    // nullptr for a CRS PROJ cannot use.
    static const CrsTransformer* get(const CrsKey& key);

    // False when the point cannot be transformed.
    bool to_wgs84(double x, double y, double& lon, double& lat) const;
    bool from_wgs84(double lon, double lat, double& x, double& y) const;

    // The length of a whole turn in the CRS's own units (360 for degrees),
    // for a geographic CRS; 0 for a projected one.
    double turn() const { return turn_; }

    // Metres per unit along the axes of a projected CRS (1 for metres,
    // 0.3048... for feet); 0 for a geographic one.
    double metres_per_unit() const { return metres_per_unit_; }

    ~CrsTransformer();
    CrsTransformer(const CrsTransformer&) = delete;
    CrsTransformer& operator=(const CrsTransformer&) = delete;

private:
    CrsTransformer() = default;
    void* forward_ = nullptr;       // PJ*: CRS -> WGS84
    void* inverse_ = nullptr;       // PJ*: WGS84 -> CRS
    double turn_ = 0.0;
    double metres_per_unit_ = 0.0;
};

}  // namespace geolabeller
