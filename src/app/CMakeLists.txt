# app: the window. Everything but main.cpp is a library, so the tests can
# drive the same code without the executable.
file(GLOB APP_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
list(FILTER APP_SOURCES EXCLUDE REGEX "/main[.]cpp$")
add_library(applib STATIC ${APP_SOURCES})
target_include_directories(applib PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(applib PUBLIC
    core raster view render
    glfw glad::glad imgui::imgui nfd::nfd nlohmann_json::nlohmann_json)

add_executable(geolabeller WIN32 main.cpp)
set_target_properties(geolabeller PROPERTIES OUTPUT_NAME "GeoLabeller")
target_link_libraries(geolabeller PRIVATE applib)
# A windowed program (no console window), entered through main() all the same.
target_link_options(geolabeller PRIVATE /ENTRY:mainCRTStartup)
geolabeller_runtime_data(geolabeller)
geolabeller_documents(geolabeller)
