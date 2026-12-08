"""Pixels as the Python app draws them, for the C++ raster library to match.

    ../python/.venv/Scripts/python.exe tests/oracle/make_display_fixtures.py

Writes small GeoTIFFs of every kind the display path tells apart (8-bit,
16-bit, float with NaN and infinities, a nodata value, an alpha band, a
fourth band GDAL only calls alpha, a mask band, a colour table, files with
and without overviews) into tests/fixtures/display/, and with them what
the app's own functions make of each:

  manifest.json   the files, their per-band stretch tables and limits, how
                  each tells data from no data, and the display cases
  expected.bin    the RGBA bytes of every case, one after another

A case is a window of a file read at a size through Display Settings. The
expected picture is put together from the app's functions exactly as its
tile reader does (app/tile_reader.py read_tile) without the reprojection,
which the C++ map does not do: the bands chosen, snippets.no_data, the
file's stretch, the colour table; no data is transparent black. Where the
app has a function for the whole thing (display_settings.display_rgb) the
two are checked against each other here, pixel for pixel.
"""
import hashlib
import json
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

import numpy as np                                          # noqa: E402
import rasterio                                             # noqa: E402
from rasterio.enums import ColorInterp, Resampling          # noqa: E402
from rasterio.transform import from_origin                  # noqa: E402
from rasterio.windows import Window                         # noqa: E402

from app import display_settings as D                       # noqa: E402
from app import snippets as S                               # noqa: E402
from app.canvas import data_fraction                        # noqa: E402

OUT = CPP / "tests" / "fixtures" / "display"
OUT.mkdir(parents=True, exist_ok=True)
for old in OUT.iterdir():
    old.unlink()

rng = np.random.default_rng(20261207)
TRANSFORM = from_origin(500000.0, 4649776.0, 0.5, 0.5)
CRS = "EPSG:32633"


def grid(height, width):
    rows, cols = np.mgrid[0:height, 0:width]
    return rows.astype(np.float64), cols.astype(np.float64)


def write(name, data, *, nodata=None, colormap=None, alpha=None, mask=None,
          overviews=(), photometric=None, compress="deflate", tiled=False):
    """``data``: (bands, h, w). Returns the file's path."""
    path = OUT / name
    bands, height, width = data.shape
    profile = dict(driver="GTiff", width=width, height=height, count=bands,
                   dtype=data.dtype, crs=CRS, transform=TRANSFORM,
                   compress=compress)
    if data.dtype.itemsize > 1:
        profile["predictor"] = 3 if data.dtype.kind == "f" else 2
    if nodata is not None:
        profile["nodata"] = nodata
    if photometric:
        profile["photometric"] = photometric
    if alpha is not None:
        profile["alpha"] = alpha
    if tiled:
        profile.update(tiled=True, blockxsize=256, blockysize=256)
    env = {"GDAL_TIFF_INTERNAL_MASK": "YES"} if mask is not None else {}
    with rasterio.Env(**env):
        with rasterio.open(path, "w", **profile) as dst:
            dst.write(data)
            if colormap is not None:
                dst.write_colormap(1, colormap)
            if mask is not None:
                dst.write_mask(mask)
            if overviews:
                dst.build_overviews(list(overviews), Resampling.average)
    return path


