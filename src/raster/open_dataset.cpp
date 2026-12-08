#include "raster/open_dataset.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string_view>
#include <system_error>
#include <unordered_map>

#include <cpl_conv.h>
#include <cpl_error.h>

#include "core/paths.h"

namespace geolabeller::raster {

std::string last_error(const std::string& fallback) {
    const char* last = CPLGetLastErrorMsg();
    return (last != nullptr && *last != '\0') ? std::string(last) : fallback;
}

namespace {

// Files GDAL looks for beside a raster. A folder holding any of them keeps
// its listing: skip it there and GDAL never finds the file - an external
// pyramid (.ovr) would silently stop being used.
constexpr std::array<std::string_view, 14> kSidecarSuffixes = {
    ".ovr", ".aux.xml", ".aux", ".rrd", ".msk",  ".tab", ".prj",
    ".tfw", ".tifw",    ".tiffw", ".wld", ".jgw", ".pgw", ".j2w"};

std::mutex g_folders_lock;
// folder -> true when it is known to hold no sidecar file. Not refreshed:
// a sidecar added while the app runs is found at the next start.
std::unordered_map<std::string, bool> g_sidecar_free;

bool holds_no_sidecars(const std::filesystem::path& folder) {
    std::error_code failed;
    std::filesystem::directory_iterator entries(folder, failed);
    if (failed) return false;   // not knowing is not knowing there are none
    for (; entries != std::filesystem::directory_iterator();
         entries.increment(failed)) {
        if (failed) return false;
        std::string name = to_utf8(entries->path().filename());
        std::transform(name.begin(), name.end(), name.begin(), [](char c) {
            return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        });
        for (const std::string_view suffix : kSidecarSuffixes) {
            if (name.size() >= suffix.size() &&
                name.compare(name.size() - suffix.size(), suffix.size(),
                             suffix) == 0) {
                return false;
            }
        }
    }
    return true;
}

bool folder_is_sidecar_free(const std::string& path) {
    std::error_code failed;
    std::filesystem::path folder =
        std::filesystem::absolute(from_utf8(path), failed).parent_path();
    if (failed) return false;
    const std::string key = to_utf8(folder);
    {
        std::lock_guard lock(g_folders_lock);
        const auto found = g_sidecar_free.find(key);
        if (found != g_sidecar_free.end()) return found->second;
    }
    // Outside the lock: a slow share must not hold up other folders.
    const bool free = holds_no_sidecars(folder);
    std::lock_guard lock(g_folders_lock);
    return g_sidecar_free.emplace(key, free).first->second;
}

}  // namespace

GDALDatasetUniquePtr open_raster(const std::string& path, std::string* error) {
    const bool skip_listing = folder_is_sidecar_free(path);
    if (skip_listing) {
        CPLSetThreadLocalConfigOption("GDAL_DISABLE_READDIR_ON_OPEN",
                                      "EMPTY_DIR");
    }
    CPLErrorReset();
    // VERBOSE_ERROR: without it a missing or unrecognised file fails with
    // no message at all.
    GDALDatasetUniquePtr dataset(GDALDataset::FromHandle(GDALOpenEx(
        path.c_str(),
        GDAL_OF_RASTER | GDAL_OF_READONLY | GDAL_OF_VERBOSE_ERROR, nullptr,
        nullptr, nullptr)));
    if (skip_listing) {
        CPLSetThreadLocalConfigOption("GDAL_DISABLE_READDIR_ON_OPEN", nullptr);
    }
    if (!dataset) {
        if (error != nullptr) {
            *error = last_error("The file could not be opened as an image");
        }
        return nullptr;
    }
    if (dataset->GetRasterCount() < 1) {
        if (error != nullptr) *error = "The file has no raster bands";
        return nullptr;
    }
    return dataset;
}

CrsKey crs_key_of(const OGRSpatialReference& srs) {
    CrsKey key;
    const char* authority = srs.GetAuthorityName(nullptr);
    const char* code = srs.GetAuthorityCode(nullptr);
    if (authority != nullptr && code != nullptr &&
        std::string_view(authority) == "EPSG") {
        key.epsg = std::atoi(code);
        return key;
    }
    // No code of its own: the registry entry it matches, if any does with
    // confidence (70 of 100, the Python app's threshold).
    int count = 0;
    int* confidence = nullptr;
    OGRSpatialReferenceH* matches =
        OSRFindMatches(OGRSpatialReference::ToHandle(
                           const_cast<OGRSpatialReference*>(&srs)),
                       nullptr, &count, &confidence);
    for (int i = 0; matches != nullptr && i < count && !key.epsg; ++i) {
        if (confidence[i] < 70) continue;
        const OGRSpatialReference* match =
            OGRSpatialReference::FromHandle(matches[i]);
        const char* match_authority = match->GetAuthorityName(nullptr);
        const char* match_code = match->GetAuthorityCode(nullptr);
        if (match_authority != nullptr && match_code != nullptr &&
            std::string_view(match_authority) == "EPSG") {
            key.epsg = std::atoi(match_code);
        }
    }
    OSRFreeSRSArray(matches);
    CPLFree(confidence);
    if (key.epsg) return key;

    char* wkt = nullptr;
    if (srs.exportToWkt(&wkt) == OGRERR_NONE && wkt != nullptr) {
        key.wkt = wkt;
    }
    CPLFree(wkt);
    return key;
}

}  // namespace geolabeller::raster
