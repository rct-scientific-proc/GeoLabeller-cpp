# raster: everything that touches GDAL. Nothing outside this library
# includes a GDAL header, so GDAL can be replaced here alone.
file(GLOB RASTER_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
add_library(raster STATIC ${RASTER_SOURCES})
target_link_libraries(raster PUBLIC core PRIVATE GDAL::GDAL PROJ::proj)
