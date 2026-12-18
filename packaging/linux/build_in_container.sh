#!/usr/bin/env bash
# The Linux package built at a desk the way the release workflow builds it:
# inside the manylinux_2_28 image (AlmaLinux 8 with GCC 14). The program
# then asks for glibc 2.28, whatever system the desk has, and the
# folders its libraries remember are the container's, not the desk's.
#
#     packaging/linux/build_in_container.sh
#
# Needs podman (CONTAINER=docker for docker) and the network. The Python
# app's repository is looked for beside this one, for the ICD
# (GEOLABELLER_PYTHON_DIR says where else). vcpkg, what it downloads and
# the libraries it builds are kept in out/container
# (GEOLABELLER_CONTAINER_DIR), so the long first run is spent once. The
# build is in out/build-container, apart from a build made on the desk's
# own system, and the archive is left in out/package.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source_dir="$(dirname "$(dirname "$here")")"

fail() {
    echo "build_in_container.sh: $*" >&2
    exit 1
}

if [ "${1:-}" != "--inside" ]; then
    # A dated tag, not "latest": another compiler would have vcpkg build
    # every library again. .github/workflows/release.yml names the same
    # image; the two are moved on together.
    image="${GEOLABELLER_CONTAINER_IMAGE:-quay.io/pypa/manylinux_2_28_x86_64:2026.12.11-1}"
    keep="${GEOLABELLER_CONTAINER_DIR:-$source_dir/out/container}"
    python_dir="${GEOLABELLER_PYTHON_DIR:-$(dirname "$source_dir")/python}"
    [ -f "$python_dir/docs/GeoLabeller-ICD.pdf" ] ||
        fail "no docs/GeoLabeller-ICD.pdf in $python_dir (GEOLABELLER_PYTHON_DIR says where the Python app's repository is)"
    mkdir -p "$keep"
    # label=disable: on a desk with SELinux the container may read the
    # folders given to it here.
    exec "${CONTAINER:-podman}" run --rm --security-opt label=disable \
        -v "$source_dir:/work/cpp" \
        -v "$python_dir/docs:/work/python/docs:ro" \
        -v "$keep:/work/keep" \
        -w /work/cpp "$image" \
        bash packaging/linux/build_in_container.sh --inside
fi

# From here on: inside the container, as its root, in /work/cpp.
cd "$source_dir"
packaging/linux/container_tools.sh

# The image has more than one compiler on its PATH; GCC is the one meant.
export CC=gcc CXX=g++
export VCPKG_ROOT=/work/keep/vcpkg VCPKG_DISABLE_METRICS=1
export VCPKG_DOWNLOADS=/work/keep/vcpkg-downloads
export VCPKG_DEFAULT_BINARY_CACHE=/work/keep/vcpkg-cache
mkdir -p "$VCPKG_DOWNLOADS" "$VCPKG_DEFAULT_BINARY_CACHE"

# vcpkg at the manifest's baseline, in full: a baseline is looked up in its
# git history.
baseline="$(sed -n 's/.*"builtin-baseline": *"\([0-9a-f]\{40\}\)".*/\1/p' vcpkg.json)"
[ -n "$baseline" ] || fail "vcpkg.json does not give its builtin-baseline"
[ -d "$VCPKG_ROOT/.git" ] || git clone --quiet https://github.com/microsoft/vcpkg "$VCPKG_ROOT"
if [ "$(git -C "$VCPKG_ROOT" rev-parse HEAD)" != "$baseline" ] || [ ! -x "$VCPKG_ROOT/vcpkg" ]; then
    git -C "$VCPKG_ROOT" fetch --quiet origin
    git -C "$VCPKG_ROOT" checkout --quiet "$baseline"
    "$VCPKG_ROOT/bootstrap-vcpkg.sh" -disableMetrics
fi

# The configure step is where vcpkg builds (or restores) every library.
cmake --preset linux -B out/build-container
cmake --build out/build-container --config Release

# No package from a build that fails the tests. They are given settings of
# their own, as everywhere.
GEOLABELLER_SETTINGS_DIR="$(mktemp -d)" out/build-container/bin/Release/geolabeller_tests

GEOLABELLER_GLIBC_MAX=2.28 packaging/build_tarball.sh out/build-container out/package
