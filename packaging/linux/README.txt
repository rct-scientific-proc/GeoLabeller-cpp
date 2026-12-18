GeoLabeller Slim @VERSION@ for Linux (64-bit Intel or AMD)

Unpack the archive anywhere and start the program in it:

    tar -xzf @NAME@.tar.gz
    @NAME@/GeoLabeller

Nothing is installed and no administrator is needed. The folder can be
moved or renamed; keep what is in it together. To remove the program,
delete the folder. Your settings are kept in ~/.config/GeoLabellerCpp.


What the machine needs

  - Linux on a 64-bit Intel or AMD processor.
  - The C library (glibc) @GLIBC@ or newer; "ldd --version" shows yours.
@RUNTIME@  - A desktop (X11, or Wayland with XWayland) with OpenGL 3.3.
  - For the Open and Save windows, the desktop's file chooser service
    (xdg-desktop-portal), which GNOME and KDE desktops run.
  - To open the documents under Help, xdg-open (the xdg-utils package).


What is in the folder

  GeoLabeller   the program
  models/       the network Model Review and Find Objects work on
  share/        map projection and GDAL data
  fonts/        the window's font
  docs/         the How-To guide, the ICD, the release notes, the licence
  licenses/     the notices of the libraries the program is built from


GeoLabeller Slim is free software under the GNU General Public License,
version 3 or later (docs/LICENSE.txt), and comes with no warranty. Its
source code is at https://github.com/rct-scientific-proc/GeoLabeller-cpp
