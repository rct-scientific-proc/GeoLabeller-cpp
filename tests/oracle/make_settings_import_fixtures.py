"""What the Python app's settings look like in the registry, for the C++
app's first-start import (core/settings_import, decision 7).

Run from the repository root with the app's own environment, on Windows:

    ../python/.venv/Scripts/python.exe tests/oracle/make_settings_import_fixtures.py

It writes tests/fixtures/settings_import/sessions.json. The file is
committed, so a C++ test run needs no Python.

Each session writes settings the way the Python app does: through its own
setters where they are plain functions (identity.set_user,
duplicates.set_policy / set_distance_px, hover_snippet.set_hover_px /
set_north_up, recent.remember_dir / remember_project,
class_order.save_order, h5_export.save_last_options), and otherwise with the Python types its windows
pass to setValue (read off the source: "true"/"false" strings for the
cycling and Labels menu switches, bool for the Snippet Editor's, int for
spin boxes, float for the distances). Its QSettings is pointed at a
throwaway registry key instead of HKCU\\Software\\GeoLabeller\\GeoLabeller:
settings_scope builds every QSettings from ORGANISATION and APPLICATION,
so this never touches the user's own. Some sessions add what the import
must leave behind (saved geometry, the removed detector's keys, a list
with an empty entry, which QSettings stores as bytes) and odd values
(None, "@" at the start, a word where a number belongs, a negative int);
the last ones write one text to every key of a type (" 12", "1e3", "inf"
to the numbers, "True", "yes" to the switches).

For each session it records the key's values as the registry holds them
(type and bytes, read with RegQueryValueExW, so the C++ test can put back
exactly what QSettings wrote), what a reader should find there (winreg's
reading of them), and the C++ settings the import should make. Then it
deletes the throwaway key.
"""
import ctypes
import json
import math
import os
import re
import random
import sys
import tempfile
import winreg
from ctypes import wintypes
from pathlib import Path

os.environ.pop("GEOLABELLER_SETTINGS_DIR", None)
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = next(p / "python" for p in CPP.parents
            if (p / "python" / "app").is_dir())
sys.path.insert(0, str(ROOT))

import app  # noqa: E402,F401 - the C++ runtime before PyQt5
from PyQt5.QtWidgets import QApplication                    # noqa: E402

_qt = QApplication.instance() or QApplication(sys.argv)

from app import settings_scope                              # noqa: E402

# The throwaway key: HKCU\Software\GeoLabellerCppOracle\SettingsImport.
ORGANISATION = "GeoLabellerCppOracle"
APPLICATION = "SettingsImport"
settings_scope._folder = None
settings_scope.ORGANISATION = ORGANISATION
settings_scope.APPLICATION = APPLICATION
BASE = rf"Software\{ORGANISATION}\{APPLICATION}"

from app import duplicates, hover_snippet, identity, recent  # noqa: E402
from app import h5_export                                    # noqa: E402
from app.model_review import class_order                    # noqa: E402

OUT = CPP / "tests" / "fixtures" / "settings_import"
OUT.mkdir(parents=True, exist_ok=True)

