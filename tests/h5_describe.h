#pragma once

// What an HDF5 file holds, said through the HDF5 library directly - not
// through the export's own reading code - in the words the oracle's
// h5_describe() (tests/oracle/make_h5_export_fixtures.py) uses: every
// dataset's type, shape, layout, chunks, filters, fill value and values
// (images and mask_pixels by SHA-256), every attribute, the links'
// character sets and the superblock's version.

#include <string>

#include "core/json.h"

namespace geolabeller::testing {

// null when the file cannot be opened as HDF5.
Json h5_describe(const std::string& path);

}  // namespace geolabeller::testing
