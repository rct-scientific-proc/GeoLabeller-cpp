#include "raster/gdal_env.h"

#include <mutex>

#include <cpl_conv.h>
#include <cpl_error.h>
#include <gdal_priv.h>
#include <ogr_srs_api.h>
#include <proj.h>

#include "core/geo.h"
#include "core/paths.h"

namespace geolabeller::raster {

void init(const std::filesystem::path& share_dir) {
    static std::once_flag once;
    std::call_once(once, [&share_dir] {
        const std::string proj_dir = to_utf8(share_dir / "proj");
        const std::string gdal_dir = to_utf8(share_dir / "gdal");
        const char* const proj_paths[] = {proj_dir.c_str(), nullptr};
        OSRSetPROJSearchPaths(proj_paths);
        set_proj_data_dir(share_dir / "proj");     // core's own transforms
        CPLSetConfigOption("GDAL_DATA", gdal_dir.c_str());
        // Errors are returned to the caller (CPLGetLastErrorMsg), not
        // printed: a windowed app has nowhere to print them.
        CPLSetErrorHandler(CPLQuietErrorHandler);
        GDALAllRegister();
    });
}

void init_beside_executable() { init(executable_dir() / "share"); }

Versions versions() {
    Versions out;
    out.gdal = GDALVersionInfo("RELEASE_NAME");
    out.proj = proj_info().version;
    GDALDriverManager* manager = GetGDALDriverManager();
    for (int i = 0; i < manager->GetDriverCount(); ++i) {
        out.drivers.emplace_back(manager->GetDriver(i)->GetDescription());
    }
    return out;
}

}  // namespace geolabeller::raster
