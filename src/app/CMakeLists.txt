# app: the window. Everything but main.cpp is a library, so the tests can
# drive the same code without the executable.
file(GLOB APP_SOURCES CONFIGURE_DEPENDS
     "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/*.h")
list(FILTER APP_SOURCES EXCLUDE REGEX "/main[.]cpp$")
add_library(applib STATIC ${APP_SOURCES})
target_include_directories(applib PRIVATE "${Stb_INCLUDE_DIR}")
target_link_libraries(applib PUBLIC
    core raster view render learn
    glfw glad::glad imgui::imgui nfd::nfd nlohmann_json::nlohmann_json)

if(WIN32)
    # The icon and the file's version, as Windows shows them.
    set(GEOLABELLER_ICON "${CMAKE_SOURCE_DIR}/packaging/geolabel_icon.ico")
    configure_file("${CMAKE_CURRENT_SOURCE_DIR}/GeoLabeller.rc.in"
                   "${CMAKE_CURRENT_BINARY_DIR}/GeoLabeller.rc" @ONLY)
    add_executable(geolabeller WIN32 main.cpp
                   "${CMAKE_CURRENT_BINARY_DIR}/GeoLabeller.rc")
    # A windowed program (no console window), entered through main() all
    # the same.
    target_link_options(geolabeller PRIVATE /ENTRY:mainCRTStartup)
else()
    add_executable(geolabeller main.cpp)
endif()
set_target_properties(geolabeller PROPERTIES OUTPUT_NAME "GeoLabeller")
target_link_libraries(geolabeller PRIVATE applib learn)
geolabeller_runtime_data(geolabeller)
geolabeller_documents(geolabeller)
geolabeller_licenses(geolabeller)

# What an installed copy is: the executable and, beside it, the data PROJ
# and GDAL read, the documents the Help menu opens and the notices.
# `cmake --install out/build --config Release --prefix <folder>` lays it
# out; packaging/build_msi.ps1 makes the installer from that folder.
install(TARGETS geolabeller RUNTIME DESTINATION ".")
# The network Model Review learns on.
install(FILES ${GEOLABELLER_MODELS} DESTINATION "models")
# The window's font, off Windows.
if(GEOLABELLER_FONTS)
    install(FILES ${GEOLABELLER_FONTS} DESTINATION "fonts")
endif()
# The Visual C++ runtime the executable is linked against (msvcp140*.dll,
# vcruntime140*.dll), beside it: the machine need not have Microsoft's
# redistributable of this compiler's year, and an install for one user
# needs no administrator to get it. The C runtime proper (the
# api-ms-win-crt-* names) is part of Windows 10 and later.
if(MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
    set(CMAKE_INSTALL_UCRT_LIBRARIES FALSE)
    include(InstallRequiredSystemLibraries)
    set(GEOLABELLER_RUNTIME_LIBS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS})
    # Not ones a plain C++ program loads: the Concurrency Runtime and C++/CX.
    list(FILTER GEOLABELLER_RUNTIME_LIBS EXCLUDE REGEX "(concrt|vccorlib)[0-9]*[.]dll$")
    if(GEOLABELLER_RUNTIME_LIBS)
        install(PROGRAMS ${GEOLABELLER_RUNTIME_LIBS} DESTINATION ".")
    else()
        message(WARNING
            "The Visual C++ runtime DLLs were not found (the compiler's Redist "
            "folder): an installed copy will need Microsoft's redistributable.")
    endif()
endif()
# Of what vcpkg leaves in share/proj and share/gdal, only the data read at
# run time: not the CMake files for building against the libraries, the
# port's own records, or GDAL's logos and page templates. The licence
# texts are in licenses/.
install(DIRECTORY "${GEOLABELLER_SHARE}/proj" "${GEOLABELLER_SHARE}/gdal"
        DESTINATION "share"
        PATTERN "*.cmake" EXCLUDE
        PATTERN "*.cmake.in" EXCLUDE
        PATTERN "*.props.in" EXCLUDE
        PATTERN "vcpkg*" EXCLUDE
        PATTERN "usage" EXCLUDE
        PATTERN "copyright" EXCLUDE
        PATTERN "LICENSE.TXT" EXCLUDE
        PATTERN "*.svg" EXCLUDE
        PATTERN "*.png" EXCLUDE
        PATTERN "*.html" EXCLUDE
        PATTERN "*.mapml" EXCLUDE
        PATTERN "packages" EXCLUDE
        PATTERN "thirdparty" EXCLUDE
        PATTERN "3.20" EXCLUDE)
install(FILES ${GEOLABELLER_DOCUMENTS} DESTINATION "docs")
install(DIRECTORY "${GEOLABELLER_NOTICES}/" DESTINATION "licenses")
