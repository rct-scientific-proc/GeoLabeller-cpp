#pragma once

// Test images from recipes, and what a GeoTIFF holds.
//
// The repository ignores *.tif, so no test image is committed. A fixture
// carries the recipe of each image instead (tests/oracle/raster_recipes.py
// says what a recipe is): the oracle wrote the image with rasterio, the
// tests write it here with GDAL, call for call as rasterio does, and
// describe() says what a file holds in the words the oracle used. A test
// first checks its own image against the oracle's description of it, so
// both programs are known to start from the same file.

#include <string>
#include <utility>
#include <vector>

#include "core/json.h"

namespace geolabeller::testing {

// A folder of this run for ``name`` ("optimize/src"), made on first use
// and gone when the run ends; each process has its own, so test cases run
// side by side do not meet. UTF-8, "/" separated, and not ASCII: every
// image is opened through a path no ANSI code page can hold.
std::string work_folder(const std::string& name);

// The recipe as a GeoTIFF under ``folder``; its path.
std::string write_image(const Json& recipe, const std::string& folder);

// What the GeoTIFF at ``path`` holds, field for field as
// raster_recipes.describe() says it: pixels and masks by SHA-256.
Json describe(const std::string& path);

// One band (1-based) of the file as numbers, row by row, at full size
// (``overview_level`` -1) or at one of its overview levels (from 0).
std::vector<double> band_values(const std::string& path, int band,
                                int overview_level, int* width, int* height);

// The oracle's digest of pixel values: SHA-256 of their little-endian
// bytes, every NaN counted as the one NaN. ``type_name`` is numpy's.
std::string digest(const void* values, size_t count,
                   const std::string& type_name);

// ``text`` with every token put in ("{SRC}" -> a folder), and back.
using Tokens = std::vector<std::pair<std::string, std::string>>;
std::string with_tokens(std::string text, const Tokens& tokens);
std::string as_tokens(std::string text, const Tokens& tokens);

// The files under ``folder``, relative and "/" separated, sorted.
std::vector<std::string> files_under(const std::string& folder);

// The differences between two JSON values, one line each ("" when none),
// numbers by value whatever their kind.
std::string differences(Json mine, const Json& theirs);

}  // namespace geolabeller::testing
