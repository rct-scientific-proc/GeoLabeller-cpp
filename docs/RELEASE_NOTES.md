# GeoLabeller Slim release notes

Newest first. Before 3.0.0 this program was the C++ draft of GeoLabeller.
Versions 3.0.0 to 3.0.3 carried the number of the release of GeoLabeller
(the Python app) they went out with; from 3.0.4 the numbers are Slim's own.

## 3.1.1 (2026-12-29) - Newer HDF5 and GDAL

- HDF5, which reads and writes the .h5 files, is now version 2.3.1. It
  fixes ten security faults of 2.3.0, among them errors in reading damaged
  or malformed files. Installing this version is advised, above all where
  .h5 files come from other people.
- GDAL, which reads the imagery, is now version 3.13.4 (it was 3.12.4),
  with its fixes for damaged image files. PROJ is now 9.9.1.
- The hover snippet (Ctrl held on a label) is sharper for an image that
  lies at an angle on the map: turning it no longer blurs it. It can
  therefore look a little different from the one GeoLabeller (the Python
  app) shows. Exports and training sets are as they were.
- The project file format is still 5.4: projects go to and from 3.1.0
  unchanged.

## 3.1.0 (2026-12-19) - Train, validate and test sets by group

- Right-click a group in the Layers panel > Train / Validate / Test, and
  pick Train, Validate, Test or None: the set the group's images are for
  when a classifier is trained on the project's labels. The tick is on the
  set the group is in, and the group's row ends with it: harbour (2/4)
  [Train].
- The groups inside a group are in the same set. One of them can be given
  another set of its own, or None to be in no set while the group above it
  is in one. While it only follows the group above, its menu names that
  group: Set by "survey".
- A set goes with its group when the group is dragged elsewhere in the
  panel, and is dropped when the group is removed. Combine Projects keeps
  the first project's set where both give a group one. Giving a set is not
  undone by Ctrl+Z; the menu changes it back.
- The sets are saved in the project file, where the training software
  reads them: a new `group_splits` field, group path to "train",
  "validate", "test" or "none". The ICD (Help > ICD) describes it in
  section 3.13 and prints a short reader. A ground truth export carries it
  too. The HDF5 export is unchanged and still asks for the split of its
  own batch.
- The project file format is now 5.4, as in GeoLabeller (the Python app)
  3.1.0, which has the same menu. Projects of format 5.3 open as before
  and are saved as 5.4. GeoLabeller Slim 3.0.5 and earlier do not open a
  5.4 project: install this version on every machine that shares one.

## 3.0.5 (2026-12-17) - A package for Linux

- GeoLabeller Slim now comes for Linux as well as Windows. The release
  page has `GeoLabeller-Slim-3.0.5-linux-x86_64.tar.gz` beside the Windows
  installer: unpack it anywhere and start `GeoLabeller` in the folder.
  Nothing is installed and no administrator is needed; to remove it,
  delete the folder.
- It runs on a 64-bit Intel or AMD system with glibc 2.28 or newer, which
  is Fedora 29 and later and the other distributions of the last years, with
  a desktop that has OpenGL 3.3. The README in the folder says what else
  the machine needs: the desktop's file chooser service for the Open and
  Save windows, and xdg-open for the documents under Help.
- A project made on Windows opens on Linux: imagery that lies beside the
  project file as it did on Windows is found without a word. On Linux the
  settings are kept in `~/.config/GeoLabellerCpp`, and the Python app's
  settings are not brought over at the first start, as they are on
  Windows.
- Nothing is changed on Windows: the program works as 3.0.4 did.

## 3.0.4 (2026-12-17) - Free software under the GPL, released from its own page

- GeoLabeller Slim is now free software under the GNU General Public
  License, version 3 or (at your option) any later version, as GeoLabeller
  (the Python app) is: anyone may use it, change it and pass it on, on the
  same terms. Its source code is published at
  https://github.com/rct-scientific-proc/GeoLabeller-cpp. Versions 3.0.0
  to 3.0.3 were released under a licence agreement of their own and remain
  under it.
- The installer shows the General Public License on its licence page.
  Help > About says whose the program is, that it comes with no warranty
  and where its source code is; License... there shows the licence, and
  Third-Party Notices... begins with the program's own.
- Its installers are on that repository's release page from this version
  on, no longer beside the Python app's, and its version number is its
  own: a version of Slim no longer goes with the Python app's version of
  the same number. It still installs beside the Python app, and the two
  open the same project files.
