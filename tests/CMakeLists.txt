file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp"
     "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
add_executable(geolabeller_tests ${TEST_SOURCES})
target_link_libraries(geolabeller_tests PRIVATE
    core raster view learn GDAL::GDAL Catch2::Catch2WithMain
    # The HDF5 export's tests read the files back on their own
    # (h5_describe.cpp), not through the code under test.
    ${GEOLABELLER_HDF5} unofficial::h5py-lzf::h5py-lzf)
# Where the expected results written by the Python app live
# (tests/oracle/*.py make them; they are committed, so a test run needs no
# Python).
target_compile_definitions(geolabeller_tests PRIVATE
    GEOLABELLER_FIXTURES="${CMAKE_CURRENT_SOURCE_DIR}/fixtures")
geolabeller_runtime_data(geolabeller_tests)

include(Catch)
catch_discover_tests(geolabeller_tests)