# The Python key, the C++ key, and the type the C++ app reads it as - as
# the C++ code names them (src/core/settings_import.cpp has its own copy:
# this one is the oracle's).
BROUGHT = {
    "identity/user": ("user/name", "text"),
    "recent/projects": ("recent/projects", "strings"),
    "recent/dir/project": ("recent/project_dir", "text"),
    "recent/dir/imagery": ("recent/image_dir", "text"),
    "recent/dir/export": ("recent/export_dir", "text"),
    "recent/dir/review": ("recent/review_dir", "text"),
    "view/pixel_values": ("view/pixel_values", "flag"),
    "view/label_markers": ("view/label_markers", "text"),
    "view/hover_snippet_px": ("view/hover_snippet_px", "number"),
    "view/hover_snippet_north_up": ("view/hover_snippet_north_up", "flag"),
    "cycle/stop_at_objects": ("cycle/stop_at_objects", "flag"),
    "cycle/link_to_stop": ("cycle/link_to_stop", "flag"),
    "labels/warn_move_other_image": ("labels/warn_move_other_image", "flag"),
    "import/duplicate_policy": ("import/duplicate_policy", "text"),
    "import/duplicate_px": ("import/duplicate_px", "number"),
    "clean/distance_px": ("clean/distance_px", "number"),
    "clean/chip_px": ("clean/chip_px", "number"),
    "clean/classes": ("clean/classes", "text"),
    "clean/include_linked": ("clean/include_linked", "flag"),
    "snippet_editor/view": ("snippet_editor/view", "number"),
    "snippet_editor/sections_off": ("snippet_editor/sections_off", "text"),
    "snippet_editor/tool": ("snippet_editor/tool", "text"),
    "snippet_editor/grid_mode": ("snippet_editor/grid_mode", "text"),
    "snippet_editor/size_linked": ("snippet_editor/size_linked", "flag"),
    "snippet_editor/class_change_linked":
        ("snippet_editor/class_change_linked", "flag"),
    "snippet_editor/one_per_object": ("snippet_editor/one_per_object", "flag"),
    "snippet_editor/context_on": ("snippet_editor/context_on", "flag"),
    "snippet_editor/context_factor": ("snippet_editor/context_factor", "number"),
    "snippet_editor/label_point": ("snippet_editor/label_point", "flag"),
    "snippet_editor/advance_after_rating":
        ("snippet_editor/advance_after_rating", "flag"),
    "snippet_editor/wand_tolerance": ("snippet_editor/wand_tolerance", "number"),
    "mask_editor/allow_overlap": ("mask_editor/allow_overlap", "flag"),
    "model_review/class_order": ("model_review/class_order", "text"),
    "model_review/chip_size": ("model_review/chip_size", "number"),
    "model_review/centre_mark": ("model_review/centre_mark", "flag"),
    "model_review/columns": ("model_review/columns", "number"),
    "model_review/per_page": ("model_review/per_page", "number"),
    "model_review/show_reviewed": ("model_review/show_reviewed", "flag"),
    "model_review/tolerance": ("model_review/tolerance", "number"),
    "model_review/show_labelled": ("model_review/show_labelled", "flag"),
    "model_review/labelled_px": ("model_review/labelled_px", "number"),
    "model_review/more": ("model_review/more", "flag"),
    "model_review/learn": ("model_review/learn", "flag"),
    "model_review/reference_columns":
        ("model_review/reference_columns", "number"),
    "model_review/min_score": ("model_review/min_score", "number"),
    "model_review/details": ("model_review/details", "flag"),
    "model_review/context": ("model_review/context", "number"),
    "model_review/labels_panel": ("model_review/labels_panel", "flag"),
    "model_review/accept": ("model_review/accept", "number"),
    "confidence_review/accept": ("confidence_review/accept", "number"),
    "h5_export/last_options": ("h5_export/last_options", "text"),
    # Labels > Find Objects...: JSON texts (window.py).
    "detection/settings": ("detection/settings", "text"),
    "detection/training_sets": ("detection/training_sets", "text"),
}

# How the Python app writes each one that no plain setter writes: the
# Python type its window hands setValue.
WRITTEN_AS = {
    "view/pixel_values": "bool",                    # main_window, bool(checked)
    "view/label_markers": "str",
    "cycle/stop_at_objects": "truefalse",           # "true" if on else "false"
    "cycle/link_to_stop": "truefalse",
    "labels/warn_move_other_image": "truefalse",
    "clean/distance_px": "float",                   # close_labels
    "clean/chip_px": "int",
    "clean/classes": "str",
    "clean/include_linked": "truefalse",
    "snippet_editor/view": "int",                   # window.py
    "snippet_editor/sections_off": "str",           # ",".join(...)
    "snippet_editor/tool": "str",
    "snippet_editor/grid_mode": "str",
    "snippet_editor/size_linked": "bool",           # size_section
    "snippet_editor/class_change_linked": "truefalse",
    "snippet_editor/one_per_object": "truefalse",
    "snippet_editor/context_on": "bool",            # mask_section
    "snippet_editor/context_factor": "float",
    "snippet_editor/label_point": "bool",
    "snippet_editor/advance_after_rating": "bool",
    "snippet_editor/wand_tolerance": "int",
    "mask_editor/allow_overlap": "bool",
    "model_review/chip_size": "int",                # model_review/window.py
    "model_review/centre_mark": "bool",             # save_settings
    "model_review/columns": "int",
    "model_review/per_page": "int",
    "model_review/show_reviewed": "bool",
    "model_review/tolerance": "int",
    "model_review/show_labelled": "truefalse",
    "model_review/labelled_px": "int",
    "model_review/more": "bool",
    "model_review/learn": "bool",
    "model_review/reference_columns": "int",
    "model_review/min_score": "float",
    "model_review/details": "bool",
    "model_review/context": "int",
    "model_review/labels_panel": "bool",
    "model_review/accept": "float",
    "confidence_review/accept": "float",            # QDoubleSpinBox.value()
}

