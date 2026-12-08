#pragma once

// Turning a drawn line into a label's two orientations, and a line into
// metres. The C++ counterpart of the Python app's app/orientation_math.py.
//
// The user drags start -> end across a snippet. That vector gives
//
// - the principal angle: the unit-circle angle of the vector in stored
//   pixel space, radians in (-pi, pi]. x is +column, y is UP the image
//   (-row): rightward along a row is 0, straight up is +pi/2, top right
//   to bottom left about -3*pi/4.
// - the true heading: degrees clockwise from TRUE north in [0, 360). Both
//   ends are taken to the ground through the image's georeferencing and
//   the heading is the geodesic's, so it is true north, not grid north.
// - the ground length: metres on the WGS84 ellipsoid, the same geodesic.
//
// Positions are (column, row) in the image's own pixels, fractions
// allowed, as a label stores them.

#include <optional>

#include "core/geo.h"
#include "core/project.h"

namespace geolabeller {

// Can a position in ``crs`` be taken to latitude and longitude? False for
// no CRS and for one with no route to WGS84 (a LOCAL_CS site grid).
bool crs_has_ground(const CrsKey& crs);

// The angle of the start -> end vector in pixel space, radians in
// (-pi, pi]. nullopt for a vector without length: a click without a drag
// has no direction and must not be stored as one.
std::optional<double> principal_angle_rad(double col_start, double row_start,
                                          double col_end, double row_end);

// The pixel-space angle on ``image`` that matches a true-north heading at
// ``place``: how a heading drawn on one linked label is carried to a label
// of the same object on another image. Walks ten metres along the heading
// and takes the angle between the two ends' pixels. Where that walk
// crosses the 180th meridian and lands on the far side of the world (in
// the image's coordinates, as the Python app reads them), the same walk
// backwards, ending at ``place``, is taken instead (Python 2.11.7). nullopt
// without a heading, without a place to walk from, or on an image that
// cannot say where a place falls.
std::optional<double> pixel_angle_from_heading(
    std::optional<double> heading_deg, std::optional<LatLon> place,
    const ImageEntry& image);

// True-north heading of the start -> end vector, degrees clockwise in
// [0, 360). nullopt on an image without georeferencing, and for a vector
// with no length on the ground.
std::optional<double> true_heading_deg(double col_start, double row_start,
                                       double col_end, double row_end,
                                       const ImageEntry& image);

// Ground length of the start -> end line in metres. nullopt on an image
// without georeferencing - pixels alone have no metres to give - and for a
// line without length.
std::optional<double> ground_length_m(double col_start, double row_start,
                                      double col_end, double row_end,
                                      const ImageEntry& image);

}  // namespace geolabeller
