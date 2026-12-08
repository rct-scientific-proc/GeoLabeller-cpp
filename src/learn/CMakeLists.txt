# learn: everything that touches ONNX Runtime. Nothing outside this library
# includes an ONNX Runtime header, so it can be replaced here alone.
file(GLOB LEARN_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
add_library(learn STATIC ${LEARN_SOURCES})
target_link_libraries(learn PUBLIC core PRIVATE onnxruntime::onnxruntime)
