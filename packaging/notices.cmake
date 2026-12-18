# The notices of the libraries linked into the executable, gathered from
# what vcpkg installed: each port leaves its licence text in
# share/<port>/copyright and what it is in share/<port>/vcpkg.spdx.json.
#
#     geolabeller_notices(<share folder> <extras folder> <output folder>)
#
# writes <output folder>/<port>.txt for every port that ships in the
# application, and <output folder>/THIRD-PARTY-NOTICES.txt listing them.
# A new dependency is picked up by itself; one that is only a build or
# test tool is named in NOT_SHIPPED below.

function(geolabeller_notices share_dir extras_dir out_dir)
    # Built with, not shipped: the test framework.
    set(NOT_SHIPPED catch2)

    file(GLOB copyrights "${share_dir}/*/copyright")
    list(SORT copyrights CASE INSENSITIVE)
    file(MAKE_DIRECTORY "${out_dir}")
    set(index
"GeoLabeller Slim - third-party notices

GeoLabeller Slim itself is free software under the GNU General Public
License, version 3 or later: Help > About > License... shows it, and its
source code is at https://github.com/rct-scientific-proc/GeoLabeller-cpp

It is built from the libraries below. Each is used under its own licence,
whose text is in the file named beside it, in this folder. Where a library
comes from - its source code too - is the address under it; the version
built from is the one named.

")
    foreach(copyright IN LISTS copyrights)
        get_filename_component(port_dir "${copyright}" DIRECTORY)
        get_filename_component(port "${port_dir}" NAME)
        if(port IN_LIST NOT_SHIPPED)
            continue()
        endif()
        set(version "")
        set(homepage "")
        set(spdx "${port_dir}/vcpkg.spdx.json")
        if(EXISTS "${spdx}")
            file(READ "${spdx}" described)
            string(JSON version ERROR_VARIABLE ignored
                   GET "${described}" packages 0 versionInfo)
            string(JSON homepage ERROR_VARIABLE ignored
                   GET "${described}" packages 0 homepage)
            # "3.12.4#4": the port's own revision is not the library's.
            string(REGEX REPLACE "#.*$" "" version "${version}")
            if(version MATCHES "NOTFOUND")
                set(version "")
            endif()
            if(homepage MATCHES "NOTFOUND" OR homepage STREQUAL "NOASSERTION")
                set(homepage "")
            endif()
        endif()
        configure_file("${copyright}" "${out_dir}/${port}.txt" COPYONLY)
        string(APPEND index "  ${port}")
        if(version)
            string(APPEND index " ${version}")
        endif()
        string(APPEND index "\n      ${port}.txt\n")
        if(homepage)
            string(APPEND index "      ${homepage}\n")
        endif()
    endforeach()
    # What ships that vcpkg did not build (packaging/notices): each file's
    # first line says what it is, its second where it comes from.
    file(GLOB extras "${extras_dir}/*.txt")
    if(NOT WIN32)
        # What only the Linux package brings (its fonts).
        file(GLOB linux_extras "${extras_dir}/linux/*.txt")
        list(APPEND extras ${linux_extras})
    endif()
    list(SORT extras)
    foreach(extra IN LISTS extras)
        get_filename_component(name "${extra}" NAME)
        file(STRINGS "${extra}" head LIMIT_COUNT 2)
        list(GET head 0 what)
        list(GET head 1 where)
        configure_file("${extra}" "${out_dir}/${name}" COPYONLY)
        string(APPEND index "  ${what}\n      ${name}\n      ${where}\n")
    endforeach()
    if(MSVC)
        # Only the Windows build ships it.
        string(APPEND index
"
The Microsoft Visual C++ runtime (the msvcp140 and vcruntime140 files beside
the program) is Microsoft's, and is redistributed under Microsoft's terms.
")
    endif()
    file(WRITE "${out_dir}/THIRD-PARTY-NOTICES.txt" "${index}")
endfunction()
