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
target_link_libraries(core
    PUBLIC nlohmann_json::nlohmann_json
    PRIVATE PROJ::proj pugixml::pugixml)
if(WIN32)
    # The command line and opening a document (shell32), the registry the
    # Python app's settings are read from (advapi32).
    target_link_libraries(core PRIVATE shell32 advapi32)
endif()
