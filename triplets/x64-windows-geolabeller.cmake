# GeoLabeller's dependencies: static libraries, the DLL C runtime, 64-bit.
# One executable, plus the PROJ and GDAL data folders, is all that ships.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE static)

# Release libraries only: it halves the dependency build (GDAL and PROJ are
# the long ones). The app is therefore built as RelWithDebInfo or Release,
# never Debug - a Debug app cannot link release C++ libraries.
set(VCPKG_BUILD_TYPE release)

# GDAL for GeoTIFF only (Ryan, 2026-12-07: "GDAL with geotiff support").
# The port switches every optional driver on; these come after its own
# options on the command line, so they win. What is left is GDAL's
# mandatory set: GTiff, COG, VRT, MEM, and the vector formats it always
# builds (Shapefile and the GeoJSON family). The network model (GNM) is
# unused and goes too. tests/test_raster.cpp checks the result.
if(PORT STREQUAL "gdal")
    set(VCPKG_CMAKE_CONFIGURE_OPTIONS
        -DGDAL_BUILD_OPTIONAL_DRIVERS=OFF
        -DOGR_BUILD_OPTIONAL_DRIVERS=OFF
        -DENABLE_GNM=OFF)
endif()
