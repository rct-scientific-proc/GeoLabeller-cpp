# GeoLabeller Slim

GeoLabeller Slim is a desktop program for viewing georeferenced (and
non-georeferenced) raster imagery and building point-annotation datasets
for machine learning. It runs on Windows and Linux.

It is the C++ version of
[GeoLabeller](https://github.com/rct-scientific-proc/GeoLabeller), a Python
app. It reads and writes the same project files (format 5.4), needs no
Python, and installs as a program of its own, so the two can be used side
by side. It reads imagery from GeoTIFF files only.

GeoLabeller Slim is free software under the GNU General Public License,
version 3 or later. See [License](#license).

## Features

- Projects, the map and layer tree, point labelling and the cycle modes
- The Snippet Editor, the Snippet Panel and Suggest Confidence Ratings
- Model Review, with learning from the reviewer's verdicts
- Find Objects, which trains a detector on the labels and proposes new ones
- The project tools, the exchange formats and the HDF5 export

## Installation

Download a package from the [latest release](../../releases/latest). Each
one has a `.sha256` file beside it to check the download against.

### Windows

Run `GeoLabeller-Slim-X.Y.Z-win64.msi`. It upgrades an existing install in
place, and an install for one user needs no administrator.

### Linux

Unpack `GeoLabeller-Slim-X.Y.Z-linux-x86_64.tar.gz` anywhere and start the
program in it:

```sh
tar -xzf GeoLabeller-Slim-X.Y.Z-linux-x86_64.tar.gz
GeoLabeller-Slim-X.Y.Z-linux-x86_64/GeoLabeller
```

Nothing is installed. To remove the program, delete the folder. It needs:

- a 64-bit Intel or AMD processor
- glibc 2.28 or newer (Fedora 29 and later; `ldd --version` shows yours)
- a desktop (X11, or Wayland with XWayland) with OpenGL 3.3 and D-Bus
- `xdg-desktop-portal` for the Open and Save windows, which GNOME and KDE
  desktops run
- `xdg-open` (the `xdg-utils` package) to open the documents under Help

Settings are kept in `%LOCALAPPDATA%\GeoLabellerCpp` on Windows and in
`~/.config/GeoLabellerCpp` on Linux.

Versions up to 3.0.3 are on the
[release pages of the Python app](https://github.com/rct-scientific-proc/GeoLabeller/releases).

## Documentation

- [How-To guide](docs/GeoLabeller-HowTo.pdf), also under Help > How-To
- [Release notes](docs/RELEASE_NOTES.md), also under Help > Release Notes
- The project file format is described in the ICD of the Python app, which
  the program opens under Help > ICD

## Building from source

### Requirements

| | Windows | Linux |
|---|---|---|
| Compiler (C++20) | Visual Studio Build Tools 2026 with "Desktop development with C++" | GCC 14 or newer |
| CMake | 3.26 or later | 3.26 or later |
| Generator | Visual Studio | Ninja 1.10 or later |
| Dependencies | [vcpkg](https://github.com/microsoft/vcpkg) | vcpkg |

vcpkg builds every library from source. The versions are pinned by
`builtin-baseline` in [vcpkg.json](vcpkg.json), not by which vcpkg commit
is checked out. `VCPKG_ROOT` must be set in the shell that runs CMake.

### Windows

Set vcpkg up once, in any folder:

```powershell
git clone https://github.com/microsoft/vcpkg C:\vcpkg
C:\vcpkg\bootstrap-vcpkg.bat -disableMetrics
setx VCPKG_ROOT C:\vcpkg
```

Then, from the repository's root:

```powershell
cmake --preset windows          # first time: builds the dependencies
cmake --build --preset dev      # RelWithDebInfo
ctest --preset dev
```

The first configure compiles every dependency, GDAL, PROJ and ONNX Runtime
included, which can take up to an hour. vcpkg caches the results, and
later configures take seconds.

The build lands in `out/build/bin/RelWithDebInfo/`:

- `GeoLabeller.exe`, with every library linked in
- `geolabeller_tests.exe`
- `share/`: the data PROJ and GDAL load at run time
- `models/resnet18_trunk.onnx`: the network Model Review and Find Objects
  work on
- `docs/`: the release notes, the How-To guide, the ICD and the licence
- `licenses/`: the notices of the libraries linked in

`cmake --build --preset release` builds the optimised configuration. There
is no Debug configuration: the dependencies are built release-only, and
MSVC cannot link debug code against release libraries. RelWithDebInfo has
full debug information.

### Linux

Install the compiler, the build tools vcpkg's ports call, and the X11 and
OpenGL headers.

On Debian, Ubuntu and their relatives (`apt`):

```sh
sudo apt install build-essential ninja-build cmake pkg-config git curl zip unzip tar \
    autoconf automake libtool autoconf-archive libltdl-dev bison flex nasm \
    python3 python3-venv \
    libgl-dev libglu1-mesa-dev libegl-dev libx11-dev libxrandr-dev \
    libxinerama-dev libxcursor-dev libxi-dev libxext-dev libxkbcommon-dev
```

On Fedora and its relatives (`dnf`, or `yum` where that is the command:
the package names are the same):

```sh
sudo dnf install gcc gcc-c++ make cmake ninja-build pkgconf-pkg-config git curl zip unzip tar patch \
    autoconf automake libtool autoconf-archive libtool-ltdl-devel bison flex nasm \
    perl python3 libstdc++-static \
    mesa-libGL-devel mesa-libGLU-devel mesa-libEGL-devel libX11-devel libXrandr-devel \
    libXinerama-devel libXcursor-devel libXi-devel libXext-devel libxkbcommon-devel
```

An older release of the Fedora family may have a GCC without C++20 and a
Ninja before 1.10, and keep some of these packages in a repository that is
off by default. [packaging/linux/container_tools.sh](packaging/linux/container_tools.sh)
shows what the release build adds on AlmaLinux 8, in an image that already
has GCC 14.

Then, from the repository's root:

```sh
git clone https://github.com/microsoft/vcpkg ~/vcpkg
~/vcpkg/bootstrap-vcpkg.sh -disableMetrics
export VCPKG_ROOT=~/vcpkg
cmake --preset linux              # first time: builds the dependencies
cmake --build --preset linux-dev  # RelWithDebInfo
out/build-linux/bin/RelWithDebInfo/geolabeller_tests
```

The build is tested on Ubuntu 26.04 with GCC 15, on Fedora 45 with GCC 16
and on AlmaLinux 8 with GCC 14.

- vcpkg builds two ports from [ports/](ports/README.md) instead of its own.
  One of them matters on Linux only: with it the file dialogs' D-Bus
  library is built without libsystemd.
- Under WSL, keep the Windows folders out of `PATH` for the configure
  (`PATH=/usr/local/bin:/usr/bin:/bin cmake --preset linux`). CMake searches
  every `PATH` folder for each library, and the Windows ones are slow to
  reach.
- About thirty test cases are skipped on Linux, each with its reason
  ([tests/windows_values.h](tests/windows_values.h)). Their expected values
  were recorded from the Python app on Windows and hold only there: path
  spellings, file-name rules, error messages, and the last digit of some
  floating-point results.

### The ICD

The ICD under Help > ICD is kept in the Python app's repository. The build
copies it from a clone of that repository at `../python`, or from wherever
`-DGEOLABELLER_PYTHON_DIR=<path>` points. Without it the program still
builds, CMake warns, and Help > ICD has nothing to open. The Linux package
script stops when it is missing.

## Differences between Windows and Linux

- On Windows, the first start takes over the Python app's settings (user
  name, recent projects, folders). On Linux it starts with its own.
- On Linux the file dialogs are the desktop's, through
  `xdg-desktop-portal`, and the window uses DejaVu Sans, which comes with
  the program.
- On Linux a path has one spelling, capitals included. On Windows two
  spellings of one file are one image.
- A project made on Windows opens on Linux. Imagery that lies beside the
  project file as it did on Windows is found automatically.

## Command line

```
GeoLabeller                               the window
GeoLabeller image.tif                     opened on an image
GeoLabeller --version
GeoLabeller --probe image.tif
GeoLabeller image.tif --screenshot shot.png
GeoLabeller --about --screenshot about.png
GeoLabeller --learn-check
```

| Option | What it does |
|---|---|
| `--version` | Prints the version and exits. |
| `--probe <image>` | Prints the image's header as JSON (size, bands, pixel type, compression, overviews, transform, coordinate system, corners in lon/lat) and the formats this GDAL was built with. |
| `--screenshot <png>` | Draws a few frames, saves the main window as a PNG and exits. It reads and writes none of the user's settings. |
| `--do "step;step"` | With `--screenshot`: runs the steps before the picture is taken. |
| `--viewports` | With `--screenshot`: lets the program's windows leave the main window, as in a normal run. |
| `--about` | Starts with Help > About open, which lists the versions of GDAL, PROJ, ImGui, GLFW and OpenGL. |
| `--learn-check` | Loads the network, runs it on made-up chips and prints the ONNX Runtime version and timings as JSON. It shows that an installed copy can learn. |
| `--timing` | With `--screenshot`: writes to stderr how long the open and each step took, and what the parts of a frame cost. |

Set `GEOLABELLER_SETTINGS_DIR` to keep the program's settings in another
folder.

## Tests

The tests are written with Catch2 and build into `geolabeller_tests`. Many
compare the program's results with the Python app's. The expected values
are in `tests/fixtures`, so running the tests needs no Python.

The scripts in `tests/oracle` make those fixtures from the Python app.
Running them needs the Python app's repository and its environment.

## Packaging

### The Windows installer

```powershell
packaging\build_msi.ps1         # out\package\GeoLabeller-Slim-<version>-win64.msi
```

The script builds Release, lays the application out with `cmake --install`,
and packages that folder with WiX 5 from
[packaging/GeoLabeller.wxs](packaging/GeoLabeller.wxs). It needs the .NET
SDK, and installs WiX as a dotnet tool if it is missing. It does not
install or run the program.

- The installer is a product of its own, "GeoLabeller Slim", with its own
  upgrade code, folder, registry key and shortcuts. It installs beside the
  Python app and neither replaces the other.
- The Visual C++ runtime is placed beside the executable, so the machine
  does not need Microsoft's redistributable.
- The notices of every library linked in go into `licenses\`, gathered
  from what vcpkg installed
  ([packaging/notices.cmake](packaging/notices.cmake)). A new dependency
  is picked up automatically.

### The Linux package

A Linux program runs where glibc is no older than the one it was built
against, so the package is built against the oldest glibc it supports,
2.28.

```sh
packaging/linux/build_in_container.sh
```

The script runs the whole build with podman in the manylinux_2_28 image
(AlmaLinux 8 with GCC 14): vcpkg at the manifest's baseline, the Release
configuration, the tests and the package. The first run builds every
library. What it built is kept in `out/container` for the next run. The archive
is left in `out/package` with a `.sha256` beside it. The script takes the
ICD from the Python app's repository at `../python`; set
`GEOLABELLER_PYTHON_DIR` to use another folder.

To package a build made on your own system, for that system and newer
ones:

```sh
cmake --preset linux
cmake --build --preset linux-release
packaging/build_tarball.sh        # out/package/GeoLabeller-Slim-<version>-linux-x86_64.tar.gz
```

- The folder holds everything the program reads: the model, the PROJ and
  GDAL data, the font, the documents and the notices.
- The C++ runtime is linked into the program where the compiler has a
  static one (on Fedora, the `libstdc++-static` package). What is
  left to the machine is glibc, D-Bus and a desktop with OpenGL 3.3.
- The same build gives the same archive, byte for byte.
- `GEOLABELLER_GLIBC_MAX=2.28 packaging/build_tarball.sh` refuses a build
  that needs a newer glibc. The container build sets it.
- The package is built for any 64-bit Intel or AMD processor. ONNX
  Runtime, where most of the computing time goes, chooses its AVX2 or
  AVX-512 code when the program runs.

### The How-To guide

`docs/build_howto.py` makes [docs/GeoLabeller-HowTo.pdf](docs/GeoLabeller-HowTo.pdf)
from pictures the built program takes of itself with `--screenshot`, on
invented imagery. It runs on Windows, after a RelWithDebInfo build, and
needs Python with fpdf2, Pillow, NumPy and rasterio:

```powershell
python docs\build_howto.py
```

Rebuild the guide after a change it shows or describes, and read the
chapters the change touches: nothing checks the text.

## Releasing

1. Set the version in `CMakeLists.txt`.
2. Add its section at the top of `docs/RELEASE_NOTES.md`. A test fails
   when the notes do not name the version.
3. Rebuild the How-To guide.
4. Commit, and push a tag `vX.Y.Z`.

The [release workflow](.github/workflows/release.yml) then builds, tests
and packages on Windows and in the Linux container, and publishes the
installer and the Linux archive, each with its `.sha256`, on the release
page. It publishes both packages or neither. Started by hand, it does
everything except publish.

## Repository layout

```
CMakeLists.txt, CMakePresets.json
vcpkg.json        the dependencies
triplets/         how the dependencies are built
ports/            two vcpkg ports with changes of our own
src/
  core/           no OpenGL, no ImGui, no GDAL
  raster/         the only code that includes GDAL or PROJ
  learn/          the only code that includes ONNX Runtime
  view/           the camera, the layers, the session: no drawing
  render/         the OpenGL drawing of imagery
  app/            the window (Dear ImGui)
tests/            Catch2 tests, fixtures, and the oracle scripts
models/           resnet18_trunk.onnx, and the script that made it
docs/             the release notes, the How-To guide and its builder
packaging/        the Windows installer and the Linux package
```

[.gitignore](.gitignore) keeps imagery (`*.tif`) out, apart from the small
images under `tests/fixtures/` that the tests read.

## How the dependencies are built

The triplets in [triplets/](triplets/) decide three things:

1. **Static libraries.** One executable and no libraries of our own
   beside it. On Windows the C runtime is dynamic, and the installer
   carries it.
2. **Release only.**
3. **GDAL with its optional formats switched off.** vcpkg's GDAL port
   turns every optional format on. The triplets turn them off again, which
   leaves GTiff, COG, VRT, MEM and the vector formats GDAL always builds.
   A test fails if a bulky format comes back.

GDAL takes libtiff with its compression codecs off, so `vcpkg.json` names
them (`jpeg`, `lzma`, `zip`, `zstd`, `libdeflate`, `lerc`, `webp`). A test
writes and reads a GeoTIFF in each.

Editing a triplet rebuilds every dependency.

## Conventions

- **Paths are UTF-8 strings** everywhere inside the program
  (`core/paths.h`). Never `argv`, and never a `std::string` made from a
  `wchar_t` path by narrowing.
- **SHA-256 only.** The program runs on FIPS-enabled machines, so MD5 and
  SHA-1 are not used.
- **GDAL and PROJ stay inside `raster/`.** Nothing else includes their
  headers.
- **Settings go through `settings_dir()`**, so a test never reads or
  writes the user's own.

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
each release's is on its release page, beside the packages.

The packages also carry other people's software: the libraries built into
the program (GDAL, PROJ, ONNX Runtime, Dear ImGui and others), parts of
Python, NumPy, Pillow and PyTorch rewritten in C++, the ResNet18 weights
from torchvision, the DejaVu fonts on Linux, and Microsoft's Visual C++
runtime on Windows. Each is under its own licence. The `licenses` folder beside the
program lists them all, with their licence texts and where they come from
(Help > About > Third-Party Notices... shows it), and
[vcpkg.json](vcpkg.json) pins the versions the libraries are built from.
The license does not apply to what you make with GeoLabeller Slim:
projects, labels and exports are yours.