# Keys the import leaves behind, with what the Python app writes there.
LEFT_BEHIND = [
    ("snippet_editor/splitter", b"\x00\x00\x00\xff\x00\x00\x00\x01"),
    ("model_review/geometry", b"\x01\xd9\xd0\xcb\x00\x03"),
    ("model_review/splitter3", b"\x00\x00\x00\xff\x00\x00\x00\x01"),
    ("model_review/backbone", "resnet18"),
    ("detect/threshold", 0.5),
    ("snippet_editor/guided_open", "false"),
    ("layer_panel/closed_sections", "layers,waypoints"),
    ("geometry", b"\x01\x02"),
    ("confidence_review/backbone", "resnet18"),
]

TEXTS = ["Ruth", "Zoë Müller", "测试 user", "@home", "@@twice", "a, b, c",
         "", "  spaced  ", "café/labels", "@Invalid()", "true", "True", "12",
         "FALSE", " 12", "1e3", "inf"]


def settings():
    return settings_scope.settings()


def raw_values():
    """Every value below BASE, as (key, type, bytes), read with
    RegQueryValueExW: the bytes QSettings wrote, nulls and all."""
    advapi = ctypes.WinDLL("advapi32")
    query = advapi.RegQueryValueExW
    query.argtypes = [wintypes.HKEY, wintypes.LPCWSTR, ctypes.c_void_p,
                      ctypes.POINTER(wintypes.DWORD), ctypes.c_void_p,
                      ctypes.POINTER(wintypes.DWORD)]
    out = []

    def walk(path, prefix):
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as key:
            subkeys, values, _ = winreg.QueryInfoKey(key)
            for i in range(values):
                name, _data, kind = winreg.EnumValue(key, i)
                size = wintypes.DWORD(0)
                kind_out = wintypes.DWORD(0)
                handle = wintypes.HKEY(key.handle)
                assert query(handle, name, None, ctypes.byref(kind_out), None,
                             ctypes.byref(size)) == 0
                buffer = ctypes.create_string_buffer(max(size.value, 1))
                assert query(handle, name, None, ctypes.byref(kind_out), buffer,
                             ctypes.byref(size)) == 0
                assert kind_out.value == kind
                out.append({"key": prefix + name, "type": kind,
                            "data": buffer.raw[:size.value].hex()})
            for i in range(subkeys):
                child = winreg.EnumKey(key, i)
                walk(path + "\\" + child, prefix + child + "/")

    walk(BASE, "")
    return sorted(out, key=lambda v: v["key"])


def found_values():
    """What a reader of the key finds, as winreg reads it: text, a number,
    a list of text, or bytes."""
    out = []

    def walk(path, prefix):
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path) as key:
            subkeys, values, _ = winreg.QueryInfoKey(key)
            for i in range(values):
                name, data, kind = winreg.EnumValue(key, i)
                if kind in (winreg.REG_SZ, winreg.REG_EXPAND_SZ):
                    entry = {"kind": "text", "text": data}
                elif kind == winreg.REG_MULTI_SZ:
                    entry = {"kind": "strings", "strings": list(data)}
                elif kind == winreg.REG_DWORD:
                    # QSettings' int is signed; winreg reads it unsigned.
                    entry = {"kind": "number",
                             "number": data - (1 << 32) if data >= 1 << 31 else data}
                elif kind == winreg.REG_QWORD:
                    entry = {"kind": "number",
                             "number": data - (1 << 64) if data >= 1 << 63 else data}
                else:
                    entry = {"kind": "bytes"}
                entry["key"] = prefix + name
                out.append(entry)
            for i in range(subkeys):
                child = winreg.EnumKey(key, i)
                walk(path + "\\" + child, prefix + child + "/")

    walk(BASE, "")
    return sorted(out, key=lambda v: v["key"])


def wipe():
    def delete(path):
        try:
            with winreg.OpenKey(winreg.HKEY_CURRENT_USER, path, 0,
                                winreg.KEY_ALL_ACCESS) as key:
                while True:
                    try:
                        child = winreg.EnumKey(key, 0)
                    except OSError:
                        break
                    delete(path + "\\" + child)
            winreg.DeleteKey(winreg.HKEY_CURRENT_USER, path)
        except FileNotFoundError:
            pass
    delete(rf"Software\{ORGANISATION}")


