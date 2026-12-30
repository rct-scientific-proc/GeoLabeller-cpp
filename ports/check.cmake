# nativefiledialog-extended in this folder is vcpkg's own port with one line
# added (see README.md). When the manifest's baseline is moved on, vcpkg's
# port may change and this copy would stay behind, on Linux only and without
# a word.
# So every configure, on Windows too, compares the two: the portfile must be
# the one vcpkg has at the baseline, and the manifest must be vcpkg's but
# for the one line. gdal is here only for being newer than vcpkg's: once
# vcpkg's is as new, the configure stops until ours is deleted. Where git or
# the baseline cannot be asked, nothing is checked.
function(geolabeller_check_overlay_port)
    if(NOT CMAKE_TOOLCHAIN_FILE MATCHES "scripts/buildsystems/vcpkg\\.cmake$")
        return()
    endif()
    find_package(Git QUIET)
    if(NOT Git_FOUND)
        return()
    endif()
    set(name nativefiledialog-extended)
    cmake_path(GET CMAKE_TOOLCHAIN_FILE PARENT_PATH root)
    cmake_path(GET root PARENT_PATH root)
    cmake_path(GET root PARENT_PATH root)
    file(READ "${CMAKE_SOURCE_DIR}/vcpkg.json" top)
    string(JSON baseline GET "${top}" builtin-baseline)

    set(ours "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/gdal")
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${root}" show "${baseline}:ports/gdal/vcpkg.json"
        OUTPUT_VARIABLE their_manifest RESULT_VARIABLE no_manifest ERROR_QUIET)
    if(EXISTS "${ours}/vcpkg.json" AND NOT no_manifest)
        file(READ "${ours}/vcpkg.json" our_manifest)
        string(JSON our_version GET "${our_manifest}" version-semver)
        string(JSON their_version GET "${their_manifest}" version-semver)
        if(their_version VERSION_GREATER_EQUAL our_version)
            message(FATAL_ERROR "vcpkg has GDAL ${their_version} at builtin-baseline: "
                    "delete ${ours} (${our_version}), it is not needed any more (ports/README.md).")
        endif()
    endif()

    # vcpkg builds a port as it was at the baseline, whatever its folder
    # holds today: that is the one to compare with.
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${root}" show "${baseline}:ports/${name}/portfile.cmake"
        OUTPUT_VARIABLE their_portfile RESULT_VARIABLE no_portfile ERROR_QUIET)
    execute_process(
        COMMAND "${GIT_EXECUTABLE}" -C "${root}" show "${baseline}:ports/${name}/vcpkg.json"
        OUTPUT_VARIABLE their_manifest RESULT_VARIABLE no_manifest ERROR_QUIET)
    if(no_portfile OR no_manifest)
        return()
    endif()

    set(ours "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/${name}")
    string(CONCAT how
        "Take vcpkg's ports/${name} as it is at builtin-baseline for ${ours}, "
        "and give the dbus dependency in its vcpkg.json "
        "\"default-features\": false again (ports/README.md).")

    # Line ends aside: a Windows checkout has its own.
    file(READ "${ours}/portfile.cmake" our_portfile)
    string(REPLACE "\r\n" "\n" their_portfile "${their_portfile}")
    string(REPLACE "\r\n" "\n" our_portfile "${our_portfile}")
    if(NOT "${their_portfile}" STREQUAL "${our_portfile}")
        message(FATAL_ERROR "ports/${name}/portfile.cmake is not vcpkg's any more. ${how}")
    endif()

    file(READ "${ours}/vcpkg.json" our_manifest)
    string(JSON count LENGTH "${their_manifest}" dependencies)
    math(EXPR last "${count} - 1")
    set(changed FALSE)
    foreach(index RANGE ${last})
        string(JSON kind TYPE "${their_manifest}" dependencies ${index})
        if(kind STREQUAL "OBJECT")
            string(JSON dependency GET "${their_manifest}" dependencies ${index} name)
            if(dependency STREQUAL "dbus")
                string(JSON their_manifest SET "${their_manifest}"
                       dependencies ${index} default-features false)
                set(changed TRUE)
            endif()
        endif()
    endforeach()
    string(JSON same EQUAL "${their_manifest}" "${our_manifest}")
    if(NOT changed OR NOT same)
        message(FATAL_ERROR "ports/${name}/vcpkg.json is not vcpkg's (but for the dbus line) any more. ${how}")
    endif()
endfunction()

geolabeller_check_overlay_port()
