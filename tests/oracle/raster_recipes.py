"""Test images from recipes, and what a GeoTIFF holds, for the raster oracles.

The repository ignores *.tif, so no test image is committed. An image is a
recipe instead - a small dict, kept in a fixture's JSON - that this module
writes with rasterio (as the app's users' files are written) and that the
C++ tests write with GDAL from the same recipe (cpp/tests/raster_fixture.h).
``describe`` is what both sides say a file holds, pixels by SHA-256: the C++
tests first check their own image against the oracle's description of it,
so both programs are known to start from the same file.

A recipe:

  name        file name, may sit in a sub-folder ("msk/ortho.tif")
  width, height, bands, dtype (numpy's name)
  crs         "EPSG:32618", or None
  transform   [a, b, c, d, e, f] (rasterio's order), or None
  options     creation options as rasterio takes them (compress, tiled...)
  nodata      a number, "nan", or absent
  pattern     the pixels, by whole-number arithmetic both programs do alike:
                ramp      (c*kx + r*ky + b*kb + (c*r) % kd) % mod + offset
                noise     a hash of (band, row, column) % mod + offset
                index     r * width + c: every pixel holds its own place
                constant  value
              "scale": [num, den] then makes it v * num / den
  patches     rectangles set afterwards: bands (1-based; absent = all),
              rows [r0, r1), cols [c0, c1), value (a number, "nan", "inf",
              "-inf")
  colormap    [[r, g, b, a], ...] for band 1, by index
  mask        {"internal": bool, "patches": [...]}: a mask band, 255 but
              for its patches
  tags, band_tags, descriptions, scales, offsets, units
  overviews   {"factors": [...], "resampling": "average"}
  late_tags   tags written by opening the finished file again
"""
import contextlib
import hashlib
from pathlib import Path

import numpy as np
import rasterio
from affine import Affine
from rasterio.enums import Resampling

SPECIAL = {"nan": np.nan, "inf": np.inf, "-inf": -np.inf}


def number(value):
    return SPECIAL[value] if isinstance(value, str) else value


def _plane(recipe, band):
    """One band (1-based) of the recipe's pattern, as float64."""
    height, width = recipe["height"], recipe["width"]
    r, c = np.mgrid[0:height, 0:width].astype(np.int64)
    p = recipe["pattern"]
    kind = p["kind"]
    if kind == "ramp":
        v = ((c * p["kx"] + r * p["ky"] + band * p["kb"]
              + (c * r) % p["kd"]) % p["mod"] + p["offset"])
    elif kind == "noise":
        mask = np.uint64(0xFFFFFFFF)
        x = ((c.astype(np.uint64) * np.uint64(73856093))
             ^ (r.astype(np.uint64) * np.uint64(19349663))
             ^ np.uint64(band * 83492791 + p["seed"]))
        x &= mask
        x = (x * np.uint64(2654435761) + np.uint64(12345)) & mask
        x ^= x >> np.uint64(13)
        x = (x * np.uint64(1274126177)) & mask
        x ^= x >> np.uint64(16)
        v = (x % np.uint64(p["mod"])).astype(np.int64) + p["offset"]
    elif kind == "index":
        v = r * width + c
    elif kind == "constant":
        v = np.full((height, width), p["value"], dtype=np.int64)
    else:
        raise ValueError(kind)
    out = v.astype(np.float64)
    if "scale" in p:
        out = out * float(p["scale"][0]) / float(p["scale"][1])
    return out


def _patch(array, patches, bands):
    """``array`` (bands, h, w) with the recipe's rectangles set."""
    for patch in patches or []:
        r0, r1 = patch["rows"]
        c0, c1 = patch["cols"]
        for band in patch.get("bands") or range(1, bands + 1):
            array[band - 1, r0:r1, c0:c1] = number(patch["value"])


def pixels(recipe):
    """The recipe's pixels: (bands, h, w) in its dtype."""
    bands = recipe["bands"]
    data = np.stack([_plane(recipe, b) for b in range(1, bands + 1)])
    _patch(data, recipe.get("patches"), bands)
    with np.errstate(invalid="ignore"):
        return data.astype(recipe["dtype"])


