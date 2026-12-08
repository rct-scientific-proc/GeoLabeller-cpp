# GeoLabeller (C++) release notes

Newest first.

## 2.11.7 (2026-12-08) - The draft takes the Python app's version number and its 2.11.7 fixes

The draft is now numbered as the Python release it matches: this is the
draft of GeoLabeller 2.11.7. It was 0.1.0.

- Undo after several labels were removed in one gesture puts each one back
  in its own place. Two labels of one image that were not next to each
  other came back swapped.
- Re-seat Labels to Imagery says "Ctrl+Z takes it back" only when it moved
  labels. Bringing the records of unlabelled images up to date is not an
  undo step, and Ctrl+Z would have undone your last edit instead.
- A heading carried to another image (a label moved there, or linked
  labels sharing a heading) keeps its direction within ten metres of the
  180 degree meridian on imagery in Web Mercator or in degrees. It came out
  half a turn out.
- Combine Projects keeps a waypoint both projects hold (the same place and
  name, case and padding aside) once, not twice, and says how many repeats
  it left out. Its box reads "Duplicates: 3 duplicates dropped, ..." where
  it read "Duplicates; 3 ...".
- A cancelled Export > Sub-images says "Export cancelled: N of M
  sub-images written to <folder> before it stopped", under the title
  "Export Cancelled". It said "Exported N sub-images" under "Export
  Complete".

## 0.1.0 (2026-12-08) - First draft of the C++ labelling app

A first draft of GeoLabeller's labelling side written in C++ (OpenGL and
Dear ImGui). It is meant to behave as GeoLabeller 2.11.6 does, and it reads
and writes the same project files (format 5.3), so a project can go back and
forth between the two programs.

- In this draft: projects (new, open, save, recent, auto-save and recovery),
  adding images and directories, the layer tree with Preload Group and Free
  Group, Display Settings, pixel values under the pointer, the rulers round
  the map, labelling with classes and descriptions, linking, moving and
  removing labels, undo and redo, the ruler, the Cycle, View Cycle, Labeled
  Cycle, Object Cycle and Waterfall modes with their stops at objects
  labelled on other images, Go to Coordinates and waypoints, Locate and
  Remove Missing Images, Re-seat Labels to Imagery, Rename Class, Clean
  Close Labels, Import Ground Truth, Combine Projects, Import Waypoints,
  Import Options with its window for possible duplicate labels, the hover
  snippet (hold Ctrl on a label), and the Ground Truth, KML, GPX,
  Sub-images and Optimized GeoTIFFs exports.
- Display Settings is the Python app's window: a histogram of each band
  with its curve, Auto and Auto All, the stretch (percentiles, or one value
  range, with what the imagery holds said and "Sampled range"), the colour
  table's tick and its Legend, and OK or Cancel, the map following each
  change meanwhile.
- A turning mark in the corner of the map says imagery is being read.
  Preload Group has Cancel beside its count on the status bar and names the
  files that failed; an image that cannot be read is said once on the
  status bar.
- The Sub-images and Optimized GeoTIFFs exports run beside the window, not
  in it: the progress window's Cancel answers at once, and an export that
  is cancelled leaves no half-written file behind.
- Combine Projects asks for its three files on one form, where the Python
  app asks for them one after another.
- The left column has Layers above and Labeled Images, Waypoints and Hard
  Negatives as tabs under it, where the Python app folds four sections.
  View > Reset Panel Layout puts the arrangement back.
- Not in this draft: the Snippet Editor, Model Review, Suggest Confidence
  Ratings and the HDF5 export. They stay in the Python app, which works on
  the same project files.
- It reads project files of format 5.3 only. An older project is opened and
  saved once in the Python app first.
- Imagery is read through GDAL built for GeoTIFF.
- Help > How-To opens a guide to the draft itself, every picture in it
  taken from the running program.
- Help > About says what the build is made of (Copy puts it on the
  clipboard for a problem report), and its Third-Party Notices button shows
  the libraries the program is built from, each with its licence.
- It installs as a program of its own, "GeoLabeller (C++ draft)", beside
  the Python app: neither replaces the other, and each keeps its own
  settings.
