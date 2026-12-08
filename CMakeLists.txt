cmake_minimum_required(VERSION 3.26)

# The dependencies are built release-only (triplets/x64-windows-geolabeller),
# so there is no Debug configuration: RelWithDebInfo is the one to develop in.
set(CMAKE_CONFIGURATION_TYPES "RelWithDebInfo;Release" CACHE STRING "" FORCE)

# The version is the Python app's release this draft matches (its VERSION
# file, checked below): the two installers carry one number.
# packaging/build_msi.ps1 will not package a draft whose number differs.
project(GeoLabeller VERSION 2.11.7 LANGUAGES C CXX)

# The released app, in the Python app's place, or the draft beside it: the
# name it gives itself (core/version.h). packaging/build_msi.ps1 sets it on
# every build, with -TakeOver or without, so a cache never keeps the other.
option(GEOLABELLER_RELEASE
       "Build the released GeoLabeller (no 'C++ draft' in its name)" OFF)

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
endif()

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

# The network Model Review learns on (models/make_resnet18_features.py
# made it), read from <exe folder>/models by learn::default_model_path().
set(GEOLABELLER_MODELS "${CMAKE_SOURCE_DIR}/models/resnet18_features.onnx")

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
endfunction()

# The documents the Help menu opens, in <exe folder>/docs: the C++ app's
# own release notes and How-To (docs/build_howto.py makes the guide from
# pictures of the running program), and the ICD kept with the Python app,
# whose repository sits beside this one (GeoLabeller_global/python): the
# project file the ICD describes is the same for both.
set(GEOLABELLER_PYTHON_DIR "${CMAKE_SOURCE_DIR}/../python" CACHE PATH
    "The Python app's repository, for the ICD the C++ app ships")
# The Python app moves on first; say so when this draft's number is no
# longer its.
if(EXISTS "${GEOLABELLER_PYTHON_DIR}/VERSION")
    file(STRINGS "${GEOLABELLER_PYTHON_DIR}/VERSION" python_version LIMIT_COUNT 1)
    string(STRIP "${python_version}" python_version)
    string(REGEX REPLACE "^v" "" python_version "${python_version}")
    if(NOT python_version STREQUAL PROJECT_VERSION)
        message(WARNING "This draft is ${PROJECT_VERSION}, the Python app "
                "beside it is ${python_version} (${GEOLABELLER_PYTHON_DIR}/"
                "VERSION). Bring the draft up to that release and set "
                "project(GeoLabeller VERSION ...) to match: "
                "packaging/build_msi.ps1 will not package it until then.")
    endif()
endif()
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
