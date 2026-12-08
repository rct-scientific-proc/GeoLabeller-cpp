# raster: everything that touches GDAL or PROJ. Nothing outside this
# library includes a GDAL header, so GDAL can be replaced here alone.
add_library(raster STATIC
    gdal_env.cpp gdal_env.h
    image_header.cpp image_header.h
    open_dataset.cpp open_dataset.h
    preview.cpp preview.h)
target_link_libraries(raster PUBLIC core PRIVATE GDAL::GDAL PROJ::proj)
