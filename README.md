# GeoLabeller, C++ draft

**Private.** This folder and its branch (`cpp-port`) are not published. The
repository's `origin` is the public GitHub repository of the Python app: do
not push this branch there, and do not merge it into `master`. A local
`pre-push` hook refuses such a push, but a fresh clone does not have the
hook.

The plan is in [PLAN.md](PLAN.md). What is here now is Phase 0: the build,
the four dependencies that carry risk (OpenGL, Dear ImGui, GDAL, PROJ)
proven to work together, and a window that opens a GeoTIFF and shows its
header and a small picture of it. It labels nothing yet. The released app
is still the Python one.

## What you need

| Tool | Version here | Notes |
|---|---|---|
| Visual Studio Build Tools | 2026 (MSVC 14.51) | "Desktop development with C++" |
| CMake | 4.4.3 | 3.26 or later |
| vcpkg | commit `a06f181f` | at `C:\vcpkg` on this machine |

vcpkg is a plain git clone:

```powershell
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
setx VCPKG_ROOT C:\vcpkg
```

`VCPKG_ROOT` must be set in the shell that runs CMake. The versions of every
dependency are pinned by `builtin-baseline` in [vcpkg.json](vcpkg.json), not
by which vcpkg commit is checked out.

## Build

From this folder:

```powershell
cmake --preset windows          # first time: builds the dependencies
cmake --build --preset dev      # RelWithDebInfo
ctest --preset dev
```

The first configure compiles every dependency from source, GDAL and PROJ
included: about six minutes on the development machine, once. The results
are cached by vcpkg and later configures take seconds. The project itself
builds in about 13 seconds.

Editing the triplet file rebuilds every dependency, not only the one the
edit is about.

Everything lands in `out/build/bin/RelWithDebInfo/`:

- `GeoLabeller.exe` (24 MB: GDAL, PROJ, the TIFF codecs, ImGui and GLFW
  are linked in; there are no DLLs of ours)
- `geolabeller_tests.exe`
- `share/proj/proj.db` and `share/gdal/`: data PROJ and GDAL load at run
  time. They must sit beside the executable.

`cmake --build --preset release` builds the optimised one.

There is no Debug build. The dependencies are built release-only (half the
build time and disk), and MSVC cannot link debug code against release
libraries. RelWithDebInfo has full debug information and steps well in the
debugger.

## Run

```powershell
out\build\bin\RelWithDebInfo\GeoLabeller.exe                  # the window
out\build\bin\RelWithDebInfo\GeoLabeller.exe image.tif        # opened on an image
out\build\bin\RelWithDebInfo\GeoLabeller.exe --probe image.tif
out\build\bin\RelWithDebInfo\GeoLabeller.exe image.tif --screenshot shot.png
out\build\bin\RelWithDebInfo\GeoLabeller.exe --version
out\build\bin\RelWithDebInfo\GeoLabeller.exe --about --screenshot about.png
```

- `--probe` prints the image's header as JSON (size, bands, pixel type,
  compression, overviews, transform, coordinate system, the corners in
  lon/lat) and the list of formats this GDAL was built with. It is how the
  C++ reading is compared with rasterio's on the same file.
- `--screenshot` draws a few frames, saves the window as a PNG and exits. It
  reads and writes none of the user's settings. It is how drawing is checked
  without a person at the screen.
- `--about` starts with Help > About open, so a screenshot can show the
  versions of GDAL, PROJ, ImGui, GLFW and the machine's OpenGL.

The window's panel layout is remembered in
`%LOCALAPPDATA%\GeoLabellerCpp\layout.ini`. Set `GEOLABELLER_SETTINGS_DIR`
to keep it somewhere else. The Python app's settings are never touched.

## Layout

```
cpp/
  CMakeLists.txt, CMakePresets.json
  vcpkg.json                    the dependencies
  triplets/                     how they are built (see below)
  src/
    core/                       no OpenGL, no ImGui, no GDAL
    raster/                     the only code that includes GDAL or PROJ
    app/                        the window
  tests/                        Catch2
```

`render/` (the OpenGL drawing of imagery) arrives with Phase 2.

The repository's root `.gitignore` ignores every folder named `tests/` or
`lib/`. [.gitignore](.gitignore) here re-includes `cpp/tests/`; do not name
a source folder `lib`.

## How the dependencies are built

[triplets/x64-windows-geolabeller.cmake](triplets/x64-windows-geolabeller.cmake)
decides three things:

1. **Static libraries, dynamic C runtime.** One executable and no DLLs of our
   own; the installer carries the Microsoft runtime as the Python one does.
2. **Release only.**
3. **GDAL with its optional formats switched off.** vcpkg's GDAL port turns
   every optional raster and vector format on. The triplet turns them back
   off, which leaves nine: GTiff, COG, VRT, MEM, and the vector formats
   GDAL always builds (Shapefile and four GeoJSON kinds). A test (`GDAL is
   built for GeoTIFF and little else`) fails if a bulky format comes back.

GDAL takes libtiff with its compression codecs off, so `vcpkg.json` names
them (`jpeg`, `lzma`, `zip`, `zstd`, `libdeflate`, `lerc`, `webp`). A test
writes and reads a GeoTIFF in each.

## Rules that already hold

- **Paths are UTF-8 strings** everywhere inside the app
  (`core/paths.h`). Never `argv`, never `std::string` from a `wchar_t`
  path by narrowing.
- **SHA-256 only.** Users run FIPS-enabled machines; MD5 and SHA-1 are out.
- **GDAL and PROJ stay inside `raster/`.** Nothing else includes their
  headers, so the choice can be revisited without touching the app.
- **Settings go through `settings_dir()`**, so a test never reads or writes
  the user's own.
