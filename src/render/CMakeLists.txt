# render: OpenGL. The imagery drawn as textured meshes; nothing here knows
# about ImGui or the window.
file(GLOB RENDER_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
add_library(render STATIC ${RENDER_SOURCES})
target_link_libraries(render PUBLIC view PRIVATE glad::glad)