def make_files():
    files = {}
    r, c = grid(150, 200)
    rgb = np.stack([(c * 1.2 + r * 0.3) % 256, (r * 1.7 + 40) % 256,
                    (c + r) * 0.7 % 256]).astype(np.uint8)
    files["rgb8.tif"] = write("rgb8.tif", rgb, photometric="RGB")

    r, c = grid(90, 130)
    files["gray8.tif"] = write(
        "gray8.tif", ((c * 2 + r * 3) % 256).astype(np.uint8)[None])

    # A nodata value on every band, a collar where every band holds it,
    # and pixels inside where only one band does (dark water: data).
    r, c = grid(140, 180)
    u16 = np.stack([1000 + c * 20 + r * 3, 800 + r * 25 + c,
                    1500 + (c - r) * 9 + 2000]).astype(np.uint16)
    u16 += rng.integers(0, 40, u16.shape, dtype=np.uint16)
    u16[:, :12, :] = 0
    u16[:, :, -9:] = 0
    u16[0, 40:60, 50:90] = 0            # the first band alone
    u16[2, 70:75, 20:30] = 0
    files["u16_nodata.tif"] = write("u16_nodata.tif", u16, nodata=0)

    r, c = grid(120, 160)
    f32 = (np.sin(c / 11.0) * 40 + np.cos(r / 7.0) * 25 + c * 0.5
           ).astype(np.float32)[None].copy()
    f32[0, 10:30, 20:50] = np.nan
    f32[0, 60, 70] = np.inf
    f32[0, 61, 71] = -np.inf
    f32[0, 100:, :] = np.nan
    files["f32_nan.tif"] = write("f32_nan.tif", f32)

    f2 = np.stack([c * 0.01 + r * 0.002, np.sqrt(c + r) * 0.05]
                  ).astype(np.float32)
    f2[:, :15, :] = -9999.0
    f2[0, 50:55, 60:66] = -9999.0       # one band alone: data
    files["f32_nodata.tif"] = write("f32_nodata.tif", f2, nodata=-9999.0)

    r, c = grid(100, 120)
    rgba = np.stack([(c * 2) % 256, (r * 2) % 256, (c + r) % 256,
                     np.full(c.shape, 255)]).astype(np.uint8)
    rgba[3, :, :10] = 0
    rgba[3, 80:, :] = 0
    rgba[3, 40:44, 50:54] = 0
    files["rgba8.tif"] = write("rgba8.tif", rgba, photometric="RGB",
                               alpha="YES")

    # An alpha band that a declared nodata value hides from GDAL's flags.
    files["rgba8_nodata.tif"] = write("rgba8_nodata.tif", rgba,
                                      photometric="RGB", alpha="YES",
                                      nodata=0)

    # Four bands of data written with GDAL's defaults: the fourth is
    # tagged alpha, and is not one.
    nir = np.stack([(c * 2) % 256, (r * 2) % 256, (c + r) % 256,
                    (c * 3 + r) % 256]).astype(np.uint8)
    nir[3, 10:90, 10:70] = 0            # water in the near infrared
    nir[3, 0:16, 104:120] = 255         # and a saturated corner
    files["rgbnir8.tif"] = write("rgbnir8.tif", nir, photometric="RGB",
                                 alpha="YES")

    mask = np.full((100, 120), 255, dtype=np.uint8)
    mask[:, 100:] = 0
    mask[:8, :] = 0
    files["mask8.tif"] = write("mask8.tif", rgba[:3], photometric="RGB",
                               mask=mask)

    classes = ((c // 13 + r // 11) % 7).astype(np.uint8)
    classes[:6, :] = 255
    colormap = {0: (0, 0, 0, 255), 1: (220, 30, 30, 255), 2: (30, 200, 60, 255),
                3: (40, 80, 230, 255), 4: (240, 220, 40, 255),
                5: (160, 60, 200, 255), 6: (250, 250, 250, 255)}
    files["palette8.tif"] = write("palette8.tif", classes[None], nodata=255,
                                  colormap=colormap)

    r, c = grid(1050, 1300)
    big = (2000 + 900 * np.sin(c / 97.0) + 600 * np.cos(r / 61.0)
           + ((c // 8 + r // 8) % 3)).astype(np.uint16)[None]
    files["u16_overviews.tif"] = write(
        "u16_overviews.tif", big, overviews=(2, 4), tiled=True)

    r, c = grid(1040, 1100)
    bigf = (np.round(np.sin(c / 83.0) * np.cos(r / 47.0) * 400.0) / 32.0
            ).astype(np.float32)[None].copy()
    bigf[0, 300:340, 500:900] = np.nan
    files["f32_large.tif"] = write("f32_large.tif", bigf, tiled=True)

    r, c = grid(80, 110)
    i16 = np.stack([(c * 30 - r * 12) - 500 + b * 211 + (c * r) % (b + 3)
                    for b in range(5)]).astype(np.int16)
    files["i16_5band.tif"] = write("i16_5band.tif", i16)

    water = np.stack([(c * 2) % 256, (r * 2 + 10) % 256, (c + r) % 256]
                     ).astype(np.uint8)
    water[:, :7, :] = 0
    water[0, 30:50, 40:80] = 0          # red alone is 0: water, not a hole
    files["rgb8_nodata.tif"] = write("rgb8_nodata.tif", water, nodata=0,
                                     photometric="RGB")

    f64 = (c * 1e3 + r * 7.5 + 0.125).astype(np.float64)[None].copy()
    f64[0, :, 100:] = -1.7976931348623157e308
    files["f64_sentinel.tif"] = write("f64_sentinel.tif", f64,
                                      nodata=-1.7976931348623157e308)

    flat = np.full((1, 40, 50), 7, dtype=np.uint16)
    flat[0, 5, 5] = 9000                # a rare bright pixel on a flat field
    files["u16_flat.tif"] = write("u16_flat.tif", flat)
    return files


def settings_cases(count):
    cases = [D.DisplaySettings()]
    if count >= 3:
        cases.append(D.DisplaySettings(bands=(3, 2, 1)))
        cases.append(D.DisplaySettings(bands=(2, 2, 1)))
    cases.append(D.DisplaySettings(mode=D.MODE_SINGLE, band=min(2, count)))
    cases.append(D.DisplaySettings(
        stretch=D.Stretch(D.STRETCH_PERCENTILE, 5.0, 95.0)))
    cases.append(D.DisplaySettings(
        stretch=D.Stretch(D.STRETCH_RANGE, 100.0, 2000.0)))
    cases.append(D.DisplaySettings(
        stretch=D.Stretch(D.STRETCH_RANGE, 0.0, 1.0)))
    cases.append(D.DisplaySettings(palette=False))
    if count >= 5:
        cases.append(D.DisplaySettings(bands=(5, 4, 9)))
    return cases


def windows_for(width, height):
    out = [((0, 0, width, height), (min(width, 64), min(height, 48)))]
    w, h = min(width, 40), min(height, 30)
    out.append(((min(width // 3, width - w), min(height // 4, height - h),
                 w, h), (w, h)))
    out.append(((0, 0, w, h), (w, h)))
    out.append(((width - w, height - h, w, h), (w, h)))
    out.append(((width // 5, height // 5, min(width // 2, 96),
                 min(height // 2, 64)), (24, 16)))
    return out


# Windows that hold nothing but no data, by each way a file can say so.
ALL_EMPTY = {
    "f32_nan.tif": [((0, 100, 40, 20), (40, 20))],
    "palette8.tif": [((0, 0, 40, 6), (40, 6))],
    "rgba8.tif": [((0, 80, 30, 20), (30, 20))],
    "mask8.tif": [((100, 0, 20, 30), (20, 30))],
    "u16_nodata.tif": [((0, 0, 12, 40), (12, 40))],
    "f64_sentinel.tif": [((100, 10, 10, 30), (5, 15))],
}


def tile_picture(src, window, out_shape, display):
    """(rgba, result) as the tile reader makes it, without the warp."""
    out_h, out_w = out_shape
    scaling = S.cached_band_scaling(src, display.stretch)
    rgba = np.zeros((out_h, out_w, 4), dtype=np.uint8)
    band = D.paletted_band(display, src)
    if band is not None:
        values = src.read(band, window=window, out_shape=out_shape)
        empty = S.no_data(src, values, [band], window=window)
        values = values.astype(np.float64)
        if empty is not None:
            values[empty] = np.nan
        rgba[:, :, :3] = D.palette_rgb(values, D.colour_table(src, band))
    else:
        chosen = display.source_bands(src.count)
        planes = {index: src.read(index, window=window, out_shape=out_shape)
                  for index in dict.fromkeys(chosen)}
        empty = S.no_data(src, list(planes.values()), list(planes),
                          window=window)
        for channel, index in enumerate(chosen):
            plane = S.apply_band_stretch(planes[index], scaling, index - 1)
            if np.issubdtype(plane.dtype, np.floating):
                plane = np.nan_to_num(plane, nan=0.0, posinf=255.0,
                                      neginf=0.0)
            rgba[:, :, channel] = np.clip(plane, 0, 255).astype(np.uint8)
    if empty is None:
        rgba[:, :, 3] = 255
    else:
        rgba[empty] = 0
        rgba[:, :, 3] = np.where(empty, 0, 255)
    if empty is not None and bool(empty.all()):
        return rgba, "empty"
    return rgba, "drawn"


def check_against_display_rgb(src, window, display, rgba, result):
    """At full size the app has one function for the same picture."""
    scaling = S.cached_band_scaling(src, display.stretch)
    theirs = D.display_rgb(src, window, src.nodata, scaling, display)
    if theirs is None:
        assert result == "empty", "display_rgb says empty, the tile does not"
        return
    data = rgba[:, :, 3] > 0
    assert np.array_equal(rgba[:, :, :3][data], theirs[data]), \
        "the tile picture and display_rgb differ"


def validity_of(src):
    validity = S._file_validity(src)
    if validity is None:
        return {"kind": "none"}
    how, what = validity
    if how == "nodata":
        return {"kind": "nodata",
                "values": [None if v != v else repr(float(v)) for v in what]}
    return {"kind": how, "band": int(what)}


def main():
    files = make_files()
    blob = bytearray()
    manifest = {"files": [], "cases": []}
    for name, path in files.items():
        with rasterio.open(path) as src:
            entry = {"name": name, "width": src.width, "height": src.height,
                     "bands": src.count, "dtype": str(src.dtypes[0]),
                     "validity": validity_of(src),
                     "told_from_bands": bool(S.told_from_bands(src))}
            table = S.cached_band_quantiles(src)
            if table is not None:
                entry["quantiles"] = {"offset": len(blob),
                                      "bands": int(table.shape[0])}
                blob += table.astype("<f4").tobytes()
            entry["scalings"] = []
            for stretch in (D.DEFAULT_STRETCH,
                            D.Stretch(D.STRETCH_PERCENTILE, 5.0, 95.0),
                            D.Stretch(D.STRETCH_PERCENTILE, 0.0, 100.0),
                            D.Stretch(D.STRETCH_PERCENTILE, 49.96, 50.04),
                            D.Stretch(D.STRETCH_RANGE, 100.0, 2000.0)):
                scaling = S.cached_band_scaling(src, stretch)
                entry["scalings"].append({
                    "stretch": stretch.to_dict(),
                    "lows": None if scaling is None else
                    [repr(float(v)) for v in scaling[0]],
                    "highs": None if scaling is None else
                    [repr(float(v)) for v in scaling[1]]})
            sampled = D.sampled_values(src)
            entry["sampled"] = {
                "describe": sampled.describe(),
                "suggested": list(sampled.suggested_range())}
            table = D.colour_table(src, 1)
            entry["colour_table"] = (None if table is None
                                     else table.tolist())
            entry["legend"] = [[v, list(colour), share] for v, colour, share
                               in D.colour_table_legend(src, 1)]
            scaling = S.cached_band_scaling(src, D.DEFAULT_STRETCH)
            entry["histograms"] = [
                D.band_histogram(src, band, scaling).tolist()
                for band in range(1, min(src.count, 2) + 1)]
            manifest["files"].append(entry)

            for (x, y, w, h), (out_w, out_h) in (
                    windows_for(src.width, src.height)
                    + ALL_EMPTY.get(name, [])):
                window = Window(x, y, w, h)
                for display in settings_cases(src.count):
                    rgba, result = tile_picture(src, window, (out_h, out_w),
                                                display)
                    if (out_w, out_h) == (w, h):
                        check_against_display_rgb(src, window, display,
                                                  rgba, result)
                    fraction = data_fraction(rgba)
                    manifest["cases"].append({
                        "file": name, "window": [x, y, w, h],
                        "out": [out_w, out_h],
                        "settings": display.to_dict(),
                        "result": result,
                        "offset": len(blob),
                        "sha256": hashlib.sha256(rgba.tobytes()).hexdigest(),
                        "fraction": None if fraction is None
                        else [repr(v) for v in fraction]})
                    blob += rgba.tobytes()

    (OUT / "expected.bin").write_bytes(bytes(blob))
    (OUT / "manifest.json").write_text(json.dumps(manifest, indent=1),
                                       encoding="utf-8")
    drawn = sum(1 for c in manifest["cases"] if c["result"] == "drawn")
    print(f"{len(files)} files, {len(manifest['cases'])} cases "
          f"({drawn} drawn), {len(blob) / 1e6:.1f} MB expected")
    size = sum(p.stat().st_size for p in OUT.iterdir())
    print(f"fixture folder: {size / 1e6:.1f} MB")


main()
