# GeoLabeller's dependencies on Linux: static libraries, 64-bit, as
# x64-windows-geolabeller is on Windows. One executable, plus the PROJ and
# GDAL data folders, is all that is built from them.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_CMAKE_SYSTEM_NAME Linux)

# Release libraries only: it halves the dependency build (GDAL and PROJ are
# the long ones). The app is therefore built as RelWithDebInfo or Release.
set(VCPKG_BUILD_TYPE release)

# GDAL for GeoTIFF only, exactly as on Windows (see the Windows triplet):
# GTiff, COG, VRT, MEM and the vector formats GDAL always builds.
# tests/test_raster.cpp checks the result.
if(PORT STREQUAL "gdal")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS
        -DGDAL_BUILD_OPTIONAL_DRIVERS=OFF
        -DOGR_BUILD_OPTIONAL_DRIVERS=OFF
        -DENABLE_GNM=OFF)
endif()
