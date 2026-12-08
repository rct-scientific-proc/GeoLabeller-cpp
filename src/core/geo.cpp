#include "core/geo.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <numbers>

#include <geodesic.h>
#include <proj.h>

#include "core/paths.h"

namespace geolabeller {

namespace {

std::mutex g_dir_guard;
std::string g_proj_dir;

const geod_geodesic& wgs84() {
    static const geod_geodesic geod = [] {
        geod_geodesic g;
        geod_init(&g, 6378137.0, 1.0 / 298.257223563);
        return g;
    }();
    return geod;
}

// One PROJ context per thread: a context and the objects made in it must
// not be used from two threads at once.
struct ThreadProj {
    PJ_CONTEXT* context = nullptr;
    std::map<std::string, std::unique_ptr<CrsTransformer>> made;

    ThreadProj() {
        context = proj_context_create();
        std::string dir;
        {
            const std::lock_guard<std::mutex> lock(g_dir_guard);
            dir = g_proj_dir;
        }
        if (!dir.empty()) {
            const char* paths[] = {dir.c_str()};
            proj_context_set_search_paths(context, 1, paths);
        }
        // Errors come back as return values; nothing is printed.
        proj_log_level(context, PJ_LOG_NONE);
    }
    ~ThreadProj() {
        made.clear();               // the PJ objects, before their context
        proj_context_destroy(context);
    }
};

ThreadProj& thread_proj() {
    thread_local ThreadProj proj;
    return proj;
}

}  // namespace

void set_proj_data_dir(const std::filesystem::path& dir) {
    const std::lock_guard<std::mutex> lock(g_dir_guard);
    g_proj_dir = to_utf8(dir);
}

double own_x(double x, const std::array<double, 6>& affine, double width,
             double height, double turn) {
    if (!(turn > 0.0)) return x;
    const double a = affine[0];
    const double b = affine[1];
    const double c = affine[2];
    const double xs[] = {c, a * width + c, b * height + c,
                         a * width + b * height + c};
    const double lowest = *std::min_element(std::begin(xs), std::end(xs));
    const double highest = *std::max_element(std::begin(xs), std::end(xs));
    if (-turn / 2.0 <= lowest && highest <= turn / 2.0) return x;
    const double middle = a * (width / 2.0) + b * (height / 2.0) + c;
    return x + turn * std::nearbyint((middle - x) / turn);
}

double geodesic_distance(double lat1, double lon1, double lat2, double lon2) {
    double distance = 0.0;
    geod_inverse(&wgs84(), lat1, lon1, lat2, lon2, &distance, nullptr,
                 nullptr);
    return std::abs(distance);
}

GeodesicLine geodesic_inverse(double lat1, double lon1, double lat2,
                              double lon2) {
    GeodesicLine line;
    double azimuth2 = 0.0;
    geod_inverse(&wgs84(), lat1, lon1, lat2, lon2, &line.distance_m,
                 &line.azimuth_deg, &azimuth2);
    // pyproj's back azimuth: the direction from the second place back to
    // the first, which is the forward azimuth there turned round.
    line.back_azimuth_deg = azimuth2 >= 0.0 ? azimuth2 - 180.0
                                            : azimuth2 + 180.0;
    return line;
}

LatLon geodesic_direct(double lat, double lon, double azimuth_deg,
                       double distance_m) {
    LatLon out;
    geod_direct(&wgs84(), lat, lon, azimuth_deg, distance_m, &out.lat,
                &out.lon, nullptr);
    return out;
}

void lonlat_to_mercator(double lon, double lat, double& x, double& y) {
    const double radians = std::numbers::pi / 180.0;
    const double clamped =
        std::clamp(lat, -kMercatorMaxLat, kMercatorMaxLat);
    x = kEarthRadius * lon * radians;
    y = kEarthRadius *
        std::log(std::tan(std::numbers::pi / 4.0 + clamped * radians / 2.0));
}

void mercator_to_lonlat(double x, double y, double& lon, double& lat) {
    const double degrees = 180.0 / std::numbers::pi;
    lon = x / kEarthRadius * degrees;
    lat = (2.0 * std::atan(std::exp(y / kEarthRadius)) -
           std::numbers::pi / 2.0) *
          degrees;
}

std::string CrsKey::text() const {
    if (epsg) return "EPSG:" + std::to_string(*epsg);
    return wkt;
}

CrsTransformer::~CrsTransformer() {
    if (forward_ != nullptr) proj_destroy(static_cast<PJ*>(forward_));
    if (inverse_ != nullptr) proj_destroy(static_cast<PJ*>(inverse_));
}

const CrsTransformer* CrsTransformer::get(const CrsKey& key) {
    if (key.empty()) return nullptr;
    ThreadProj& proj = thread_proj();
    const std::string name = key.text();
    const auto found = proj.made.find(name);
    if (found != proj.made.end()) return found->second.get();

    // A CRS that cannot be used is remembered as such (a null entry), so
    // it is tried once and not at every label.
    auto& slot = proj.made[name];
    PJ_CONTEXT* ctx = proj.context;
    const auto make = [&](const char* from, const char* to) -> PJ* {
        PJ* raw = proj_create_crs_to_crs(ctx, from, to, nullptr);
        if (raw == nullptr) return nullptr;
        PJ* ordered = proj_normalize_for_visualization(ctx, raw);
        proj_destroy(raw);
        return ordered;
    };
    PJ* forward = make(name.c_str(), "EPSG:4326");
    PJ* inverse = make("EPSG:4326", name.c_str());
    if (forward == nullptr || inverse == nullptr) {
        if (forward != nullptr) proj_destroy(forward);
        if (inverse != nullptr) proj_destroy(inverse);
        return nullptr;
    }
    std::unique_ptr<CrsTransformer> made(new CrsTransformer());
    made->forward_ = forward;
    made->inverse_ = inverse;

    // Geographic or projected, and the size of its units.
    if (PJ* crs = proj_create(ctx, name.c_str())) {
        PJ* subject = crs;
        PJ* unwrapped = nullptr;
        if (proj_get_type(crs) == PJ_TYPE_BOUND_CRS) {
            unwrapped = proj_get_source_crs(ctx, crs);
            if (unwrapped != nullptr) subject = unwrapped;
        }
        const PJ_TYPE type = proj_get_type(subject);
        const bool geographic = type == PJ_TYPE_GEOGRAPHIC_2D_CRS ||
                                type == PJ_TYPE_GEOGRAPHIC_3D_CRS ||
                                type == PJ_TYPE_GEOGRAPHIC_CRS;
        if (PJ* cs = proj_crs_get_coordinate_system(ctx, subject)) {
            double factor = 0.0;
            if (proj_cs_get_axis_info(ctx, cs, 0, nullptr, nullptr, nullptr,
                                      &factor, nullptr, nullptr, nullptr) &&
                factor > 0.0) {
                if (geographic) {
                    made->turn_ = 2.0 * std::numbers::pi / factor;
                } else {
                    made->metres_per_unit_ = factor;
                }
            }
            proj_destroy(cs);
        }
        if (geographic && made->turn_ == 0.0) made->turn_ = 360.0;
        if (!geographic && made->metres_per_unit_ == 0.0) {
            made->metres_per_unit_ = 1.0;
        }
        if (unwrapped != nullptr) proj_destroy(unwrapped);
        proj_destroy(crs);
    }
    slot = std::move(made);
    return slot.get();
}

bool CrsTransformer::to_wgs84(double x, double y, double& lon,
                              double& lat) const {
    const PJ_COORD out = proj_trans(static_cast<PJ*>(forward_), PJ_FWD,
                                    proj_coord(x, y, 0.0, 0.0));
    lon = out.xy.x;
    lat = out.xy.y;
    return std::isfinite(lon) && std::isfinite(lat);
}

bool CrsTransformer::from_wgs84(double lon, double lat, double& x,
                                double& y) const {
    const PJ_COORD out = proj_trans(static_cast<PJ*>(inverse_), PJ_FWD,
                                    proj_coord(lon, lat, 0.0, 0.0));
    x = out.xy.x;
    y = out.xy.y;
    return std::isfinite(x) && std::isfinite(y);
}

}  // namespace geolabeller
