# core: no OpenGL, no ImGui, no GDAL. The project model will live here.
add_library(core STATIC
    paths.cpp paths.h
    sha256.cpp sha256.h
    version.cpp version.h)
target_include_directories(core PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_include_directories(core PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_compile_definitions(core PRIVATE GEOLABELLER_VERSION="${PROJECT_VERSION}")
target_link_libraries(core PRIVATE shell32)
