#pragma once

// The trained detector's file, as the two apps share it: format 3 of the
// Python app's app/detection/model.py. It is kept beside the project
// (core/detections.h's detector_path); Labels > Find Objects > Save
// Weights... writes one anywhere and Load Weights... reads one back. A file
// written by either app opens in the other.
//
// Format 3 is HDF5:
//
//   attributes  mark "GeoLabeller detector", format 3, creator, network,
//               trained_at, metres, pixels, signature, training_set; and
//               classes, settings, counts, scores, report and check as
//               JSON text (json.dumps: one line, every character past
//               ASCII escaped)
//   detector/   mean, std (inputs); layer1_weight (256 x inputs),
//               layer1_bias (256), layer2_weight (outputs x 256),
//               layer2_bias (outputs) - float32, as h5py writes a numpy
//               array: contiguous, no filters
//   namer/      the same, and attributes classes (JSON), views, net_px -
//               only with a second look
//
// Numbers are written as Python's int and float are (int64, float64), text
// as h5py's str (variable-length UTF-8).
//
// Formats 1 and 2 were PyTorch's own files (torch.save, in a .detector.pt):
// only the Python app reads them. Slim names them and says how to bring
// one over: open it in GeoLabeller (Python) and save it again there.
//
// Every call into HDF5 is made under the library's one lock
// (h5_library.h).

#include <array>
#include <stdexcept>
#include <string>
#include <utility>

#include "core/detector_model.h"

namespace geolabeller::raster::detectorfile {

// The format an HDF5 detector file must say it is: formats 1 and 2 were
// PyTorch's (.detector.pt), never HDF5 (the Python app read an HDF5 file
// saying 1 or 2 as format 3 until 2026-12-09).
inline constexpr int kFormat = 3;
inline constexpr const char* kMark = "GeoLabeller detector";
// The network the descriptions the heads learnt from came from (the
// Python app's features.NETWORK; raster/training_set.h's kNetwork).
inline constexpr const char* kNetwork = "resnet18-imagenet-fp16";

// OSError: the file could not be opened, read or written; what() is h5py's
// words (or the system's).
class DetectorFileError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// FileNotFoundError: no file at the path (or a folder). what() is "no file
// C:\p\survey.detector.h5".
class DetectorFileMissing : public DetectorFileError {
public:
    using DetectorFileError::DetectorFileError;
};

// ValueError: the file is not a detector this version can use. what() is
// the Python app's words: "not a detector file", "not a detector file this
// version can read", "a damaged detector file (KeyError: ...)".
class DetectorFileRefused : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

// A detector of format 1 or 2 (PyTorch's file), which only the Python app
// reads. what() says so, and how to bring it over.
class OldDetectorFile : public DetectorFileRefused {
public:
    using DetectorFileRefused::DetectorFileRefused;
};

// What OldDetectorFile says.
inline constexpr const char* kOldFormatText =
    "a detector made by an older GeoLabeller (format 1 or 2, PyTorch's own "
    "file), which GeoLabeller Slim cannot read. Open it in GeoLabeller "
    "(Python) with Load Weights... and save it again with Save Weights...: "
    "the file it writes opens in both";

// save: ``model`` to ``path`` in format 3, whole or not at all - written
// to "<name>.tmp" beside it and put in its place. ``creator`` "" is
// "GeoLabeller Slim <version>"; an empty trained_at is now. std::
// invalid_argument for a model whose heads do not fit its classes,
// DetectorFileError when it cannot be written.
void save(const detection::DetectorModel& model, const std::string& path,
          const std::string& creator = "");

// load: the detector in the file at ``path``. DetectorFileMissing when
// there is no file; DetectorFileError when HDF5 cannot open it;
// OldDetectorFile for one of formats 1 and 2; DetectorFileRefused for
// anything else that is not a detector of format 3 (or one whose parts do
// not fit together).
detection::DetectorModel load(const std::string& path);

}  // namespace geolabeller::raster::detectorfile