- Nothing else is changed: the program works as 3.0.3 did.

## 3.0.3 (2026-12-11) - Find Objects: drop-downs and a Group list

Find Objects:
- Step 3 has a Group drop-down and a Find Objects button, in place of Find
  in Selected Group. Group lists the groups of the Layers panel, a group's
  own groups set in under it, each with its number of images; a group with
  no images is greyed. Choose one, then press Find Objects: the run looks
  at every image of that group, and of the groups in it, that is not fully
  labelled. The list starts at the group selected in the Layers panel, or
  at the only group with images; otherwise it says "Choose a group" and
  Find Objects waits for one. Ten rows show and more scroll. A group
  renamed, moved or removed after it was chosen has to be chosen again,
  and the window says so.
- Each step is a row of drop-downs. Square, Classes and Second look show
  what they are set to and open the boxes that set them; Weights and
  Training set are lists of what can be done; Options opens the training
  options; By class, on the detector's card, opens each class's scores. A
  line under Train says the training set's file and the options in use, or
  what is wrong with the file. The window is about a third shorter, and no
  taller for a project of many classes.
- On a screen too short for the window the three steps scroll, and the
  progress bar, Stop, the status line and Close stay in view at the foot.
- The status line names the group a run looks in: "Looking at 12 images in
  survey/pass 1...".

## 3.0.2 (2026-12-10) - Find Objects fixes

Find Objects:
- The window is set out in three steps: What to look for, Train the
  detector, and Find objects. The detector shows as a card: not trained,
  trained, or out of date (the labels or a setting changed since it was
  trained), when it was trained and on what, and its test scores in a
  table, a row a class when it knows two or more. The training options
  (the training set, the split, hard negatives, batch, epochs and mining)
  fold away under Training options, with a line saying what they are; they
  open by themselves when the training set cannot be used. Train and Find
  in Selected Group stand out, and Stop sits beside the progress bar.
- Mining now teaches the detector its most confident mistakes: each
  image keeps the 100 it was surest of, from every square looked at.
  Before, it kept the first 100 it met, square by square, and once an
  image had 100 its other squares were not looked at, so mining can take
  longer on images with many mistakes.
- Train is refused, and says why, when no labelled image has ground away
  from its labels to learn as background. Before, the detector learnt that
  everything is an object, scored perfectly on its test split, and then
  proposed hundreds of places on bare ground.
- A detector file made for another network (its numbers not 512 a place)
  is refused when it is loaded. Before, a run with one read past the end of
  its numbers.
- A detector file with a number too large for a whole number, or a second
  look of an impossible number of views or size, is refused as damaged.
- Picking out the proposals is many times faster on large images with many
  weak scores.
- Remembered settings that cannot be right are read as their defaults:
  "false" for the second look was taken as yes, a ratio or threshold that
  was not a number was kept, and a negative seed made every training fail.

## 3.0.1 (2026-12-10) - Find Objects

