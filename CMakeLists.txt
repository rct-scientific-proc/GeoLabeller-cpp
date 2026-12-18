cmake_minimum_required(VERSION 3.26)

# The dependencies are built release-only (triplets/x64-windows-geolabeller,
# and x64-linux-geolabeller on Linux), so there is no Debug configuration:
# RelWithDebInfo is the one to develop in.
set(CMAKE_CONFIGURATION_TYPES "RelWithDebInfo;Release" CACHE STRING "" FORCE)

# GeoLabeller Slim's own version. Until 3.0.3 it was the number of the
# Python release it matched, and both installers went on one release page;
# from 3.0.4 Slim is released from its own repository, when it is ready.
# docs/RELEASE_NOTES.md must name it (a test, and the release workflow).
project(GeoLabeller VERSION 3.0.4 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Every executable in one folder, so the PROJ and GDAL data copied beside
# the app serves the tests too.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(MSVC)
    add_compile_options(/W4 /permissive- /utf-8 /MP)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS
                            UNICODE _UNICODE)
    # Leave out library code nothing calls (much of GDAL), in the
    # development build as well: CMake's RelWithDebInfo default keeps it
    # all and links incrementally, which more than doubles the executable.
    add_link_options(/OPT:REF /OPT:ICF /INCREMENTAL:NO)
else()
    # GCC and Clang (Linux). The same thinning of library code nothing
    # calls: each function in a section of its own, the unused ones dropped
    # when the executable is linked.
    add_compile_options(-Wall -ffunction-sections -fdata-sections)
    add_link_options(-Wl,--gc-sections)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
        # Two false alarms of GCC before 15 (the image the Linux package is
        # built in has GCC 14). "Possibly dangling reference" wherever a
        # function that returns a reference is handed a temporary string:
        # here such functions return their own argument, or a fixture that
        # is kept. And a std::string made from a literal "reading past" it,
        # seen when linking with optimisation across files. GCC 15 gives
        # neither, and still warns of real ones.
        add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-Wno-dangling-reference>
                            -Wno-stringop-overread)
        add_link_options(-Wno-stringop-overread)
    endif()
    # The C++ runtime inside the executable. A machine then needs a C
    # library no older than the one built against (glibc is the minimum a
    # package states), and not this compiler's libstdc++ as well. Where the
    # static runtime is not installed (libstdc++-static on Fedora and RHEL)
    # the build goes on without, and the package's README says what the
    # machine must have.
    include(CheckCXXSourceCompiles)
    set(CMAKE_REQUIRED_LINK_OPTIONS -static-libstdc++ -static-libgcc)
    check_cxx_source_compiles(
        "#include <string>\nint main(int n, char**) { return std::string(n, 'a').size() == 1 ? 0 : 1; }"
        GEOLABELLER_STATIC_RUNTIME)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    if(GEOLABELLER_STATIC_RUNTIME)
        add_link_options(-static-libstdc++ -static-libgcc)
    else()
        message(STATUS "No static C++ runtime here: the program will use the machine's libstdc++")
    endif()
    # The configuration that is packaged, optimised across source files
    # (link-time optimisation) as well as within them.
    include(CheckIPOSupported)
    check_ipo_supported(RESULT GEOLABELLER_LTO OUTPUT GEOLABELLER_LTO_WHY)
    if(GEOLABELLER_LTO)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    else()
        message(STATUS "No link-time optimisation: ${GEOLABELLER_LTO_WHY}")
    endif()
endif()

# ports/ holds one of vcpkg's ports with a line of our own (Linux): it is
# compared with vcpkg's at every configure, so it cannot fall behind.
include(ports/check.cmake)

