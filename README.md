# GeoLabeller Slim, the C++ GeoLabeller

**Private.** This repository is private (`rct-scientific-proc/GeoLabeller-cpp`
on GitHub). The Python app is a separate, public repository: never copy
this code into it or push it there.

It is kept beside the Python app's repository, which it uses as the
reference its tests are made from and whose ICD it ships:

```
GeoLabeller_global/
  python/     the Python app (public: rct-scientific-proc/GeoLabeller)
  cpp/        this repository
```

Until 2026-12-08 this code lived in a `cpp/` folder on a local branch
(`cpp-port`) of the Python repository; its history came across whole.

It is released as **GeoLabeller Slim**, beside the Python app
("GeoLabeller"): both installers go on every release page of the public
repository, under one version number (Ryan, 2026-12-08). It reads and
writes the same project files as the Python app (format 5.3) and is
installed as a program of its own, so the two can be used side by side.

The plans are in [PLAN.md](PLAN.md) and
[PLAN-SNIPPETS-AND-REVIEW.md](PLAN-SNIPPETS-AND-REVIEW.md); what it does and
does not do is in [docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md) (the app
shows it under Help > Release Notes). The list for running it beside the
Python app is [docs/SIGNOFF.md](docs/SIGNOFF.md). In short: projects, the
map and layer tree, labelling, the cycle modes, the project tools and the
exchange formats; the Snippet Editor, the Snippet Panel and Suggest
Confidence Ratings; Model Review with its learning; and the HDF5 export.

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

- `GeoLabeller.exe` (GDAL, PROJ, the TIFF codecs, ONNX Runtime, ImGui and
  GLFW are linked in; there are no DLLs of ours)
- `geolabeller_tests.exe`
- `share/proj/proj.db` and `share/gdal/`: data PROJ and GDAL load at run
  time, beside the executable. (This PROJ also carries its database inside
  the library, so a copy without the folder still finds it; the folder is
  the place the app points both libraries at.)
- `docs/`: its release notes and How-To, and the ICD of
  the Python app (the project file it describes is the same for both)
- `licenses/`: the notices of the libraries linked in (About > Third-Party
  Notices shows them), and of the network's weights
- `models/resnet18_trunk.onnx`: the network Model Review and Find Objects
  work on (see Layout)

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
  A picture is of the main window alone: every menu and window is kept
  inside it. `--viewports` lets windows go outside it as in a normal run
  (ImGui's viewports: the Snippet Editor and Model Review are windows of
  their own), to check that way of drawing; the picture is still of the
  main window.
- `--about` starts with Help > About open, so a screenshot can show the
  versions of GDAL, PROJ, ImGui, GLFW and the machine's OpenGL.
- `--learn-check` loads the network Model Review learns on, runs it on a
  batch of made-up chips and prints, as JSON, the ONNX Runtime version, how
  long the load took and the time a chip. It is how an installed copy is
  shown to be able to learn.
- `--timing`, with `--screenshot` and `--do "step;step"`, writes to stderr
  how long the open took, how long each step took to settle, and what the
  parts of its frames cost in milliseconds. It is how a large project is
  measured ([docs/SIGNOFF.md](docs/SIGNOFF.md) has the figures).

The How-To (`docs/GeoLabeller-HowTo.pdf`) is made by
`..\python\.venv\Scripts\python.exe docs\build_howto.py` from pictures the built
program takes of itself with `--screenshot`: about a minute, on invented
imagery. Rebuild it after a change the guide shows or describes, read the
chapters the change touches (nothing checks the words), and build again so
the new guide is copied beside the program. A picture run that goes wrong
- a file to start from that is not there, a step the program does not
know - exits with an error and leaves no picture.

The window's panel layout is remembered in
`%LOCALAPPDATA%\GeoLabellerCpp\layout.ini`. Set `GEOLABELLER_SETTINGS_DIR`
to keep it somewhere else. The Python app's settings are never touched.

## The installer

```powershell
packaging\build_msi.ps1         # out\package\GeoLabeller-Slim-<version>-win64.msi
```

It builds Release, lays the application out in `out\package\stage` as an
install has it (`cmake --install`), and packages that folder with WiX 5
from [packaging/GeoLabeller.wxs](packaging/GeoLabeller.wxs). It installs
nothing and runs nothing. What it makes:

- **A product of its own**, "GeoLabeller Slim": its own upgrade code,
  folder (`GeoLabeller Slim`), registry key and shortcuts, so it installs
  beside the Python app and neither replaces the other. The upgrade code
  is the drafts' own, so an installed draft is upgraded in place. The
  name is also in `src/core/version.h` and `src/app/GeoLabeller.rc.in`.
- **The same pages as the Python app's installer** (welcome, licence,
  who it is for, where, shortcuts). The licence is `LICENSE.txt`, made
  into RTF; `-LicenseRtf <file>` gives another.
- **The Visual C++ runtime beside the executable** (`msvcp140*.dll`,
  `vcruntime140*.dll`), so the machine need not have Microsoft's
  redistributable, and an install for one user needs no administrator.
- **The notices of every library linked in**, in `licenses\`, gathered
  from what vcpkg installed ([packaging/notices.cmake](packaging/notices.cmake)).
  A new dependency is picked up by itself.

The version is the one in `project(GeoLabeller VERSION ...)`, and it is the
Python app's: it is numbered as the Python release it matches
(`..\python\VERSION`), so the two installers carry one number. CMake warns
when they differ, and `build_msi.ps1` stops (`-AllowVersionMismatch`
packages a build that has not caught up yet, saying so).

The release workflow ([.github/workflows/release.yml](.github/workflows/release.yml),
run by hand) builds the same installer on GitHub and, with `publish`,
attaches it to the public repository's release of that version.

## Layout

```
GeoLabeller-cpp/
  CMakeLists.txt, CMakePresets.json
  vcpkg.json                    the dependencies
  triplets/                     how they are built (see below)
  src/
    core/                       no OpenGL, no ImGui, no GDAL
    raster/                     the only code that includes GDAL or PROJ
    learn/                      the only code that includes ONNX Runtime
    view/                       the camera, the layers, the session: no drawing
    render/                     the OpenGL drawing of imagery
    app/                        the window (Dear ImGui)
  tests/                        Catch2; tests/oracle makes fixtures from the Python app
                                (run with ..\python\.venv\Scripts\python.exe)
  models/                       resnet18_trunk.onnx, the network Model Review and Find
                                Objects work on, and make_resnet18_trunk.py, which made
                                it from the Python app's own (weights at half precision)
  docs/                         the release notes, sign-off list and How-To
    build_howto.py              makes the How-To from pictures of the running program
  packaging/                    the installer
```

[.gitignore](.gitignore) keeps imagery (`*.tif`) out, apart from the small
images under `tests/fixtures/` that the display tests read.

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
