# Release notes waiting for a version

The section below goes into [RELEASE_NOTES.md](RELEASE_NOTES.md), at the top,
under the version chosen at the final review (`## X.Y.Z (date) - ...`),
with VERSION in CMakeLists.txt and python/VERSION to match. Then this file
is deleted. Two endings are written: one for a draft beside the Python app,
one for the release that takes its place (`build_msi.ps1 -TakeOver`).

---

The Snippet Editor, Suggest Confidence Ratings, Model Review with its
learning, and the HDF5 export are in the C++ app. It now does everything
the Python app does but Find Candidates (removed from the Python app in
2.11.3) and imagery other than GeoTIFF.

- **Labels > Snippet Editor...**, in a window of its own: the list with its
  Class and Show boxes, One per object and Classes differ; the Single view
  with zoom, Context, brightness and contrast, the label point and Move
  label; masks (Paint, Polygon, Wand, Grow, Shrink, Remove Specks, Fill
  Enclosed, Allow overlap, H to look under them); the heading, the size,
  the confidence rating, the review marks, the notes and the class of the
  whole object; the Grid view with its Orient and Review modes; the linked
  row with Unlink this view and All as. Every edit is one step of the main
  window's undo.
- **View > Snippet Panel** (Ctrl+B): every label as the exports write it, in
  a panel beside the map.
- **Labels > Suggest Confidence Ratings...**: a model learned from the
  ratings given suggests ratings for the rest; nothing goes into the
  project until accepted.
- **Labels > Model Review...**: the model team's file of confident mistakes,
  a chip at a time, with Details, Measure, the reference strip, Show on
  image and the chips' descriptions; Train on verdicts sorts what is left;
  Import to project makes the labels in one undo step and keeps each chip's
  note in the file.
- **Export > HDF5 Dataset...**, and **Export Object Snippets...** on a label's
  menu and an object's row: the training dataset, written or added to as
  the Python app does.
- Learning needs nothing installed. The model, ResNet18, comes with the
  program and runs on the processor; there is no choice of model.
- Help > Keyboard Shortcuts (F1) lists the Snippet Editor's and Model
  Review's keys, in up to four columns on a wide screen.
- The How-To guide has chapters for all of the above.

Ending for a draft beside the Python app:

- On its first start the draft brings over what the Python app knows of
  you - your user name, the projects you opened lately, each dialog's
  folder, Import Options, the Snippet Editor's sections and tools, the
  switches under View. From then on each keeps its own settings.

Ending for the release that takes the Python app's place:

- This is GeoLabeller rewritten in C++. Installing it replaces the Python
  app, and your settings come with you: your user name, the projects you
  opened lately, each dialog's folder, Import Options, the Snippet Editor's
  sections and tools, the switches under View.
- Projects are the same files (format 5.3). A project saved by a release
  before 2.9.4 is opened and saved once in a Python release first.
- Imagery is read from GeoTIFF files only.
