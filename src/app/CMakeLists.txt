add_executable(geolabeller WIN32
    main.cpp
    app.cpp app.h
    screenshot.cpp screenshot.h)
set_target_properties(geolabeller PROPERTIES OUTPUT_NAME "GeoLabeller")
target_include_directories(geolabeller PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(geolabeller PRIVATE
    core raster
    glfw glad::glad imgui::imgui nfd::nfd nlohmann_json::nlohmann_json)
# A windowed program (no console window), entered through main() all the same.
target_link_options(geolabeller PRIVATE /ENTRY:mainCRTStartup)
geolabeller_runtime_data(geolabeller)