def text_value(rng):
    return rng.choice(TEXTS)


def as_cpp(kind, value):
    """What the C++ settings should hold for a setting QSettings reads back
    as ``value``, as the C++ app reads a ``kind``; None when it is not
    brought. QSettings has undone its own escaping ("@@") and "@Invalid()"
    by now; what is left is which Python value is which C++ type."""
    if value is None:
        return [] if kind == "strings" else None
    if isinstance(value, list):
        return [str(item) for item in value] if kind == "strings" else None
    if isinstance(value, bool):
        return None                 # QSettings reads a bool back as text
    if isinstance(value, int):      # a DWORD or QWORD
        if kind == "number":
            return float(value)
        if kind == "flag":
            return value != 0
        return None
    if not isinstance(value, str):
        return None                 # bytes, a Variant
    if kind == "text":
        return value
    if kind == "strings":
        return [value] if value else []
    if kind == "flag":
        return {"true": True, "false": False}.get(value.lower())
    if kind == "number":
        if value != value.strip() or "_" in value or \
                not re.fullmatch(r"[-+]?[0-9.eE+-]+", value):
            return None
        try:
            number = float(value)
        except ValueError:
            return None
        return number if math.isfinite(number) else None
    return None


def expected_settings(values):
    """The C++ settings the import should make of what the store holds."""
    stored_as = {v["key"]: v["type"] for v in values}
    store = settings()
    out = {}
    for key in store.allKeys():
        if key not in BROUGHT or stored_as.get(key) == winreg.REG_BINARY:
            continue                # not brought; or bytes, never read
        cpp, kind = BROUGHT[key]
        result = as_cpp(kind, store.value(key))
        if result is not None:
            out[cpp] = result
    return out


def session_with_setters(rng, folders):
    """Everything, as the app writes it, through its own setters."""
    identity.set_user(rng.choice(["Ruth", "Zoë Müller", "测试 user"]))
    for kind in ("project", "imagery", "export", "review"):
        folder = rng.choice(folders)
        recent.remember_dir(kind, folder)
    for path in rng.sample(folders, k=rng.randint(1, len(folders))):
        recent.remember_project(os.path.join(path, "work.geolabel"))
    policy = rng.choice([name for name, _text in duplicates.POLICIES])
    duplicates.set_policy(policy)
    distance = rng.choice([0.0, 12.5, 30.0, 4.25])
    duplicates.set_distance_px(distance)
    size = rng.choice(sorted(hover_snippet.HOVER_SIZES))
    hover_snippet.set_hover_px(size)
    north = rng.random() < 0.5
    hover_snippet.set_north_up(north)
    order = rng.sample(["car", "boat", "Zoë's \"truck\"", "plane"], k=3)
    class_order.save_order(settings(), order)
    # The last HDF5 export's options (3.0.0), as _export_h5 keeps them.
    options = {"height": rng.choice([32, 64, 96]), "width": 64,
               "overlap": rng.choice([0.0, 0.25, 0.5]), "channels": 3,
               "pixel_dtype": rng.choice(["uint8", "float16"]),
               "split_value": rng.randint(0, 2), "chunk": 32,
               "positive_offset": 8, "compression": rng.choice([None, "gzip"]),
               "examples_scope": "all", "negatives_scope": "visible",
               "object_ids": [], "split_negatives": rng.random() < 0.5,
               "negative_ratio": (0.7, 0.15, 0.15),
               # Forward slashes: json.dumps doubles a backslash, and
               # as_if_in looks for the folder as it is spelt.
               "out_path": Path(rng.choice(folders)).as_posix() + "/data.h5"}
    h5_export.save_last_options(options)


def write_as(key, how, rng):
    """One value written as the app's window would."""
    if how == "bool":
        value = rng.random() < 0.5
    elif how == "truefalse":
        value = rng.choice(["true", "false"])
    elif how == "int":
        value = rng.choice([0, 1, 3, 64, 128, 512])
    elif how == "float":
        value = rng.choice([0.0, 0.5, 0.95, 2.0, 12.5, 100.0, 1.0 / 3.0])
    else:
        value = rng.choice(["paint", "wand", "polygon", "classes,size",
                            "", "dots", "hidden", "car,boat", "any"])
    settings().setValue(key, value)


