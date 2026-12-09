# view: the map as a model - the camera, where each image lies, its tiles,
# and the session a window drives (modes, cycles, labelling). No OpenGL and
# no ImGui, so all of it is tested without a window. Find Objects' jobs
# (detection_*) join the imagery (raster) to the network (learn) here.
file(GLOB VIEW_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
add_library(view STATIC ${VIEW_SOURCES})
target_link_libraries(view PUBLIC core raster learn)
