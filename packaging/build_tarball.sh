#!/usr/bin/env bash
# The Linux package: the program and what it reads, in one folder that runs
# where it is unpacked, packed as a .tar.gz with its .sha256 beside it.
# Linux's counterpart of build_msi.ps1.
#
#     cmake --preset linux
#     cmake --build --preset linux-release
#     packaging/build_tarball.sh [build folder] [output folder]
#
# The build folder defaults to out/build-linux, the output folder to
# out/package.
#
# A Linux program runs where the C library (glibc) is no older than the
# one it was built against, so the package is built on the oldest system
# it is to serve. GEOLABELLER_GLIBC_MAX=2.28 makes this script fail when
# the program needs a newer glibc than that: the check that a package
# meant for glibc 2.28 was not built on something newer by mistake.
set -euo pipefail

here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
source_dir="$(dirname "$here")"
build_dir="${1:-$source_dir/out/build-linux}"
out_dir="${2:-$source_dir/out/package}"

fail() {
    echo "build_tarball.sh: $*" >&2
    exit 1
}

# The newest of two version numbers.
newest() {
    printf '%s\n%s\n' "$1" "$2" | sort -V | tail -1
}

[ -f "$build_dir/CMakeCache.txt" ] || fail "no configured build in $build_dir"
version="$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' "$build_dir/CMakeCache.txt")"
[ -n "$version" ] || fail "$build_dir/CMakeCache.txt does not give the version"

name="GeoLabeller-Slim-$version-linux-x86_64"
stage="$out_dir/$name"
archive="$out_dir/$name.tar.gz"
mkdir -p "$out_dir"
rm -rf "$stage" "$archive" "$archive.sha256"

# The install rules of src/app/CMakeLists.txt lay the folder out.
cmake --install "$build_dir" --config Release --prefix "$stage" > "$out_dir/install.log"
program="$stage/GeoLabeller"
[ -x "$program" ] || fail "the Release configuration is not built (cmake --build --preset linux-release)"
# When the program was linked (the install keeps a file's time): the date
# of everything in the archive, taken before strip writes the file anew.
built="$(date -u -r "$program" +%Y-%m-%dT%H:%M:%SZ)"
strip --strip-unneeded "$program"

# Everything the program reads beside itself. A document left out was
# missing from Help without a word (the ICD is kept with the Python app:
# GEOLABELLER_PYTHON_DIR says where).
for part in docs/GeoLabeller-HowTo.pdf docs/GeoLabeller-ICD.pdf \
            docs/RELEASE_NOTES.md docs/LICENSE.txt \
            models/resnet18_trunk.onnx share/proj/proj.db share/gdal \
            fonts/DejaVuSans.ttf fonts/DejaVuSans-Bold.ttf \
            licenses/THIRD-PARTY-NOTICES.txt; do
    [ -e "$stage/$part" ] || fail "$part is missing from the package"
done

# What the program asks of the machine it runs on: only libraries every
# desktop has. Any other would have to come in the package.
allowed=" libc.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1 libdbus-1.so.3 libstdc++.so.6 libgcc_s.so.1 ld-linux-x86-64.so.2 "
needed="$(objdump -p "$program" | awk '$1 == "NEEDED" { print $2 }' | sort | tr '\n' ' ')"
for library in $needed; do
    case "$allowed" in
        *" $library "*) ;;
        *) fail "the program needs $library, which the package does not bring" ;;
    esac
done

symbols="$(objdump -T "$program")"
glibc="$(grep -oE 'GLIBC_[0-9]+(\.[0-9]+)+' <<< "$symbols" | sed 's/^GLIBC_//' | sort -V | tail -1)"
[ -n "$glibc" ] || fail "cannot tell which glibc the program needs"
if [ -n "${GEOLABELLER_GLIBC_MAX:-}" ] &&
   [ "$(newest "$glibc" "$GEOLABELLER_GLIBC_MAX")" != "$GEOLABELLER_GLIBC_MAX" ]; then
    fail "the program needs glibc $glibc, newer than the $GEOLABELLER_GLIBC_MAX asked for: build on an older system"
fi
# The C++ runtime is linked in (-static-libstdc++). Where a toolchain has
# no static one, the README says which the machine must have.
runtime=""
libstdcxx="$(grep -oE 'GLIBCXX_[0-9]+(\.[0-9]+)+' <<< "$symbols" | sed 's/^GLIBCXX_//' | sort -V | tail -1 || true)"
case " $needed " in
    *" libstdc++.so.6 "*)
        runtime="  - The C++ runtime (libstdc++) with GLIBCXX_$libstdcxx or newer."$'\n' ;;
esac

readme="$(cat "$here/linux/README.txt")"
readme="${readme//@VERSION@/$version}"
readme="${readme//@NAME@/$name}"
readme="${readme//@GLIBC@/$glibc}"
readme="${readme//@RUNTIME@/$runtime}"
printf '%s\n' "$readme" > "$stage/README.txt"

# The folders of the machine that built it, left in the program by the
# libraries' error messages: a release is built where they say nothing.
home_paths="$(strings "$program" | grep -c "^/home/\|[^A-Za-z]/home/[a-z]" || true)"

# The same archive, byte for byte, from the same build: sorted, owned by
# nobody in particular, dated by the program, and with no time of its own
# in the gzip header (gzip -n: before 1.10 a pipe was stamped with now).
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="$built" \
    -C "$out_dir" -cf - "$name" | gzip -n -9 > "$archive"
(cd "$out_dir" && sha256sum "$name.tar.gz" > "$name.tar.gz.sha256")

size="$(du -m "$archive" | cut -f1)"
echo "$name.tar.gz  ($size MB)  SHA-256 $(cut -d' ' -f1 "$archive.sha256")"
echo "  needs glibc $glibc or newer; links $needed"
[ -z "$runtime" ] || echo "  needs libstdc++ with GLIBCXX_$libstdcxx: the C++ runtime is not linked in"
if [ "$home_paths" != 0 ]; then
    echo "  note: $home_paths paths under /home are left in the program (the build machine's folders)"
fi