def make_session(index, rng, folders):
    wipe()
    if index == 0 or rng.random() < 0.4:
        session_with_setters(rng, folders)
    for key, how in WRITTEN_AS.items():
        if index == 0 or rng.random() < 0.6:
            write_as(key, how, rng)
    if index > 0:
        # What is left behind.
        for key, value in rng.sample(LEFT_BEHIND, k=rng.randint(1, len(LEFT_BEHIND))):
            if isinstance(value, bytes):
                from PyQt5.QtCore import QByteArray
                settings().setValue(key, QByteArray(value))
            else:
                settings().setValue(key, value)
        # Odd values, on keys the import does bring.
        for _ in range(rng.randint(4, 14)):
            key = rng.choice(sorted(BROUGHT))
            choice = rng.random()
            if choice < 0.15:
                value = None
            elif choice < 0.45:
                value = text_value(rng)
            elif choice < 0.55:
                value = rng.choice([-3, 0, 1, 7, 5_000_000_000, -5_000_000_000])
            elif choice < 0.65:
                value = rng.choice([True, False])
            elif choice < 0.75:
                value = rng.choice([2.5, -0.125, 1e-3])
            else:
                value = rng.choice([[], ["one"], ["@x", "y"], ["a", ""],
                                    ["C:/maps/a.geolabel", "D:/b.geolabel"],
                                    ["Zoë", "测试"]])
            settings().setValue(key, value)
    settings().sync()
    values = raw_values()
    return {"values": values, "found": found_values(),
            "expected": expected_settings(values)}


# Texts written to every key of one type, a session each: what a number or
# a switch written as text must look like to be one.
EDGES = (
    [("number", text) for text in (" 12", "12 ", "1e3", "-2.5", "inf", "nan",
                                   "0x10", "1_000", "", "+4", ".5", "1e999", "1-2",
                                   "1e", "2.5.1", "--3")]
    + [("flag", text) for text in ("True", "FALSE", "1", "yes", "", " true")]
    + [("text", text) for text in ("@home", "@@x", "@Invalid()", "")]
    + [("strings", text) for text in ("", "only.geolabel", "@a")]
)


def edge_session(kind, text):
    wipe()
    for key, (_cpp, its_kind) in BROUGHT.items():
        if its_kind == kind:
            settings().setValue(key, text)
    settings().sync()
    values = raw_values()
    return {"values": values, "found": found_values(),
            "expected": expected_settings(values)}


PLACE = Path("C:/GIS/work")


def as_if_in(session, base, place):
    """``session`` with every spelling of the folder ``base`` (with either
    slash) as ``place`` instead: in the texts read and expected, and in
    the registry's own bytes (UTF-16)."""
    swaps = [(str(base), str(place)), (base.as_posix(), place.as_posix())]

    def text(value):
        for old, new in swaps:
            value = value.replace(old, new)
        return value

    def data(hex_text):
        raw = bytes.fromhex(hex_text)
        for old, new in swaps:
            raw = raw.replace(old.encode("utf-16-le"), new.encode("utf-16-le"))
        return raw.hex()

    def walk(value):
        if isinstance(value, str):
            return text(value)
        if isinstance(value, list):
            return [walk(item) for item in value]
        if isinstance(value, dict):
            return {key: walk(item) for key, item in value.items()}
        return value

    return {"values": [dict(v, data=data(v["data"])) for v in session["values"]],
            "found": walk(session["found"]),
            "expected": walk(session["expected"])}


def main():
    rng = random.Random(20261208)
    base = Path(tempfile.mkdtemp(prefix="geolabeller_settings_import_"))
    folders = []
    for name in ("maps", "Zoë", "测试", "exports"):
        folder = base / name
        folder.mkdir()
        folders.append(str(folder))
    sessions = []
    try:
        for index in range(40):
            sessions.append(make_session(index, rng, folders))
        for kind, text in EDGES:
            sessions.append(edge_session(kind, text))
    finally:
        wipe()
    # The folders were this machine's temporary ones; the file names a
    # made-up folder instead, so it is the same each time it is made.
    sessions = [as_if_in(session, base, PLACE) for session in sessions]
    (OUT / "sessions.json").write_text(
        json.dumps({"sessions": sessions}, indent=1, ensure_ascii=False),
        encoding="utf-8")
    values = sum(len(s["values"]) for s in sessions)
    print(f"{len(sessions)} sessions, {values} registry values")


if __name__ == "__main__":
    main()