find_package(glfw3 CONFIG REQUIRED)
find_package(glad CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(GDAL CONFIG REQUIRED)
find_package(PROJ CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(pugixml CONFIG REQUIRED)
find_package(nfd CONFIG REQUIRED)
find_package(Catch2 3 CONFIG REQUIRED)
find_package(Stb REQUIRED)
find_package(onnxruntime CONFIG REQUIRED)
# The HDF5 export (raster/h5_*): HDF5 with zlib for "gzip", and h5py's own
# LZF filter, so "lzf" is written exactly as h5py writes it (filter 32000).
find_package(hdf5 CONFIG REQUIRED)
find_package(unofficial-h5py-lzf CONFIG REQUIRED)
if(TARGET hdf5::hdf5-static)
    set(GEOLABELLER_HDF5 hdf5::hdf5-static)
else()
    set(GEOLABELLER_HDF5 hdf5::hdf5-shared)
endif()
find_path(PICOSHA2_INCLUDE_DIR "picosha2.h" REQUIRED)

# The network Model Review and Find Objects work on (models/
# make_resnet18_trunk.py made it), read from <exe folder>/models by
# learn::default_model_path().
set(GEOLABELLER_MODELS "${CMAKE_SOURCE_DIR}/models/resnet18_trunk.onnx")

# The window's font off Windows, where no one font is on every desktop:
# DejaVu Sans, read from <exe folder>/fonts (app/app.cpp). Windows has
# Segoe UI.
if(NOT WIN32)
    set(GEOLABELLER_FONTS "${CMAKE_SOURCE_DIR}/packaging/fonts/DejaVuSans.ttf"
                          "${CMAKE_SOURCE_DIR}/packaging/fonts/DejaVuSans-Bold.ttf")
endif()

# PROJ needs proj.db and GDAL its data files at run time. They are copied
# to <exe folder>/share, where raster::init_beside_executable() looks.
set(GEOLABELLER_SHARE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share")
function(geolabeller_runtime_data target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${GEOLABELLER_SHARE}/proj" "$<TARGET_FILE_DIR:${target}>/share/proj"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${GEOLABELLER_SHARE}/gdal" "$<TARGET_FILE_DIR:${target}>/share/gdal"
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target}>/models"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${GEOLABELLER_MODELS} "$<TARGET_FILE_DIR:${target}>/models"
        VERBATIM)
    if(GEOLABELLER_FONTS)
        add_custom_command(TARGET ${target} POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                    "$<TARGET_FILE_DIR:${target}>/fonts"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    ${GEOLABELLER_FONTS} "$<TARGET_FILE_DIR:${target}>/fonts"
            VERBATIM)
    endif()
endfunction()

# The documents the Help menu opens, in <exe folder>/docs: the C++ app's
# own release notes and How-To (docs/build_howto.py makes the guide from
# pictures of the running program), and the ICD kept with the Python app,
# whose repository sits beside this one (GeoLabeller_global/python, a clone
# of https://github.com/rct-scientific-proc/GeoLabeller): the project file
# the ICD describes is the same for both.
set(GEOLABELLER_PYTHON_DIR "${CMAKE_SOURCE_DIR}/../python" CACHE PATH
    "The Python app's repository, for the ICD the C++ app ships")
# The program's own licence travels with the documents: About > License...
# reads it from docs/ beside the executable.
set(GEOLABELLER_DOCUMENTS "${CMAKE_SOURCE_DIR}/docs/RELEASE_NOTES.md"
                          "${CMAKE_SOURCE_DIR}/LICENSE.txt")
foreach(name GeoLabeller-HowTo.pdf GeoLabeller-ICD.pdf)
    set(document "${CMAKE_SOURCE_DIR}/docs/${name}")
    if(NOT EXISTS "${document}")
        set(document "${GEOLABELLER_PYTHON_DIR}/docs/${name}")
    endif()
    if(EXISTS "${document}")
        list(APPEND GEOLABELLER_DOCUMENTS "${document}")
    else()
        # Left out without a word, the ICD went missing from the app and
        # its installer whenever the Python repository was not beside this.
        message(WARNING "${name} not found in docs/ or in "
                "${GEOLABELLER_PYTHON_DIR}/docs: Help will not have it. "
                "Set GEOLABELLER_PYTHON_DIR to the Python app's repository.")
    endif()
endforeach()
# Copied beside the executable by a target of their own that the program
# waits for, on every build of it: a guide rebuilt since the program was
# last linked is still the one Help > How-To opens. (The install takes the
# documents from where they are kept, not from this copy.)
function(geolabeller_documents target)
    add_custom_target(${target}_documents
        COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${target}>/docs"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${GEOLABELLER_DOCUMENTS} "$<TARGET_FILE_DIR:${target}>/docs"
        VERBATIM)
    add_dependencies(${target} ${target}_documents)
endfunction()

# The notices of the libraries linked in, in <exe folder>/licenses: gathered
# when the build is configured (packaging/notices.cmake), copied beside the
# executable when it is built.
include("${CMAKE_SOURCE_DIR}/packaging/notices.cmake")
set(GEOLABELLER_NOTICES "${CMAKE_BINARY_DIR}/licenses")
geolabeller_notices("${GEOLABELLER_SHARE}" "${CMAKE_SOURCE_DIR}/packaging/notices"
                    "${GEOLABELLER_NOTICES}")
function(geolabeller_licenses target)
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
                "${GEOLABELLER_NOTICES}" "$<TARGET_FILE_DIR:${target}>/licenses"
        VERBATIM)
endfunction()

add_subdirectory(src/core)
add_subdirectory(src/raster)
add_subdirectory(src/learn)
add_subdirectory(src/view)
add_subdirectory(src/render)
add_subdirectory(src/app)

enable_testing()
add_subdirectory(tests)
