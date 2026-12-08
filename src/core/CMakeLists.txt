# core: the project model, its file, and everything that is logic and not
# pixels or pictures. No OpenGL, no ImGui, no GDAL. PROJ is used for
# coordinate transforms and distances on the ellipsoid.
#
# Sources are globbed, so adding a file needs no edit here.
file(GLOB CORE_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
add_library(core STATIC ${CORE_SOURCES})
target_include_directories(core PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_include_directories(core PRIVATE "${PICOSHA2_INCLUDE_DIR}")
target_compile_definitions(core PRIVATE GEOLABELLER_VERSION="${PROJECT_VERSION}")
# On version.cpp alone: switching between the draft and the release
# rebuilds one file, not the library.
if(GEOLABELLER_RELEASE)
    set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/version.cpp"
                                PROPERTIES COMPILE_DEFINITIONS GEOLABELLER_RELEASE)
endif()
target_link_libraries(core
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE PROJ::proj pugixml::pugixml shell32 advapi32)
