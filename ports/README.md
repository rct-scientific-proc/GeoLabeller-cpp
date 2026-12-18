# Ports of our own (Linux)

vcpkg builds a port from here instead of its own of the same name. The
`linux` preset points it at this folder (`VCPKG_OVERLAY_PORTS`); the
Windows build does not use it.

## nativefiledialog-extended

vcpkg's own port, with one line added to its `vcpkg.json`: it asks for
`dbus` with `"default-features": false`. `portfile.cmake` is vcpkg's,
unchanged.

The file dialogs on Linux speak D-Bus to the desktop's file chooser
(xdg-desktop-portal) through the machine's own `libdbus`: vcpkg's dbus is
only linked against, and none of it is in the package. Its default
`systemd` feature has libsystemd built, with libcap, libmount and
libxcrypt, which do not build on AlmaLinux 8, where the package is built,
and reach the program nowhere. vcpkg leaves a default feature out only
when nobody asks for it:
the top manifest says so (`vcpkg.json`, the `dbus` entry), and this port
has to say so as well, since it is the one that brings dbus in.

When `builtin-baseline` in `vcpkg.json` is moved on, this copy can fall
behind vcpkg's port. `check.cmake`, run at every configure, stops the
build when it has, and says what to copy.
