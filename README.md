# GeoLabeller Slim, the C++ GeoLabeller

GeoLabeller Slim is
[GeoLabeller](https://github.com/rct-scientific-proc/GeoLabeller) written in
C++: a desktop program for viewing georeferenced (and non-georeferenced)
raster imagery and building point-annotation datasets for machine learning.
It does what GeoLabeller, the Python app, does, reading imagery from GeoTIFF
files only. It needs no Python, and its installer is a little over half the
size. It reads and writes the same project files (format 5.3) and is
installed as a program of its own, so the two can be used side by side.

It is free software, under the GNU General Public License, version 3 or
later: see [License](#license).

## Installation

**Windows**: download `GeoLabeller-Slim-X.Y.Z-win64.msi` from the
[latest release](../../releases/latest). It upgrades an existing install in
place. Versions up to 3.0.3 are on the
[release pages of the Python app](https://github.com/rct-scientific-proc/GeoLabeller/releases),
where both installers went until 3.0.4.

The rest of this page is for building it from source.

## This repository

It is kept beside the Python app's repository, which it uses as the
reference its tests are made from and whose ICD it ships:

```
GeoLabeller_global/
  python/     the Python app (rct-scientific-proc/GeoLabeller)
  cpp/        this repository (rct-scientific-proc/GeoLabeller-cpp)
```

It builds without the Python app beside it; Help > ICD then has nothing to
open, and CMake says so.

Until 2026-12-08 this code lived in a `cpp/` folder on a local branch
(`cpp-port`) of the Python repository; its history came across whole.
Until 3.0.3 it was released beside the Python app, both installers on one
release page under one version number. From 3.0.4 it is released here,
under its own version number.

What it does and does not do is in
[docs/RELEASE_NOTES.md](docs/RELEASE_NOTES.md) (the app shows it under
Help > Release Notes), and how to use it in the How-To
([docs/GeoLabeller-HowTo.pdf](docs/GeoLabeller-HowTo.pdf), Help > How-To).
In short: projects, the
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

## Linux (experimental)

The same sources and the same vcpkg manifest build and run on Linux with
GCC. No release has carried a Linux package yet: the release workflow now
builds one beside the MSI (below). The tests whose expected values are
Windows' own are skipped there. Tried on Ubuntu 26.04 under WSL 2 with GCC
15.2, CMake 4.2 and Ninja 1.13, and on AlmaLinux 8 (RHEL 8's level) with
GCC 14, in the container the package is built in. It has also been built
and run on RHEL 8 itself, with a newer GCC than the system's own 8.5, which
has no C++20.

The system packages the trial machine was given (vcpkg builds the libraries
themselves; these are the compiler, the build tools its ports call, and the
X11 and OpenGL headers GLFW needs):

```sh
sudo apt install build-essential ninja-build cmake pkg-config git curl zip unzip tar \
    autoconf automake libtool autoconf-archive libltdl-dev bison flex nasm \
    python3 python3-venv \
    libgl-dev libglu1-mesa-dev libegl-dev libx11-dev libxrandr-dev \
    libxinerama-dev libxcursor-dev libxi-dev libxext-dev libxkbcommon-dev
```

Then, from this folder:

```sh
git clone https://github.com/microsoft/vcpkg ~/vcpkg
~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
export VCPKG_ROOT=~/vcpkg
cmake --preset linux              # first time: builds the dependencies
cmake --build --preset linux-dev  # RelWithDebInfo
out/build-linux/bin/RelWithDebInfo/geolabeller_tests
```

The dependencies take about a quarter of an hour the first time (ONNX
Runtime is half of it). The `linux` preset has vcpkg build one port from
`ports/` instead of its own, so that the file dialogs' D-Bus library comes
without libsystemd and what that needs, none of which the program uses
(`ports/README.md`). Under WSL, keep
the Windows folders out of `PATH` for the configure
(`PATH=/usr/local/bin:/usr/bin:/bin cmake --preset linux`): CMake searches
every `PATH` folder for each library, and the Windows ones are slow to reach.

What is different on Linux:

- Settings are kept in `$XDG_CONFIG_HOME/GeoLabellerCpp`
  (`~/.config/GeoLabellerCpp`). The Python app's settings are not brought
  over at the first start: that reads the Windows registry.
- The file dialogs are the desktop's own, asked for through
  xdg-desktop-portal; Help's documents open with `xdg-open`. Neither has
  been tried by hand yet: the trial ran the tests, the console modes and
  pictures of the window (`--screenshot`).
- The window is lettered in DejaVu Sans, which comes with the program
  (`fonts/` beside it, from `packaging/fonts`), so it reads the same on a
  desktop with other fonts or few.
- A path is one spelling, capitals and all, as the file system has it; on
  Windows two spellings of one file are one image.
- A project made on Windows opens: imagery that lies beside the project
  file as it did there is found without a word (tried with the demo
  project, its paths spelled with either slash). The project file keeps
  the paths it was saved with until it is saved again.
- 608 of the 640 test cases run, and pass. The other 32 are skipped, each
  with its reason (`tests/windows_values.h`): they compare with what the
  Python app gave on Windows, and the values are Windows' own - paths
  spelled its way, its rules for file names and its error sentences, and
  the last digit of results that come from the C maths library. One case
  that runs only off Windows checks relocating against what the Python
  app's functions give on Linux.

### The Linux package

Linux's counterpart of the MSI is one folder that runs where it is
unpacked: nothing is installed, and no administrator is needed.

A Linux program runs where glibc is no older than the one it was built
against, so the package is built on the oldest system it is to serve:
RHEL 8's level, glibc 2.28. Nobody has to build on RHEL 8 for that. The
manylinux_2_28 image is AlmaLinux 8 with GCC 14 in it, and

```sh
packaging/linux/build_in_container.sh
```

runs the whole build inside it with podman: vcpkg at the manifest's
baseline, the Release configuration, the tests, the package. It wants the
Python app's repository beside this one, for the ICD
(`GEOLABELLER_PYTHON_DIR` says where else). The first run builds every
library, about twenty minutes on the trial machine; what it built is kept
in `out/el8` for the next. The archive is left in `out/package`:
`GeoLabeller-Slim-<version>-linux-x86_64.tar.gz`, with a `.sha256` beside
it. The release workflow builds the same archive in the same image and
puts it on the release page beside the MSI.

Tried in a fresh AlmaLinux 8 container and on Ubuntu 26.04, the archive
asks the machine for glibc 2.28 or newer and its own `libdbus`, and for no
other library: the C++ runtime is linked into the program. The folders
its libraries remember are the container's, not anyone's desk.

On the desk's own system, the script the container runs last makes a
package for that system and newer ones:

```sh
cmake --preset linux
cmake --build --preset linux-release
packaging/build_tarball.sh        # out/package/GeoLabeller-Slim-<version>-linux-x86_64.tar.gz
```

The script lays the folder out with the install rules, strips the program,
writes a README into it saying what the machine needs, and packs it with a
`.sha256` beside the archive; the same build gives the same archive, byte
for byte. The folder holds everything the program reads (the model, the
PROJ and GDAL data, the font, the documents, the notices). The C++ runtime
is linked into the program where the compiler has a static one (on Fedora
and RHEL that is the `libstdc++-static` package), so what is left to the
machine is the C library (glibc), dbus, and a desktop with OpenGL 3.3. The
Release configuration is built with link-time optimisation.

`GEOLABELLER_GLIBC_MAX=2.28 packaging/build_tarball.sh` refuses a build
that needs a newer glibc than that: the container build sets it. The ICD
is kept with the Python app: configure with
`-DGEOLABELLER_PYTHON_DIR=<its repository>` when that is not beside this
one, or the script stops for want of it.

Where the time goes decides what a build can do for speed. In Find
Objects about nine tenths of it is inside ONNX Runtime's convolution
kernels, which are written by hand for each processor family and chosen
when the program runs (AVX2, AVX-512). Compiler flags do not reach them,
so the package is built for any 64-bit processor and loses nothing by it.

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
  measured.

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
  who it is for, where, shortcuts). The licence is `LICENSE.txt` (the
  GNU General Public License), made into RTF.
- **The Visual C++ runtime beside the executable** (`msvcp140*.dll`,
  `vcruntime140*.dll`), so the machine need not have Microsoft's
  redistributable, and an install for one user needs no administrator.
- **The notices of every library linked in**, in `licenses\`, gathered
  from what vcpkg installed ([packaging/notices.cmake](packaging/notices.cmake)).
  A new dependency is picked up by itself.

The version is the one in `project(GeoLabeller VERSION ...)`, and it is
Slim's own. `docs/RELEASE_NOTES.md` must name it, newest first: a test
fails otherwise, since Help > Release Notes opens on the running version.

## Releasing

Set the version in `CMakeLists.txt`, add its section at the top of
`docs/RELEASE_NOTES.md`, rebuild the How-To, commit, and push a tag
`vX.Y.Z`. The release workflow
([.github/workflows/release.yml](.github/workflows/release.yml)) then
builds, tests and packages on GitHub, on Windows and in a RHEL 8-level
Linux container side by side, and publishes the installer and the Linux
archive, each with its `.sha256`, on this repository's release page, with
where the source is: both or neither. Run by hand, it does everything but
publish. The same packages can be built at the desk with
`packaging\build_msi.ps1` and `packaging/linux/build_in_container.sh`, and
attached with `gh release create`.

## Layout

```
GeoLabeller-cpp/
  CMakeLists.txt, CMakePresets.json
  vcpkg.json                    the dependencies
  triplets/                     how they are built (see below)
  ports/                        one of vcpkg's ports with a line of our own (Linux)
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
  docs/                         the release notes and How-To
    build_howto.py              makes the How-To from pictures of the running program
  packaging/                    the installer, and the Linux package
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

## License

Copyright (C) 2026 RCT Scientific Processing

GeoLabeller Slim is free software: you can redistribute it and/or modify it
under the terms of the GNU General Public License as published by the Free
Software Foundation, either version 3 of the License, or (at your option)
any later version.

GeoLabeller Slim is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
more details: [LICENSE.txt](LICENSE.txt), or <https://www.gnu.org/licenses/>.

This is the license from version 3.0.4 on. Versions 3.0.0 to 3.0.3 were
released under a licence agreement of their own, which their installers
show, and remain under that agreement.

The source code is at <https://github.com/rct-scientific-proc/GeoLabeller-cpp>;
each release's is on its release page, beside the installer.

The installer also carries other people's software: the libraries built
into the program (GDAL, PROJ, ONNX Runtime, Dear ImGui and others), parts of
Python, NumPy, Pillow and PyTorch rewritten in C++, the ResNet18 weights
from torchvision, and Microsoft's Visual C++ runtime. Each is under its own
licence. The `licenses` folder beside the program lists them all, with
their licence texts and where they come from (Help > About > Third-Party
Notices... shows it), and [vcpkg.json](vcpkg.json) pins the versions the
libraries are built from. The license does not apply to what you make with
GeoLabeller Slim - projects, labels and exports are yours.
