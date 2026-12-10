#pragma once

// GeoLabeller.exe --detect-check project.geolabel [options]: trains the
// detector on the project's labelled images, scans the images nobody has
// labelled, and says how well it did - through the app's own jobs
// (view/detection_session), as Labels > Find Objects... runs them. The C++
// counterpart of the Python app's research/detect_check.py, with its
// options and its printout, so the two can be set side by side:
//
//   --metres 32 --pixels 100 --threshold 0.5 --views 8 (0: no second look)
//   --mining 1 --ratio 10 --batch 64 --epochs 100 --split 70 15 15
//   --seed 0 --set file.h5 --truth truth.json --review out.json
//   --keep detector.h5      keep the trained detector in that file
//   --detector file.h5      scan with a detector kept before (by either
//                           app) without training: its own square and
//                           second look, this threshold

#include <string>
#include <vector>

namespace geolabeller::app {

// ``args``: what follows --detect-check. The exit code.
int detect_check(const std::vector<std::string>& args);

}  // namespace geolabeller::app
