#!/usr/bin/env bash
# What the manylinux_2_28 image lacks for this build. The image is
# AlmaLinux 8 (glibc 2.28) with GCC 14, CMake, git, autoconf,
# automake, libtool, pkg-config, bison, perl and Python already in it; this
# adds the rest of what vcpkg's ports call, and the X11 and OpenGL headers
# GLFW needs. Run as root inside the container: the release workflow does,
# and build_in_container.sh at a desk.
set -euo pipefail

# powertools is AlmaLinux 8's repository of extra development packages.
dnf -y -q install --enablerepo=powertools \
    zip unzip flex nasm perl-IPC-Cmd autoconf-archive libtool-ltdl-devel \
    libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel \
    libXi-devel libXext-devel libxkbcommon-devel \
    mesa-libGL-devel mesa-libGLU-devel mesa-libEGL-devel

# The preset's generator, Ninja Multi-Config, needs Ninja 1.10; AlmaLinux 8
# has 1.8. pipx is how the image installed its own CMake.
if ! command -v ninja > /dev/null; then
    pipx install ninja
fi

# vcpkg asks git about its own folder, which at a desk belongs to whoever
# started the container, not to the container's root.
git config --global --add safe.directory '*'

echo "container_tools.sh: $(gcc --version | head -1); CMake $(cmake --version | head -1 | cut -d' ' -f3); Ninja $(ninja --version)"