def write_image(recipe, folder) -> str:
    """The recipe as a GeoTIFF under ``folder``; its path, "/" separated."""
    path = Path(folder) / recipe["name"]
    path.parent.mkdir(parents=True, exist_ok=True)
    data = pixels(recipe)
    profile = dict(driver="GTiff", width=recipe["width"],
                   height=recipe["height"], count=recipe["bands"],
                   dtype=recipe["dtype"])
    profile.update(recipe.get("options") or {})
    if recipe.get("crs"):
        profile["crs"] = recipe["crs"]
    if recipe.get("transform"):
        profile["transform"] = Affine(*recipe["transform"])
    if recipe.get("nodata") is not None:
        profile["nodata"] = number(recipe["nodata"])
    mask = recipe.get("mask")
    env = (rasterio.Env(GDAL_TIFF_INTERNAL_MASK=bool(mask["internal"]))
           if mask else contextlib.nullcontext())
    with env, rasterio.open(path, "w", **profile) as dst:
        dst.write(data)
        if recipe.get("colormap"):
            dst.write_colormap(1, {i: tuple(entry) for i, entry
                                   in enumerate(recipe["colormap"])})
        if mask:
            valid = np.full((1, recipe["height"], recipe["width"]), 255.0)
            _patch(valid, mask.get("patches"), 1)
            dst.write_mask(valid[0].astype(np.uint8))
        if recipe.get("tags"):
            dst.update_tags(**recipe["tags"])
        for band, tags in enumerate(recipe.get("band_tags") or [], start=1):
            if tags:
                dst.update_tags(band, **tags)
        if recipe.get("descriptions"):
            dst.descriptions = recipe["descriptions"]
        if recipe.get("scales"):
            dst.scales = recipe["scales"]
        if recipe.get("offsets"):
            dst.offsets = recipe["offsets"]
        if recipe.get("units"):
            dst.units = recipe["units"]
        if recipe.get("overviews"):
            dst.build_overviews(
                list(recipe["overviews"]["factors"]),
                Resampling[recipe["overviews"]["resampling"]])
    if recipe.get("late_tags"):
        with rasterio.open(path, "r+") as dst:
            dst.update_tags(**recipe["late_tags"])
    return path.as_posix()


def _digest(array) -> str:
    """SHA-256 of an array's values, little-endian, row by row; every NaN
    counted as the one NaN, whatever its bits."""
    array = np.ascontiguousarray(array)
    if array.dtype.kind == "f":
        array = array.copy()
        array[np.isnan(array)] = np.nan
    return hashlib.sha256(
        array.astype(array.dtype.newbyteorder("<")).tobytes()).hexdigest()


def _value(value):
    """A number for JSON: NaN and the infinities as text."""
    if value is None:
        return None
    value = float(value)
    if value != value:
        return "nan"
    if value in (np.inf, -np.inf):
        return "inf" if value > 0 else "-inf"
    return value


SAMPLE_SPOTS = ((0.0, 0.0), (0.5, 0.5), (0.999, 0.25), (0.3, 0.999),
                (0.13, 0.71), (0.999, 0.999))


def describe(path) -> dict:
    """What the GeoTIFF at ``path`` holds, as the C++ tests' describe()
    says it too (cpp/tests/raster_fixture.h): same fields, same order."""
    with rasterio.open(path) as src:
        out = {
            "width": src.width, "height": src.height, "count": src.count,
            "dtypes": list(src.dtypes),
            "transform": list(src.transform.to_gdal()),
            "crs": src.crs.to_wkt() if src.crs else None,
            "nodata": [_value(v) for v in src.nodatavals],
            "colorinterp": [ci.name for ci in src.colorinterp],
            "mask_flags": [int(sum(int(f) for f in flags))
                           for flags in src.mask_flag_enums],
            "blocks": [list(shape) for shape in src.block_shapes],
            "structure": dict(sorted(
                src.tags(ns="IMAGE_STRUCTURE").items())),
            "tags": dict(sorted(src.tags().items())),
            "band_tags": [dict(sorted(src.tags(b).items()))
                          for b in src.indexes],
            "rio_overview": dict(sorted(
                src.tags(ns="rio_overview").items())),
            "descriptions": list(src.descriptions),
            "scales": list(src.scales),
            "offsets": list(src.offsets),
            "units": list(src.units),
        }
        colormaps = []
        for band in src.indexes:
            try:
                entries = src.colormap(band)
            except ValueError:
                entries = None
            colormaps.append(None if entries is None else
                             [list(entries[i]) for i in sorted(entries)])
        out["colormaps"] = colormaps
        data = src.read()
        out["pixels"] = [_digest(data[b]) for b in range(src.count)]
        out["samples"] = [
            [_value(data[b, int(fy * (src.height - 1)),
                         int(fx * (src.width - 1))])
             for b in range(src.count)]
            for fx, fy in SAMPLE_SPOTS]
        out["mask"] = _digest(src.read_masks(1))
        levels = len(src.overviews(1))
    overviews = []
    for level in range(levels):
        with rasterio.open(path, overview_level=level) as ovr:
            data = ovr.read()
            overviews.append({
                "size": [ovr.width, ovr.height],
                "pixels": [_digest(data[b]) for b in range(ovr.count)],
                "mask": _digest(ovr.read_masks(1))})
    out["overviews"] = overviews
    return out
