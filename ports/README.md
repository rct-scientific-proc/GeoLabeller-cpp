# Ports of our own

vcpkg builds a port from here instead of its own of the same name. Both
presets point it at this folder (`VCPKG_OVERLAY_PORTS`).

## gdal

GDAL 3.13.4, while vcpkg's own port is still at 3.12.4. It is vcpkg's port
with:

- the version, and the checksum of its source (`vcpkg.json`,
  `portfile.cmake`);
- `sqlite3.diff` for 3.13, and Python not looked for, both from vcpkg's
  own update to 3.13, which is not merged yet
  (https://github.com/microsoft/vcpkg/pull/51627).

When `builtin-baseline` is moved on to a vcpkg that has this version or a
newer one, `check.cmake` stops the build and says to delete the folder.

## nativefiledialog-extended

Of use on Linux only; on Windows it builds what vcpkg's own does. It is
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