- **Labels > Find Objects...**, in a window of its own: a detector learns
  the classes from the labels made so far, then looks through the
  selected group's images that nobody has labelled. What it finds opens
  in Model Review, a proposal at a time, to be accepted as a label or
  ignored; an ignored proposal is kept and learnt as background the next
  time.
  - The square to look at, in metres, and the snippet's size in pixels,
    with a hint from the labelled images' ground size and the measured
    labels; a class with fewer than 10 labels cannot be learnt yet.
  - The training set, kept beside the project
    (`<project>.training-<m>m-<px>px.h5`), is brought up to date rather
    than cut again; Choose... uses another.
  - An image with any label counts as fully labelled: its ground away
    from the labels is learnt as having nothing on it.
  - Train learns on part of the snippets (70/15/15 by default, a linked
    object's views together) and gives the scores on those held back for
    the test; the rounds of mining teach it its own confident mistakes.
    The detector is kept beside the project (`<project>.detector.h5`)
    and read back the next time; Save Weights... and Load Weights... move
    it.
- The training set, the detector and the proposals file
  (`<project>.detections.json`) are the files GeoLabeller (the Python
  app) makes, so the work can go back and forth between the two.
- Like the rest of the learning, it needs nothing installed: ResNet18
  comes with the program and runs on the processor.
- Help > About > Third-Party Notices... also gives the notices of NumPy,
  Python and PyTorch: the learning has parts of them rewritten in C++, so
  that it draws the same numbers as the Python app.

## 3.0.0 (2026-12-08) - GeoLabeller Slim, released beside GeoLabeller

The C++ GeoLabeller is released as GeoLabeller Slim, beside GeoLabeller
(the Python app), under one version number: from this release on, both
installers are on every release page. It now does everything the Python
app does, reading imagery from GeoTIFF files only. It reads and writes the
same project files (format 5.3), so a project can go back and forth
between the two.

- **Labels > Snippet Editor...**, in a window of its own: the list with its
  Class and Show boxes, One per object and Classes differ; the Single view
  with zoom, Context, brightness and contrast, the label point and Move
  label; masks (Paint, Polygon, Wand, Grow, Shrink, Remove Specks, Fill
  Enclosed, Allow overlap, H to look under them); the heading, the size,
  the confidence rating, the review marks, the notes and the class of the
  whole object; the Grid view with its Orient and Review modes; the linked
  row with Unlink this view and All as. Every edit is one step of the main
  window's undo.
- **View > Snippet Panel** (Ctrl+B): every label's snippet, in a panel
  beside the map.
- **Labels > Suggest Confidence Ratings...**: a model learned from the
  ratings given suggests ratings for the rest; nothing goes into the
  project until accepted.
- **Labels > Model Review...**: a file of a model's confident mistakes, a
  chip at a time, with Details, Measure, the reference strip, Show on
  image and the chips' descriptions; Train on verdicts sorts what is left;
  Import to project makes the labels in one undo step and keeps each
  chip's note in the file.
- **Export > HDF5 Dataset...**, and **Export Object Snippets...** on a
  label's menu and an object's row: the training dataset, written or added
  to as the Python app does.
- Learning needs nothing installed. The model, ResNet18, comes with the
  program and runs on the processor; there is no choice of model.
- Help > Keyboard Shortcuts (F1) lists the Snippet Editor's and Model
  Review's keys, in up to four columns on a wide screen.
- The How-To guide has chapters for all of the above.
- On its first start it brings over what the Python app knows of you -
  your user name, the projects you opened lately, each dialog's folder,
  Import Options, the HDF5 export's last options, the Snippet Editor's
  sections and tools, the switches under View. From then on each keeps its
  own settings.
- It installs as "GeoLabeller Slim", in a folder of that name, beside the
  Python app: neither replaces the other. An installed C++ draft is
  upgraded in place. The installer asks for its licence to be accepted.

Fixed in both programs in 3.0.0 (found by comparing them step by step):

- Masks: the background's spread in a mask's statistics is right on an
  even background (it came out as rounding noise); Add Mask with the name
  of a mask that cannot be read picks that mask up; the statistics are
  brought up to date after Add Mask; choosing Orient or Measure in the
  middle of a paint stroke ends the stroke there and keeps it.
- HDF5 export: appending keeps another program's columns as they were; a
  refused append leaves the file as it was; a file holding other data and
  no snippet dataset, or a folder, is refused at once; an image that fails
  partway leaves nothing of itself in the file; the estimate counts
  nothing for an image smaller than a snippet; the negative split ratio is
  recorded only when negatives were split; the mask table made on an
  append takes the file's compression; an empty file is written as new;
  the last options are remembered after a restart; the finished message
  ends "...and N more" after five problems of a kind; an unreadable mask
  on a label that is only kept out of the negatives is left out and
  listed instead of failing the image.
- Model Review: the older Model Review memory a project may carry (from
  before 2.9.4) is kept when the project is saved, until Model Review has
  moved it into the review file; it used to be lost by a save made first.
  A note moved from it keeps the name of the file it came from, which
  Details shows. After an import where the label already there was kept,
  the chip's note names that label, not the one dropped. Add class refuses
  the name hard_negative, which the HDF5 export keeps for itself. Details
  shows names with <, > or & in them as they are, and lets go of the last
  chip's marks when a picture cannot be read.
- Suggest Confidence Ratings: the Class and Show boxes hold their choices
  before the first Train; "You rated 1 snippet here that is not in the
  project yet". The status line says "1 label rated" and "Confidence
  cleared for 1 label".
- The Snippet Panel's tooltip no longer says its tiles are raw source
  pixels: they are drawn with Display Settings.
- The Snippet Editor opens taller, so a linked label's snippet has room
  above the linked row.
- Import Options names Model Review's import among those it governs.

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
