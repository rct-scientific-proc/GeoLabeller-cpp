add_executable(geolabeller_tests
    test_core.cpp
    test_raster.cpp)
target_link_libraries(geolabeller_tests PRIVATE
    core raster GDAL::GDAL Catch2::Catch2WithMain)
geolabeller_runtime_data(geolabeller_tests)

include(Catch)
catch_discover_tests(geolabeller_tests)
