"""Expected results for the C++ waypoint exchange, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_waypoint_io_fixtures.py

It writes tests/fixtures/waypoint_io/. The files are committed, so a
C++ test run needs no Python; run this again only when app/waypoint_io.py
changes, or the Python the app ships with (its XML parser and its JSON
reader word the refusals).

What it writes:
  written/<case>.gpx  write_gpx of the waypoints in write.json - what the
                      C++ writer must write, byte for byte
  write.json          those waypoints, the creator each file was written
                      with, and what read_waypoints makes of each file
  read.json           files and what read_waypoints makes of each:
                        outcomes  every distinct result - the waypoints
                                  found, or the sentence of the refusal
                                  with "{path}" for the file's name
                        cases     files written out by hand: every way a
                                  GPX file and a project file are spelled,
                                  and every way they go wrong
                        derived   a GPX file and a project file cut short
                                  at every byte, and with every byte in
                                  turn dropped, changed and added to: what
                                  the XML reader or the JSON reader alone
                                  makes of each ("below"), and for the
                                  ones cut short or a byte shorter what
                                  read_waypoints does ("read")
  xml.json            the files that are XML, and more that are XML gone
                      wrong, with what xml.etree.ElementTree makes of
                      each: the elements, or the parser's sentence
  json.json           the files that are JSON with what json.load makes
                      of each: str() of the value, or the error's sentence
  plan.json           plan_import and apply_import of made-up projects and
                      files, and same_place of pairs of positions

A file is held as {"text": ...}, as {"hex": ...} where its bytes are not
text, or as {"parts": [[kind, piece, count], ...]}: pieces in order, each
``count`` times over, a piece being text ("t"), hexadecimal ("h") or one
of the named "blobs" ("b"). A long result is held as its 64-bit FNV-1a
hash (see ``shortened``).

An outcome Python did not mean (an exception the app does not catch) is
kept as "raises", with what the C++ reader is to do instead as "cpp":
"not read here" for a refusal in its own words, or a result. The same
key marks the files the C++ reader treats otherwise than Python on
purpose: "not read here" again (an entity or an attribute default of the
file's own DOCTYPE, an encoding of more than a byte to a character,
broken UTF-16 - see ``broken_utf16``), "differs" for a value it holds
another way (a whole number beyond 64 bits, half a surrogate pair), and
"unchecked" for a DOCTYPE's own declarations, which it steps over. A
lone half of a surrogate pair in a name is written as U+FFFD, which is
what the C++ reader makes of one.

The clock is fixed, so a regenerated fixture differs only when the app's
answers do.
"""
import codecs
import encodings.aliases
import io
import json
import math
import os
import random
import re
import sys
import tempfile
import warnings
import xml.etree.ElementTree as ET
from datetime import datetime, timezone
from pathlib import Path
from types import SimpleNamespace

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app import labels as L                                 # noqa: E402
from app import waypoint_io as W                            # noqa: E402

OUT = CPP / "tests" / "fixtures" / "waypoint_io"
(OUT / "written").mkdir(parents=True, exist_ok=True)
SCRATCH = Path(tempfile.mkdtemp(prefix="geolabeller_waypoints_"))
PROBE = SCRATCH / "probe.dat"
rng = random.Random(20261207)
BS = chr(92)                    # a backslash, for the escapes of JSON


class FixedClock:
    """datetime, as far as write_gpx uses it."""

    @staticmethod
    def now(tz=None):
        return datetime(2026, 1, 2, 3, 4, 5, tzinfo=timezone.utc)


W.datetime = FixedClock
CREATED = "2026-01-02T03:04:05Z"


def number(value):
    if value != value:
        return "nan"
    if math.isinf(value):
        return "inf" if value > 0 else "-inf"
    return value


def spelled(name: str) -> str:
    """The name with U+FFFD for half a surrogate pair."""
    return name.encode("utf-16-le", "surrogatepass").decode("utf-16-le",
                                                            "replace")


def outcome_of(data: bytes) -> dict:
    """What read_waypoints makes of a file holding ``data``."""
    PROBE.write_bytes(data)
    try:
        read = W.read_waypoints(PROBE)
    except W.WaypointFileError as error:
        return {"error": str(error).replace(str(PROBE), "{path}")}
    except RecursionError:
        return {"raises": "RecursionError"}
    except Exception as error:      # noqa: BLE001 - the app does not catch it
        return {"raises": f"{type(error).__name__}: {error}".replace(
            str(PROBE), "{path}")}
    return {"source": read.source, "skipped": read.skipped,
            "found": [[spelled(f.name), f.lat, f.lon] for f in read.found]}


SNIFFED = b"\xef\xbb\xbf \t\r\n"


def broken_utf16(data: bytes) -> bool:
    """Is this a file the XML parser takes for UTF-16 - by a byte order
    mark, or by the zero half of an ASCII character - that is not UTF-16
    text: half a character at the end, or half a surrogate pair? Python's
    parser says something of its own about each, where it stops; the C++
    reader refuses the file as broken UTF-16 before it reads any of it."""
    if len(data) < 2:
        return False
    big = data[:2] == b"\xfe\xff" or data[0] == 0
    little = not big and (data[:2] == b"\xff\xfe" or data[1] == 0)
    if not (big or little):
        return False
    try:
        data.decode("utf-16-be" if big else "utf-16-le")
    except UnicodeDecodeError:
        return True
    return False


def for_cpp(outcome: dict, data: bytes = b"", as_xml: bool = False) -> dict:
    """The outcome with what the C++ reader does where it refuses a file
    in a sentence of its own: where Python raised something it did not
    mean to (an encoding Python has no table for, more nesting than its
    stack holds), and for broken UTF-16. ``as_xml`` is for the XML reader
    alone, which is not asked first whether the file looks like XML."""
    raised = outcome.get("raises", "")
    if raised.startswith(("LookupError", "ValueError: multi-byte",
                          "UnicodeError", "RecursionError")):
        return {**outcome, "cpp": "not read here"}
    if broken_utf16(data) and (
            as_xml or data[:4096].lstrip(SNIFFED).startswith(b"<")):
        return {**outcome, "cpp": "not read here"}
    return outcome


outcomes: list = []
_outcome_index: dict = {}


def index_of(outcome: dict) -> int:
    key = json.dumps(outcome, sort_keys=True)
    if key not in _outcome_index:
        _outcome_index[key] = len(outcomes)
        outcomes.append(outcome)
    return _outcome_index[key]


def piece(data: bytes) -> list:
    """Bytes as ["t", text] where they are text, else ["h", hexadecimal]."""
    try:
        return ["t", data.decode("utf-8")]
    except UnicodeDecodeError:
        return ["h", data.hex()]


LONG_RUN = re.compile(rb"(.)\1{63,}", re.DOTALL)


def content(data: bytes) -> dict:
    """How a fixture holds a file: {"text": ...} where the bytes are
    text, {"hex": ...} where they are not, and for a long file with one
    byte many times over {"parts": [[kind, piece, count], ...]} - the
    pieces in order, each repeated ``count`` times."""
    if len(data) > 400 and LONG_RUN.search(data):
        parts, at = [], 0
        for run in LONG_RUN.finditer(data):
            if run.start() > at:
                parts.append(piece(data[at:run.start()]) + [1])
            parts.append(piece(run.group(1)) + [run.end() - run.start()])
            at = run.end()
        if at < len(data):
            parts.append(piece(data[at:]) + [1])
        return {"parts": parts}
    kind, value = piece(data)
    return {"text": value} if kind == "t" else {"hex": value}


def fnv(text: str) -> str:
    """The 64-bit FNV-1a hash of the text's UTF-8 bytes: how a result too
    long to write out is compared."""
    value = 0xCBF29CE484222325
    for byte in text.encode("utf-8"):
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return f"{value:016x}"


def xml_outcome(data: bytes) -> dict:
    """What ElementTree makes of the document: its elements in document
    order - tag, the index of the parent, the text before the first
    child, the attributes - or the parser's sentence."""
    try:
        root = ET.parse(io.BytesIO(data)).getroot()
    except ET.ParseError as error:
        return {"error": str(error)}
    except RecursionError:
        return {"raises": "RecursionError"}
    except Exception as error:      # noqa: BLE001 - the app does not catch it
        return {"raises": f"{type(error).__name__}: {error}"}
    order = list(root.iter())
    place = {id(element): index for index, element in enumerate(order)}
    parent = {id(child): place[id(element)]
              for element in order for child in element}
    return {"elements": [[element.tag, parent.get(id(element), -1),
                          element.text or "",
                          [[key, value] for key, value in
                           element.attrib.items()]] for element in order]}


def json_outcome(data: bytes) -> dict:
    """What json.load makes of the file, opened as the app opens it:
    str() of the value, or the sentence of the error."""
    PROBE.write_bytes(data)
    try:
        with open(PROBE, encoding="utf-8") as f:
            value = json.load(f)
    except RecursionError:
        return {"raises": "RecursionError"}
    except (OSError, UnicodeDecodeError, ValueError) as error:
        return {"error": str(error)}
    try:
        return {"str": spelled(str(value))}
    except RecursionError:
        return {"raises": "RecursionError"}


def shortened(outcome: dict) -> dict:
    """The outcome, with a long result as its hash: the elements as tag,
    parent, text and each attribute's name and value, every one followed
    by U+001F and every element by U+001D; a value's str() as it is."""
    if "elements" in outcome:
        flat = "".join(
            f"{tag}\x1f{parent}\x1f{text}\x1f"
            + "".join(f"{key}\x1f{value}\x1f" for key, value in attributes)
            + "\x1d" for tag, parent, text, attributes in outcome["elements"])
        if len(flat) > 1500:
            return {"elements_hash": fnv(flat)}
    if "str" in outcome and len(outcome["str"]) > 1500:
        return {"str_hash": fnv(outcome["str"])}
    return outcome


def hashed(outcome: dict) -> dict:
    """The outcome with any result as its hash, however short."""
    if "elements" in outcome:
        return {"elements_hash": fnv("".join(
            f"{tag}\x1f{parent}\x1f{text}\x1f"
            + "".join(f"{key}\x1f{value}\x1f" for key, value in attributes)
            + "\x1d" for tag, parent, text, attributes in outcome["elements"]))}
    if "str" in outcome:
        return {"str_hash": fnv(outcome["str"])}
    return outcome


class Outcomes:
    """Every distinct outcome once, and the index of each."""

    def __init__(self):
        self.listed: list = []
        self._index: dict = {}

    def index(self, outcome: dict) -> int:
        key = json.dumps(outcome, sort_keys=True)
        if key not in self._index:
            self._index[key] = len(self.listed)
            self.listed.append(outcome)
        return self._index[key]


cases: list = []
xml_cases: list = []
xml_outcomes = Outcomes()
json_cases: list = []
json_outcomes = Outcomes()
_case_names: set = set()


def xml_case(name: str, described: dict, data: bytes, cpp=None):
    below = shortened(xml_outcome(data))
    below = (for_cpp(below, data, as_xml=True) if cpp is None
             else {**below, "cpp": cpp})
    xml_cases.append({"name": name, **described,
                      "outcome": xml_outcomes.index(below)})


def file_case(name: str, described: dict, data: bytes, cpp, below_cpp):
    assert name not in _case_names, name
    _case_names.add(name)
    outcome = outcome_of(data)
    outcome = (for_cpp(outcome, data) if cpp is None
               else {**outcome, "cpp": cpp})
    cases.append({"name": name, **described, "outcome": index_of(outcome)})
    # The same file as the XML reader and the JSON reader alone see it;
    # ``below_cpp`` is the C++ answer there where only that one differs.
    start = data[:4096].lstrip(SNIFFED)
    if start.startswith(b"<"):
        if below_cpp is None and cpp == "not read here":
            below_cpp = cpp
        xml_case(name, described, data, below_cpp)
    elif start.startswith((b"{", b"[")):
        below = shortened(json_outcome(data))
        if below_cpp is not None:
            below = {**below, "cpp": below_cpp}
        elif isinstance(cpp, dict):
            below = {**below, "cpp": "differs"}
        elif cpp is not None:
            below = {**below, "cpp": cpp}
        else:
            below = for_cpp(below)
        json_cases.append({"name": name, **described,
                           "outcome": json_outcomes.index(below)})


def case(name: str, data, cpp=None, below_cpp=None):
    if isinstance(data, str):
        data = data.encode("utf-8")
    file_case(name, content(data), data, cpp, below_cpp)


# Bytes many files hold, written once: a piece ["b", name] stands for them.
BLOBS = {"high": bytes(range(0x80, 0x100))}


def in_parts(name: str, parts: list, cpp=None):
    """A file given as pieces, each (text or bytes, how many times)."""
    data = b"".join(
        (part.encode("utf-8") if isinstance(part, str) else part) * count
        for part, count in parts)
    described = []
    for part, count in parts:
        if not part or not count:
            continue
        blob = [key for key, value in BLOBS.items() if value == part]
        if blob:
            described.append(["b", blob[0], count])
        else:
            described.append(piece(
                part.encode("utf-8") if isinstance(part, str) else part)
                + [count])
    file_case(name, {"parts": described}, data, cpp, None)


def nested(name: str, head: str, opening: str, count: int, middle: str,
           closing: str, tail: str, cpp=None):
    """A document too long to write out: head, ``count`` openings, the
    middle, as many closings, tail."""
    in_parts(name, [(head, 1), (opening, count), (middle, 1),
                    (closing, count), (tail, 1)], cpp)


# -- GPX files ---------------------------------------------

NS11 = "http://www.topografix.com/GPX/1/1"
NS10 = "http://www.topografix.com/GPX/1/0"
DECLARED = '<?xml version="1.0" encoding="UTF-8"?>\n'
PIER = '<wpt lat="40.5" lon="-73.25"><name>Pier</name></wpt>'


def gpx(body: str, attributes: str = f' xmlns="{NS11}" version="1.1"',
        declaration: str = DECLARED) -> str:
    return f"{declaration}<gpx{attributes}>{body}</gpx>"


def named(name: str) -> str:
    """A document of one waypoint with this inside its name element."""
    return gpx(f'<wpt lat="1" lon="2"><name>{name}</name></wpt>')


case("gpx 1.1", gpx(
    PIER + '\n<wpt lat="-17.0005" lon="179.9999">\n  <name>  Fiji mooring '
    '</name>\n</wpt>\n<wpt lat="1" lon="2"/>'))
case("gpx 1.0", gpx(PIER, f' xmlns="{NS10}" version="1.0" creator="x"'))
case("gpx without a namespace", gpx(PIER, ""))
case("gpx without a declaration", gpx(PIER, declaration=""))
case("gpx with no waypoints", gpx(""))
case("gpx as an empty element", '<gpx version="1.1"/>')
case("a prefixed namespace",
     f'<g:gpx xmlns:g="{NS11}"><g:wpt lat="1" lon="2"><g:name>a</g:name>'
     '</g:wpt></g:gpx>')
case("a name in another namespace comes first", gpx(
    '<wpt lat="1" lon="2"><x:name xmlns:x="urn:other">other</x:name>'
    '<name>mine</name></wpt>'))
case("prefixed attributes are not lat and lon",
     f'<gpx xmlns="{NS11}" xmlns:g="{NS11}"><wpt g:lat="1" g:lon="2">'
     '<name>a</name></wpt><wpt lat="3" g:lon="4"/></gpx>')
case("route and track points are not waypoints", gpx(
    '<rte><rtept lat="1" lon="2"><name>r</name></rtept></rte><trk><trkseg>'
    '<trkpt lat="3" lon="4"/></trkseg></trk>' + PIER))
case("waypoints at any depth", gpx(
    '<extensions><deep><wpt lat="5" lon="6"><name>deep</name></wpt></deep>'
    '</extensions>' + PIER))
case("a waypoint inside a waypoint", gpx(
    '<wpt lat="1" lon="2"><wpt lat="3" lon="4"><name>inner</name></wpt>'
    '<name>outer</name></wpt>'))
case("a name after other children", gpx(
    '<wpt lat="1" lon="2"><ele>5</ele><time/><name>later</name></wpt>'))
case("the first of two names", gpx(
    '<wpt lat="1" lon="2"><name>first</name><name>second</name></wpt>'))
case("the first name is empty", gpx(
    '<wpt lat="1" lon="2"><name/><name>second</name></wpt>'))
case("a name further down is not the waypoint's", gpx(
    '<wpt lat="1" lon="2"><extensions><name>deep</name></extensions></wpt>'
    '<wpt lat="3" lon="4"><link><name>deep</name></link><name>own</name>'
    '</wpt>'))
case("no name, an empty name, a blank name", gpx(
    '<wpt lat="1" lon="2"/><wpt lat="1" lon="3"><name/></wpt>'
    '<wpt lat="1" lon="4"><name></name></wpt>'
    '<wpt lat="1" lon="5"><name>  \t\n </name></wpt>'))
case("a name with elements in it", gpx(
    '<wpt lat="1" lon="2"><name>ab<b>x</b>cd</name></wpt>'
    '<wpt lat="1" lon="3"><name><b>x</b>tail</name></wpt>'
    '<wpt lat="1" lon="4"><name> a <b/></name></wpt>'))
case("a name around a comment and an instruction",
     named("ab<!--c-->de<?pi x?>fg"))
case("a name in a CDATA section", named("<![CDATA[ <Pier> & co ]]>"))
case("a name in pieces", named("a<![CDATA[b]]>c<![CDATA[]]>&amp;d"))
case("references in a name", named(
    "&lt;a&gt; &amp; &quot;b&quot; &apos;c&apos; &#65;&#x42;&#x1F6A2;"))
case("padding of every script", named(
    chr(0xA0) + chr(0x2003) + chr(0x3000) + "Pier" + chr(0x85)
    + chr(0x2028) + " "))
case("only padding of other scripts", named(chr(0xA0) + chr(0x3000)))
case("line ends in a name", named("a\r\nb\rc\nd\r\n\r\ne"))
case("tabs and spaces inside a name", named("  a \t b  "))
case("a name beyond ASCII", named("Åland – 船 " + chr(0x1F6A2)))
case("attributes in single quotes and spaced out",
     "<gpx><wpt lat='1.5' lon = \"2.5\" ><name>a</name></wpt>"
     "<wpt\nlat=\"3\"\n\tlon='4'\r\n/></gpx>")

LATITUDES = [
    "40.5", " 41.5 ", "\t41.5\n", "4_1.5", "nan", "NaN", "inf", "-Infinity",
    "1e2", "91", "-90", "90", "90.0000001", "-90.0000001", "+12.5",
    "１２.５", "12,5", "", " ", "0x10", "1e-400", ".5", "5.", "-0", "1e309",
    "٤٥", "1_0", "1__0", "_1", "1_", "1e1_0", "1 2", "--1", "+-1",
    "infinity", "nan(1)", "1.5e", "0b1", "½", "²", "৪৫.৫",
    "1" + chr(0xA0), chr(0x3000) + "1", "1" + chr(0x200B), "abc", "1e1",
    "9e1", "9.1e1", "0.0", "-0.0", "89.99999999999999", "90.00000000000001",
]
case("latitudes of every spelling", gpx("".join(
    f'<wpt lat="{lat}" lon="{i}"/>' for i, lat in enumerate(LATITUDES))))
LONGITUDES = ["180", "-180", "180.0000001", "-180.1", "1e3", "nan", "-inf",
              "179.99999999999997", "180.00000000000003", "1_80", "１８０",
              " -180 ", "+180", "1.8e2", "18e1", "181", "360", ""]
case("longitudes of every spelling", gpx("".join(
    f'<wpt lat="{i}" lon="{lon}"/>' for i, lon in enumerate(LONGITUDES))))
case("references in attribute values", gpx(
    '<wpt lat="4&#49;.5" lon="&#x2D;73"/><wpt lat="&#x9;1&#10;" lon="2&#13;"/>'
    '<wpt lat="1&amp;" lon="2"/><wpt lat="&lt;1" lon="2"/>'))
case("line ends in attribute values", gpx(
    '<wpt lat="\r\n1\r" lon="\n2\t"/><wpt lat="1\r\n2" lon="3"/>'))
case("lat or lon missing", gpx(
    '<wpt lat="1"/><wpt lon="2"/><wpt/><wpt name="x"/>' + PIER))
case("attribute names in capitals", gpx('<wpt LAT="1" LON="2"/>' + PIER))
case("element names in capitals", gpx(
    '<WPT lat="1" lon="2"/><wpt lat="3" lon="4"><Name>no</Name>'
    '<NAME>no</NAME></wpt>'))
case("other attributes beside lat and lon", gpx(
    '<wpt id="7" lat="1" x:k="v" lon="2" xmlns:x="urn:x" xml:lang="en">'
    '<name>a</name></wpt>'))
case("the root in capitals", "<GPX><wpt lat=\"1\" lon=\"2\"/></GPX>")
case("the root is kml", '<kml xmlns="http://www.opengis.net/kml/2.2"/>')
case("the root is html", "<html><body>404</body></html>")
case("the root is a prefixed kml", '<x:kml xmlns:x="urn:u"><x:gpx/></x:kml>')
case("the root is a prefixed gpx", '<x:gpx xmlns:x="urn:u"><wpt lat="1" '
     'lon="2"/><x:wpt lat="3" lon="4"/></x:gpx>')
case("the root is a wpt", '<wpt lat="1" lon="2"/>')
case("the root has a name beyond ASCII", "<gpé/>")
case("the default namespace changes inside", gpx(
    '<wpt xmlns="urn:other" lat="1" lon="2"><name>a</name></wpt>'
    '<wpt xmlns="" lat="3" lon="4"><name xmlns="urn:x">b</name></wpt>'))
case("white space and comments around the root",
     "\n \t<!-- before -->\n<?app x?>\n" + gpx(PIER, declaration="")
     + "\n<!-- after -->\n<?app y?>\n  ")
case("a declaration after white space", " " + gpx(PIER))
case("a doctype with nothing in it", "<!DOCTYPE gpx>" + gpx(PIER, "", ""))
case("a doctype naming a file",
     '<!DOCTYPE gpx SYSTEM "gpx.dtd">' + gpx(PIER, "", ""))
case("a public doctype",
     '<!DOCTYPE gpx PUBLIC "-//x//y" "gpx.dtd">' + gpx(PIER, "", ""))
case("a doctype with declarations of its own",
     "<!DOCTYPE gpx [ <!ELEMENT gpx (wpt*)> <!-- c --> <?pi d?>\n"
     "<!NOTATION n SYSTEM \"x\"> ]>" + gpx(PIER, "", ""))
case("an entity of the document's own in a name",
     '<!DOCTYPE gpx [ <!ENTITY pier "Pier 7"> ]>'
     '<gpx><wpt lat="1" lon="2"><name>&pier;</name></wpt></gpx>',
     cpp="not read here")
case("an entity of the document's own in a latitude",
     '<!DOCTYPE gpx [ <!ENTITY lat "41.5"> ]>'
     '<gpx><wpt lat="&lat;" lon="2"/></gpx>', cpp="not read here")
case("an entity declared and not used",
     '<!DOCTYPE gpx [ <!ENTITY pier "Pier 7"> ]>' + gpx(PIER, "", ""))
case("an attribute default of the document's own",
     '<!DOCTYPE gpx [ <!ATTLIST wpt lon CDATA "5"> ]>'
     '<gpx><wpt lat="1"/></gpx>', cpp="not read here")
case("an attribute declared without a default",
     '<!DOCTYPE gpx [ <!ATTLIST wpt lon CDATA #IMPLIED> ]>'
     '<gpx><wpt lat="1" lon="2"/></gpx>')
case("an undeclared entity", named("a &nbsp; b"))
case("an undeclared entity in an attribute",
     gpx('<wpt lat="&deg;" lon="2"/>'))
case("an undeclared entity under an outside doctype",
     '<!DOCTYPE gpx SYSTEM "gpx.dtd"><gpx><wpt lat="1" lon="2"><name>a &nbsp;'
     ' b</name></wpt></gpx>')
case("an undeclared entity in an attribute under an outside doctype",
     '<!DOCTYPE gpx SYSTEM "gpx.dtd"><gpx><wpt lat="1&deg;" lon="2"/></gpx>')
case("an undeclared entity in a standalone document",
     '<?xml version="1.0" standalone="yes"?><!DOCTYPE gpx SYSTEM "gpx.dtd">'
     '<gpx><wpt lat="1" lon="2"><name>&nbsp;</name></wpt></gpx>')

# Encodings: the byte order mark, the names the parser knows itself, the
# tables Python lends it, and the names nothing answers to.
E_ACUTE = '<gpx><wpt lat="1" lon="2"><name>caf%s</name></wpt></gpx>'
case("a byte order mark", b"\xef\xbb\xbf" + gpx(PIER).encode())
case("a byte order mark and no declaration",
     b"\xef\xbb\xbf" + (E_ACUTE % "é").encode())
case("a byte order mark after white space",
     b" \xef\xbb\xbf" + (E_ACUTE % "é").encode())
case("the bytes of a byte order mark out of order",
     b"\xbf\xbb\xef" + (E_ACUTE % "é").encode())
case("two byte order marks", b"\xef\xbb\xbf\xef\xbb\xbf<gpx/>")
case("utf-16 with a byte order mark", (E_ACUTE % "é").encode("utf-16"))
case("utf-16 big end first with its mark",
     b"\xfe\xff" + (E_ACUTE % "é").encode("utf-16-be"))
case("utf-16 little end first without a mark",
     (E_ACUTE % "é").encode("utf-16-le"))
case("utf-16 big end first without a mark",
     (E_ACUTE % "é").encode("utf-16-be"))
case("utf-16 without a mark, declared",
     ('<?xml version="1.0" encoding="UTF-16"?>' + E_ACUTE % "船")
     .encode("utf-16-le"))
case("utf-16 without a mark, declared utf-8",
     ('<?xml version="1.0" encoding="UTF-8"?>' + E_ACUTE % "é")
     .encode("utf-16-le"))
case("utf-16 with half a character at the end",
     (E_ACUTE % "é").encode("utf-16-le") + b"\n")
case("utf-16 with a character beyond the sixteen bits",
     (E_ACUTE % chr(0x1F6A2)).encode("utf-16-le"))
case("utf-16 with half a surrogate pair",
     "<gpx>".encode("utf-16-le") + b"\x3d\xd8" + "</gpx>".encode("utf-16-le"))
for label, declared, raw in [
        ("latin-1", "ISO-8859-1", b"\xe9"), ("latin1 alias", "latin1", b"\xe9"),
        ("l1", "l1", b"\xe9"), ("windows-1252", "windows-1252", b"\x80\x9f"),
        ("cp1252 undefined byte", "cp1252", b"\x81"),
        ("iso-8859-15", "iso-8859-15", b"\xa4"),
        ("us-ascii beyond ASCII", "US-ASCII", b"\xc3\xa9"),
        ("ascii alias beyond ASCII", "ascii", b"\xc3\xa9"),
        ("ascii alias within ASCII", "ascii", b"e"),
        ("utf8 alias beyond ASCII", "utf8", b"\xc3\xa9"),
        ("utf8 alias within ASCII", "utf8", b"e"),
        ("utf-8 in small letters", "utf-8", b"\xc3\xa9"),
        ("utf-8-sig", "utf-8-sig", b"\xc3\xa9"),
        ("koi8-r", "KOI8-R", b"\xf0\xd2\xc9\xd7\xc5\xd4"),
        ("cp437", "cp437", b"\x80\xe1"), ("mac roman", "macintosh", b"\x8e"),
        ("iso-8859-2", "ISO_8859-2", b"\xb1\xea"),
        ("windows-1251", "windows-1251", b"\xcf\xf0\xe8"),
        ("cp1250 spaced oddly", "CP-1250", b"\x8a"),
        ("a name nothing answers to", "nonsense", b"e"),
        ("shift_jis", "shift_jis", b"e"), ("euc-jp", "euc-jp", b"e"),
        ("gb2312", "gb2312", b"e"), ("big5", "big5", b"e"),
        ("utf-7", "utf-7", b"e"), ("utf-32", "utf-32", b"e"),
        ("utf-16 declared in eight bits", "utf-16", b"e"),
        ("utf-16le declared in eight bits", "utf-16le", b"e"),
        ("ebcdic", "cp037", b"e"), ("cp500", "cp500", b"e"),
        ("idna", "idna", b"e"), ("punycode", "punycode", b"e"),
        ("rot13", "rot13", b"e"), ("base64", "base64", b"e"),
        ("hex", "hex", b"e"), ("undefined", "undefined", b"e"),
        ("charmap", "charmap", b"\xe9"), ("palmos", "palmos", b"\x80"),
        ("an empty name", "", b"e"), ("a name of digits", "8859", b"e"),
        ("a name with a space", "x y", b"e"),
        ("a name of punctuation", "-", b"e"),
        ("a long name", "x" * 300, b"e")]:
    case("declared " + label,
         f'<?xml version="1.0" encoding="{declared}"?>'.encode("ascii")
         + (E_ACUTE.encode() % raw))
# This machine's own code page: Python reads it, by a table that is
# another machine's another table.
for declared in ("mbcs", "ansi", "oem"):
    case("declared " + declared,
         f'<?xml version="1.0" encoding="{declared}"?>'.encode("ascii")
         + (E_ACUTE.encode() % b"e"), cpp="not read here")
case("latin-1 with a letter beyond ASCII in an element name",
     b'<?xml version="1.0" encoding="ISO-8859-1"?><gpx><\xe9l\xe9ment/>'
     b'<wpt lat="1" lon="2"><name>\xaa\xb5\xba\xd7\xf7\xff</name></wpt>'
     b'</gpx>')
for byte in (0xAA, 0xB5, 0xBA, 0xB7, 0xD7, 0xF7, 0xC0, 0xFF, 0xA0, 0xBF):
    for declared in ("ISO-8859-1", "cp1252", "UTF-8"):
        raw = bytes([byte]) if declared != "UTF-8" else chr(byte).encode()
        case(f"byte {byte:02x} starting a name, declared {declared}",
             f'<?xml version="1.0" encoding="{declared}"?><gpx><'.encode()
             + raw + b'/></gpx>')
        case(f"byte {byte:02x} inside a name, declared {declared}",
             f'<?xml version="1.0" encoding="{declared}"?><gpx><a'.encode()
             + raw + b'/></gpx>')

# Every name Python has a codec under, in a document whose one name holds
# every byte from 0x80 up.
HIGH = bytes(range(0x80, 0x100))
codec_names = sorted(set(encodings.aliases.aliases)
                     | set(encodings.aliases.aliases.values()))
# Not tables of characters the C++ reader carries: this machine's own code
# page, and the codecs that are a notation (the escapes, and HZ with its
# "~"). make_text_tables.py leaves the same names out.
MACHINE = {"mbcs", "ansi", "dbcs", "oem", "unicode_escape",
           "raw_unicode_escape", "hz", "hz_gb", "hz_gb_2312", "hzgb"}
warnings.simplefilter("ignore", DeprecationWarning)   # the escape codecs
E_HEAD, E_TAIL = E_ACUTE.split("%s")
for codec_name in codec_names:
    in_parts(f"every high byte, declared {codec_name}",
             [(f'<?xml version="1.0" encoding="{codec_name}"?>' + E_HEAD, 1),
              (HIGH, 1), (E_TAIL, 1)],
             cpp="not read here" if codec_name in MACHINE else None)
# The same with only the bytes the codec has a character for, and one of
# its letters as an element's name.
for codec_name in sorted(set(encodings.aliases.aliases.values())):
    if codec_name in MACHINE:
        continue
    try:
        table = bytes(range(256)).decode(codec_name, "replace")
    except Exception:      # noqa: BLE001 - not a table of 256 characters
        continue
    if len(table) != 256:
        continue
    mapped = bytes(b for b in range(0x80, 0x100)
                   if table[b] != chr(0xFFFD)
                   and codecs.lookup(codec_name).name != "utf-8")
    declaration = f'<?xml version="1.0" encoding="{codec_name}"?>'.encode()
    case(f"the bytes it has, declared {codec_name}",
         declaration + (E_ACUTE.encode() % mapped))
    letters = [b for b in mapped if table[b].isalpha()]
    if letters:
        letter = bytes([letters[len(letters) // 2]])
        case(f"a letter as an element name, declared {codec_name}",
             declaration + b"<gpx><" + letter + b' lat="1"/><wpt lat="1" '
             b'lon="2"><name>a</name></wpt></gpx>')

# What is not well-formed, and what is only odd.
A_DOCUMENTS = [
    b'<?xml version="2.0"?><a/>', b'<?xml version="1.1"?><a/>',
    b'<?xml version="1.x"?><a/>', b'<?xml version="1."?><a/>',
    b'<?xml version=""?><a/>', b'<?xml version="2.0" bogus="x"?><a/>',
    b'<?xml version="2.0" encoding="utf-16"?><a/>',
    b'<?xml version="2.0" encoding="?"?><a/>',
    b'<?xml version="2.0" standalone="maybe"?><a/>',
    b'<?xml version="1.0" standalone="maybe"?><a/>',
    b'<?xml version="1.0" standalone="YES"?><a/>',
    b'<?xml version="2.0" x?><a/>', b'<?xml version="2.0"x?><a/>',
    b"<?xml version = '1.0' ?><a/>", b"<?xml version = '1.x' ?><a/>",
    b'<?xml encoding="UTF-8"?><a/>', b"<?xml?><a/>", b"<?xml ?><a/>",
    b'<?xml version="1.0" encoding="UTF-8" standalone="no" ?><a/>',
    b'<?xml version="1.0" standalone="no" encoding="UTF-8"?><a/>',
    b'<?xml version="1.0" encoding="UTF-8" version="1.0"?><a/>',
    b'<?xml version="1.0" standalone="no" standalone="no"?><a/>',
    b'<?xml version="1.0"encoding="UTF-8"?><a/>',
    b'<?xml version="1.0" encoding=UTF-8?><a/>',
    b'<?xml version="1.0" encoding="UTF-8\'?><a/>',
    b'<?xml version="1.0" encoding="UTF-8?><a/>',
    b'<?xml version="10.0"?><a/>', b'<?xml version="1.01234567890"?><a/>',
    b'<?xml version="1.0\xc3\xa9"?><a/>',
    b'<?xml version="1.0" encoding="UTF-8"?\n><a/>',
    b'<?xml version="1.0" \xc3\xa9?><a/>', b'<?xml\tversion="1.0"\r\n?><a/>',
    b'<?XML version="1.0"?><a/>', b'<?xMl version="1.0"?><a/>',
    b'<?xml-stylesheet href="a"?><a/>', b'<?xmlx?><a/>',
    b'<a><?xml version="1.0"?></a>', b'<a/><?xml version="1.0"?>',
    b'<a><?XML x?></a>', b'<a><?pi?></a>', b'<a><?pi ?></a>',
    b'<a><?pi x?y?></a>', b'<a><?pi', b'<a><?pi x', b'<a><? x?></a>',
    b'<a><?1pi?></a>', b'<a><?p:i x?></a>',
    b"<a/>x", b"<a/><b/>", b"<a/>&amp;", b"<a/>]", b"<a/>abc", b'<a/>"x"',
    b"<a/>%x;", b"<a/><!DOCTYPE a>", b"<a/><![CDATA[x]]>", b"<a/>\x00",
    b"abc<a/>", b"abc <a/>", b"%x;<a/>", b'"lit" <a/>',
    b"<!DOCTYPE a><a/>", b'<!DOCTYPE a PUBLIC "a\tb" "x"><a/>',
    b'<!DOCTYPE a PUBLIC "ok" "x"><a>&u;</a>',
    b'<!DOCTYPE a PUBLIC "ok"><a>&u;</a>', b"<!DOCTYPE a [ %pe; ]><a>&u;</a>",
    b"<!DOCTYPE a [ <!ELEMENT a (#PCDATA)> ]><a>&u;</a>",
    b"<!DOCTYPE a [ junk ]><a/>", b"<!DOCTYPE a [ ] x><a/>",
    b"<!DOCTYPE a SYSTEM><a/>", b"<!DOCTYPE><a/>",
    b"<!DOCTYPE a><!DOCTYPE b><a/>", b"<!doctype a><a/>",
    b"<!DOCTYPE a [ <!-- c --> <?pi d?> ]><a/>", b"<!DOCTYPE a [", b"<!DOCTYPE",
    b"<!DOCTYPE a", b"<!DOCTYPE a [ <!-- ", b"<!DOCTYPE a []", b"<!DOCTYPE a>",
    b'<!DOCTYPE a SYSTEM "x" [ ]><a/>', b"<!DOCTYPE a SYSTEM 'x'><a/>",
    b'<!DOCTYPE a SYSTEM "x><a/>', b"<!DOCTYPE a:b><a:b xmlns:a='u'/>",
    b"<!DOCTYPE 1a><a/>", b"<!DOCTYPE a ]><a/>", b"<!DOCTYPE a><b/>",
    b"<a>&foo;</a>", b'<a b="&foo;"/>', b"<a>&foo;&bar;</b>",
    b'<!DOCTYPE a SYSTEM "x"><a>&foo;&bar;</b>',
    b'<!DOCTYPE a SYSTEM "x"><a>\n&foo;</b>', b"<a>&foo</a>", b"<a>&;</a>",
    b"<a>& b</a>", b"<a>&#;</a>", b"<a>&#x;</a>", b"<a>&#12", b"<a>&#xg;</a>",
    b"<a>&#0;</a>", b"<a>&#1;</a>", b"<a>&#9;&#10;&#13;&#32;</a>",
    b"<a>&#xFFFE;</a>", b"<a>&#xFFFF;</a>", b"<a>&#xFFFD;</a>",
    b"<a>&#xD800;</a>", b"<a>&#xDFFF;</a>", b"<a>&#xE000;</a>",
    b"<a>&#x10FFFF;</a>", b"<a>&#x110000;</a>", b"<a>&#99999999999;</a>",
    b"<a>&#x0000000041;</a>", b"<a>&#X41;</a>", b"<a>&#65</a>",
    b'<a b="&#xD800;"/>', b'<a b="&#0;"/>', b"<a>&LT;</a>", b"<a>&lt</a>",
    b"<a>&amp;amp;</a>", b"<a>&a:b;</a>", b"<a>&1;</a>",
    b"<a>\x00</a>", b"<a>\x01</a>", b"<a>\x08</a>", b"<a>\x0b</a>",
    b"<a>\x0c</a>", b"<a>\x1f</a>", b"<a>\x7f</a>", b"<a>\xc2\x80</a>",
    b"<a>\xef\xbf\xbe</a>", b"<a>\xef\xbf\xbf</a>", b"<a>\xef\xbf\xbd</a>",
    b"<a>\xed\xa0\x80</a>", b"<a>\xed\xbf\xbf</a>", b"<a>\xed\x9f\xbf</a>",
    b"<a>\xee\x80\x80</a>", b"<a>\xc0\x80</a>", b"<a>\xc1\xbf</a>",
    b"<a>\xe0\x80\x80</a>", b"<a>\xe0\x9f\xbf</a>", b"<a>\xf0\x80\x80\x80</a>",
    b"<a>\xf0\x8f\xbf\xbf</a>", b"<a>\xf4\x8f\xbf\xbf</a>",
    b"<a>\xf4\x90\x80\x80</a>", b"<a>\xf5\x80\x80\x80</a>",
    b"<a>\xf8\x88\x80\x80\x80</a>", b"<a>\xff</a>", b"<a>\xfe</a>",
    b"<a>\x80</a>", b"<a>\xbf</a>", b"<a>\xc3</a>", b"<a>\xc3x</a>",
    b"<a>\xe2\x82</a>", b"<a>\xe2\x82x</a>", b"<a>\xf0\x9f\x9a</a>",
    b"<a>\xf0\x9f\x9a", b"<a>\xc3", b"<a>\xe2\x82", b"<a b='\xc3'/>",
    b"<a b='\xff'/>", b"<a\xc3\xa9/>", b"<\xc3\xa9/>", b"<a\xff/>",
    b"<a \xc3\xa9='1'/>", b"<a b\xcc\x81='1'/>", b"<\xcc\x81/>",
    b"<a>]]></a>", b"<a>]]</a>", b"<a>]</a>", b"<a>]]]></a>", b"<a>x]]>",
    b"<a>]>]]&gt;</a>", b"<a><![CDATA[x]]", b"<a><![CDATA[x]]></a>",
    b"<a><![CDATA[]]]]><![CDATA[>]]></a>", b"<a><![CDATA[x", b"<a><![CDAT",
    b"<a><![cdata[x]]></a>", b"<a><![CDATA [x]]></a>", b"<![CDATA[x]]><a/>",
    b"<a><![CDATA[\x01]]></a>", b"<a><![CDATA[\xff]]></a>",
    b"<a><![CDATA[\r\n\r]]></a>", b"<a><![CDATA[]]></a>",
    b"<a><!-- c --></a>", b"<a><!-- c -- d --></a>", b"<a><!-- c ---></a>",
    b"<a><!--></a>", b"<a><!---></a>", b"<a><!----></a>", b"<a><!-- c",
    b"<a><!- c --></a>", b"<a><!-- \x01 --></a>", b"<a><!-- \xff --></a>",
    b"<!-- c --><a/>", b"<!-- c", b"<!--", b"<!", b"<!-", b"<a><!x></a>",
    b"<a>x", b"<a>x]", b"<a>x]]", b"<a>x\r", b"<a>\r</a>\r", b"<a>x</a>\r",
    b"<", b"<a", b"<a ", b"<a b", b"<a b=", b'<a b="', b'<a b="c', b'<a b="c"',
    b"<a/", b"<a>", b"<a><", b"<a></", b"<a></a", b"<a></a ", b"</a>", b"<>",
    b"< a/>", b"<a></a >", b"<a></ a>", b"<a></a b>", b"<a></b>", b"<a><b></a>",
    b"<a><b></a></b>", b"<a></a></a>", b"<a//>", b"<a/ >", b"<a / >",
    b"<a b/>", b"<a b=/>", b"<a b=c/>", b'<a b="1"c="2"/>', b'<a b="1" b="2"/>',
    b'<a b="1" c="2" b="3"/>', b'<a b="<"/>', b'<a b=">"/>', b'<a b="&"/>',
    b"<a b=\"'\" c='\"'/>", b"<a b='1\"/>", b'<a b ="1"/>', b'<a b= "1"/>',
    b'<a\tb\n=\r"1"\r\n/>', b'<a "b"="1"/>', b'<a 1b="1"/>', b'<a b:="1"/>',
    b'<a :b="1"/>', b'<a b:c:d="1"/>', b"<a:b:c/>", b"<:a/>", b"<a:/>",
    b"<1a/>", b"<-a/>", b"<.a/>", b"<a.b-c_d/>", b"<_a/>", b"<a\x00/>",
    b'<a b="x&#10;y\tz\r\nw\rv  u"/>', b'<a b="\x01"/>', b'<a b="1"\x01/>',
    b"<a><b/><b/></a>", b"<a/>\n\n", b"\n\n<a>\n</b>", b"<a>\n\n  </b>",
    b"<a>\r\n\r\n  </b>", b"<a>\r\r  </b>", b"<a>\xc3\xa9\xc3\xa9</b>",
    b"<a>\xe8\x88\xb9</b>", b"<a>\xf0\x9f\x9a\xa2</b>", b"<a>\t</b>",
    b"<a b='\xc3\xa9\n\xe8\x88\xb9'>&x;</a>",
    b'<a xmlns="u}v"/>', b'<a xmlns:p=""/>', b'<a xmlns=""/>',
    b'<p:a xmlns:p="u" p:b="1" xmlns:q="u" q:b="2"/>',
    b'<p:a xmlns:p="u" p:b="1" b="2"/>', b'<a xmlns="u" b="1" xmlns:p="u" '
    b'p:b="2"/>', b"<p:a/>", b'<a p:b="1"/>', b'<a><p:b xmlns:p="u"/><p:c/></a>',
    b'<a xmlns:p="u"><p:b></p:b></a>', b'<a xmlns:p="u"><p:b></q:b></a>',
    b'<a xmlns:p="u" xmlns:q="u"><p:b></q:b></a>',
    b'<a xmlns:p="u" xmlns:p="v"/>', b'<a xmlns="u" xmlns="v"/>',
    b'<a xml:lang="en" xmlns:xml="http://www.w3.org/XML/1998/namespace"/>',
    b"<xml:a/>", b"<xmlns:a/>", b'<a xmlns:xmlns="u"/>',
    b'<a xmlns="http://www.w3.org/2000/xmlns/"/>', b'<a xmlns:xml="u"/>',
    b'<a xmlns="http://www.w3.org/XML/1998/namespace"/>',
    b'<a xmlns:p="http://www.w3.org/XML/1998/namespace"/>',
    b'<a xmlns:p="http://www.w3.org/2000/xmlns/"/>', b'<a xmlns:="u"/>',
    b'<a xmlns:a:b="u"/>', b'<a XMLNS="u"/>', b'<a xmlns:P="u"><p:b/></a>',
    b'<a xmlns="&#x75;" xmlns:p="a&amp;b"><p:b/></a>',
    b'<a xmlns=" u  v "/>', b'<a xmlns="\n"/>', b'<xmlns/>', b'<a xmlns:p/>',
    b"<a xml:space='x' xml:id='1'/>", b"<a xmlfoo='1'/>", b"<xmlfoo/>",
    b"<\x00a\x00/\x00>\x00", b"<\x00a\x00>\x00\xe9\x00<\x00/\x00a\x00>\x00",
    b"<\x00a\x00>\x00<\x00/\x00b\x00>\x00", b"<\x00", b"<\x00a", b"\x00<",
    b"\xef\xbb", b"\xef\xbb\xbf", b"\xef", b"\xef\xbb\xbf<", b"\xef\xbb\xbf ",
    b"\xef\xbb\xbf<a>\xff</a>", b"\xef\xbb\xbf<?xml version='1.0'?><a/>",
    b'<?xml version="1.0" encoding="ISO-8859-1"?><a>\xe9</b>',
    b'\xef\xbb\xbf<?xml version="1.0" encoding="ISO-8859-1"?><a>\xe9</b>',
    b'<?xml version="1.0" encoding="cp1252"?><a>\xe9\xe9</b>',
    b'<?xml version="1.0" encoding="cp1252"?><a>\x80\n\x80</b>',
    b'<?xml version="1.0" encoding="US-ASCII"?><a>ab</b>',
    b"<?xml version?><a/>", b"<?xml  ?><a/>", b"<?xml version ?><a/>",
    b"<?xml version=?><a/>", b"<?xml =?><a/>", b'<?xml version="1.0?><a/>',
    b'<?xml version="1.0" encoding?><a/>',
    b'<?xml version="1.0" standalone?><a/>', b'<?xml version="1.0"  ?><a/>',
    b'<?xml version="1.0" encoding="UTF-8" x?><a/>',
    b'<?xml version="1.0" encoding="UTF-8" standalone?><a/>',
    b'<?xml version="1.0" standalone="no" x?><a/>',
    b'<?xml version="1.0" standalone="no"  x="1"?><a/>',
    b'<?xml version="1.0" encoding ="UTF-8"?><a/>',
    b'<?xml version="1.0" encoding = \'UTF-8\'  standalone = "yes"  ?><a/>',
    b'<?xml version="1.0" encoding="UTF-8" standalone=no?><a/>',
]
for i, document in enumerate(A_DOCUMENTS):
    # As the gpx root where the document has an "a" root: what it comes to
    # then shows in the waypoints, not only in the root's name.
    as_gpx = (document.replace(b"<a", b"<gpx").replace(b"</a", b"</gpx")
              .replace(b"DOCTYPE a", b"DOCTYPE gpx")
              if not document.startswith((b"<\x00", b"\x00")) else document)
    case(f"markup {i}", as_gpx)
    # And as it stands, for the XML reader alone.
    xml_case(f"markup {i} as written", content(document), document)

# A DOCTYPE with declarations of its own. The C++ reader steps over them:
# it does not expand an entity declared there or apply an attribute
# default ("not read here"), and it does not check that a declaration is
# well made ("unchecked": whatever Python says, the C++ reader may read
# the document or refuse it).
SUBSETS = [
    (b'<!DOCTYPE a [<!ENTITY foo "bar">]><a b="&foo;">&foo;</a>',
     "not read here"),
    (b'<!DOCTYPE a [<!ENTITY foo "bar">]><a b="&foo;"/>', "not read here"),
    (b'<!DOCTYPE a [<!ENTITY foo "<b>x</b>">]><a>&foo;</a>', "not read here"),
    (b'<!DOCTYPE a [<!ENTITY foo "bar">]><a>&bar;</a>', None),
    (b'<!DOCTYPE a [<!ENTITY foo "bar">]><a>&foo</a>', None),
    (b'<!DOCTYPE a [<!ENTITY foo "bar">]><a>x</a>', None),
    (b"<!DOCTYPE a [<!ENTITY foo 'bar'><!ENTITY foo 'baz'>]><a>&foo;</a>",
     "not read here"),
    (b'<!DOCTYPE a [ <!ATTLIST a lat CDATA "5"> ]><a/>', "not read here"),
    (b"<!DOCTYPE a [ <!ATTLIST a lat CDATA '5'> ]><a></b>", None),
    (b'<!DOCTYPE a [ <!ATTLIST b lat CDATA "5"> ]><a/>', "not read here"),
    (b"<!DOCTYPE a [ <!ATTLIST a lat CDATA #REQUIRED> ]><a/>", None),
    (b"<!DOCTYPE a [ <!ATTLIST a lat CDATA #IMPLIED lon NMTOKEN #IMPLIED> ]>"
     b"<a lat=' 1  2 ' lon=' 1  2 '/>", "unchecked"),
    (b'<!DOCTYPE a [ <!ENTITY % p "x"> %p; <!ENTITY foo "bar"> ]><a>&foo;</a>',
     None),
    (b'<!DOCTYPE a [ <!ENTITY % p "x"> <!ENTITY foo "bar"> %p; ]><a>&foo;</a>',
     "not read here"),
    (b"<!DOCTYPE a [ %pe; ]><a>&u;</a>", None),
    (b"<!DOCTYPE a [ %pe; ]><a b='&u;'/>", None),
    (b'<!DOCTYPE a [ <!ENTITY foo SYSTEM "x"> ]><a>&foo;</a>', "unchecked"),
    (b'<!DOCTYPE a [ <!ENTITY foo SYSTEM "x"> ]><a b="&foo;"/>', "unchecked"),
    (b'<!DOCTYPE a [ <!ENTITY foo SYSTEM "x" NDATA n> ]><a>&foo;</a>',
     "unchecked"),
    (b'<!DOCTYPE a [ <!ENTITY foo "%p;"> ]><a/>', "unchecked"),
    (b"<!DOCTYPE a [ <!ENTITY foo %p; > ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!ENTITY a ]> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!ENTITY foo> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!BOGUS x> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!ELEMENT a> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!ELEMENT a (b,c)*> <!ELEMENT b EMPTY> ]><a/>", None),
    (b"<!DOCTYPE a [ <!ELEMENT a (#PCDATA)> ]><a>x</a>", None),
    (b"<!DOCTYPE a [ <!NOTATION n PUBLIC 'p'> ]><a/>", None),
    (b"<!DOCTYPE a [ <!-- c --> <?pi d?> ]><a>x</b>", None),
    (b"<!DOCTYPE a [ <![INCLUDE[ ]]> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <a/> ]><a/>", None), (b"<!DOCTYPE a [ ]]><a/>", None),
    (b"<!DOCTYPE a [ x ]><a/>", None), (b"<!DOCTYPE a [ &foo; ]><a/>", None),
    (b"<!DOCTYPE a [ <!ENTITY foo 'a\xffb'> ]><a/>", None),
    (b"<!DOCTYPE a [ <!ENTITY foo 'a&#0;b'> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!ENTITY foo 'a&b'> ]><a/>", "unchecked"),
    (b"<!DOCTYPE a [ <!ENTITY foo 'bar'", None),
    (b"<!DOCTYPE a [ <!ENTITY foo 'bar", None),
    (b"<!DOCTYPE a [ <!ENTITY", None), (b"<!DOCTYPE a [ <!", None),
    (b"<!DOCTYPE a [ <", None), (b"<!DOCTYPE a [ %", None),
    (b"<!DOCTYPE a [ %p", None), (b"<!DOCTYPE a [ %p;", None),
    (b"<!DOCTYPE a [ <?pi", None), (b"<!DOCTYPE a [ ]", None),
    (b"<!DOCTYPE a [ ] ", None), (b"<!DOCTYPE a [ ] >", None),
]
for i, (document, cpp) in enumerate(SUBSETS):
    xml_case(f"internal subset {i}", content(document), document, cpp)
case("an empty file", b"")
case("white space alone", b" \n\t\r\n")
case("text alone", b"not a file of waypoints")
case("a number alone", b"5")
case("a text in quotes alone", b'"waypoints"')
case("a nul byte first", b"\x00<gpx/>")
case("four thousand spaces before the root", b" " * 4095 + b"<gpx/>")
case("more white space than is looked through", b" " * 4096 + b"<gpx/>")
case("more white space than is looked through, then a project",
     b"\n" * 5000 + b'{"waypoints": []}')
nested("a waypoint under five thousand elements", "<gpx>", "<a>", 5000,
       PIER, "</a>", "</gpx>")
nested("three hundred waypoints", gpx("", declaration="")[:-6],
       '<wpt lat="1.5" lon="-2.5"><name> n </name></wpt>\n', 300, "", "",
       "</gpx>")
nested("a long name", '<gpx><wpt lat="1" lon="2"><name>', "long ", 1000,
       "", "", "</name></wpt></gpx>")
nested("an error far down a long file", "<gpx>", "<a>é</a>\n", 3000,
       "<b></c>", "", "</gpx>")

# -- project files ---------------------------------------------


def project(waypoints, **top) -> str:
    return json.dumps({"version": "5.3", "classes": [], "images": [],
                       "waypoints": waypoints, **top}, ensure_ascii=False)


def with_name(spelling: str) -> str:
    """A project of one waypoint whose name is this JSON, as written."""
    return '{"waypoints": [{"lat": 1, "lon": 2, "name": %s}]}' % spelling


def with_lat(spelling: str) -> str:
    return '{"waypoints": [{"lat": %s, "lon": 2, "name": "a"}]}' % spelling


case("a project's waypoints", project([
    {"id": 1, "name": "Pier", "lat": 40.5, "lon": -73.25},
    {"id": 2, "name": "  Fiji mooring ", "lat": -17.0005, "lon": 179.9999},
    {"id": 3, "name": "", "lat": 1, "lon": 2},
    {"lat": 3, "lon": 4}]))
case("a project with nothing else in it", '{"waypoints": []}')
case("a project without waypoints", '{"images": []}')
case("a project known by its format version", '{"format_version": 3}')
case("an object that is no project", '{"points": []}')
case("an empty object", "{}")
case("a list of waypoints is no project", '[{"lat": 1, "lon": 2}]')
case("an empty list", "[]")
case("a list with white space before it", '\n\t [ ]')
for label, value in [("an object", "{}"), ("a text", '"x"'), ("a number", "5"),
                     ("null", "null"), ("true", "true")]:
    case(f"waypoints that are {label}", '{"waypoints": %s}' % value)
case("entries that are not objects", project(
    [5, "text", None, [], [1, 2], True, {"lat": 1, "lon": 2, "name": "ok"},
     {}, {"name": "nowhere"}]))
case("two waypoints entries", '{"waypoints": [{"lat": 1, "lon": 2}], '
     '"waypoints": [{"lat": 3, "lon": 4, "name": "last"}]}')
case("two lats in one entry",
     '{"waypoints": [{"lat": 1, "lon": 2, "lat": 3, "name": "a", "name": 5}]}')
NAMES = [
    '"Pier"', '""', '" "', "5", "2.5", "true", "false", "null", "0", "0.0",
    "-0.0", "-0", "[]", "{}", '[1, "a", null, true, 2.5, {"k": "v"}]',
    '{"a": [1]}', "1e16", "1e-5", "1E5", "123456789012345680.0", "1e22",
    "18446744073709551615", "9223372036854775807", "-9223372036854775808",
    "NaN", "Infinity", "-Infinity", "[NaN, -Infinity, Infinity]", "1e999",
    "-1e999", "[1e999]", "0.1", "1.0", "-1.5", "[0.0, -0.0, 1e16, 1e-5]",
    '["it\'s", "say ' + BS + '"hi' + BS + '"", "both \' and ' + BS + '""]',
    '"tab' + BS + 't new' + BS + 'n return' + BS + 'r"',
    '"' + BS + 'b' + BS + 'f' + BS + '/' + BS + BS + BS + '""',
    '["' + BS + 'b' + BS + 'f' + BS + '/' + BS + BS + '", "' + BS + 'u0007"]',
    '"' + BS + 'u00e9' + BS + 'u8239' + BS + 'ud83d' + BS + 'udea2"',
    '"' + BS + 'u00E9' + BS + 'U00e9"', '"' + BS + 'u00a0padded' + BS + 'u3000"',
    '"' + BS + 'u0000nul"', '[" ' + BS + 'u0085 ' + BS + 'u200b ' + BS
    + 'ue000 ' + BS + 'uffff"]', '"é船"', '["é船", "' + chr(0x85) + '"]',
    '{"a": 1, "b": 2, "a": 3}', '{"": ""}', "[[[[[[]]]]]]",
    '[{"a": {"b": [{"c": null}]}}]', '"a' + chr(0x7F) + 'b"',
]
for i, spelling in enumerate(NAMES):
    case(f"name spelled {i}: {spelling[:40]}", with_name(spelling))
# Half a surrogate pair is U+FFFD in the C++ value, and so in the name;
# str() of Python's value spells it as an escape.
case("a name that is half a surrogate pair",
     with_name('"a' + BS + 'ud83d b"'), below_cpp="differs")
case("a name with the halves of a pair the wrong way round",
     with_name('"' + BS + 'udea2' + BS + 'ud83d"'), below_cpp="differs")
case("a name that is the first half of a pair and another character",
     with_name('"' + BS + 'ud83d' + BS + 'u00e9"'), below_cpp="differs")
# A whole number beyond 64 bits is the nearest floating-point number in
# the C++ value, so a name that is one is spelled as that number.
for label, digits, as_float in [
        ("beyond 64 bits", "123456789012345678901234567890",
         "1.2345678901234568e+29"),
        ("one past 64 bits", "18446744073709551616", "1.8446744073709552e+19"),
        ("of 21 digits", "100000000000000000000", "1e+20"),
        ("one below 64 bits signed", "-9223372036854775809",
         "-9.223372036854776e+18")]:
    case(f"a name that is a whole number {label}", with_name(digits),
         cpp={"source": "project", "skipped": 0,
              "found": [[as_float, 1.0, 2.0]]})
# The text stopping inside an escape, and just after one.
for i, tail in enumerate(["u00e9", "u00e", "u00e9x", "u", "", "n", "q",
                          "ud83d" + BS + "ude0", "ud83d" + BS + "ude00",
                          "ud83d" + BS + "ude00x", "ud83d" + BS + "u",
                          "ud83d" + BS, "ud83d" + BS + "ude0g",
                          "ud83d" + BS + 'ude0g"', "u00g9", "u00g", "u12",
                          "ud83d" + BS + "n", "ud83d" + BS + "q",
                          "ud83d" + BS + "u00e"]):
    case(f"a file that stops in an escape {i}: {tail}",
         '{"waypoints": [{"name": "a' + BS + tail)
LATS = [
    "40.5", '"40.5"', '" 40.5 "', '"4_0.5"', '"abc"', '""', "true", "false",
    "null", "[]", "{}", "[1]", "1e999", "-1e999", "NaN", "Infinity", "90",
    "-90", "90.0000001", "91", "-0.0", "0", '"nan"', '"inf"', '"１２"',
    '"1e1"', "1E1", "9.0e1", "9.0e+1", "9.1e1", "90.00000000000001",
    "89.99999999999999", '"90"', '"0x10"', "1e-400",
]
for i, spelling in enumerate(LATS):
    case(f"lat spelled {i}: {spelling}", with_lat(spelling))
case("a lat that is a whole number beyond a float", with_lat("1" + "0" * 400),
     cpp={"source": "project", "skipped": 1, "found": []})
case("a lat of 4300 digits", with_lat("9" * 4300),
     cpp={"source": "project", "skipped": 1, "found": []})
case("a lat of 4301 digits", with_lat("9" * 4301))
case("a negative lat of 4301 digits", with_lat("-" + "9" * 4301))
case("a name of 4301 digits", with_name("1" + "0" * 4300))
case("a number of 4301 digits with a fraction", with_name("9" * 4301 + ".5"))
case("lon missing", '{"waypoints": [{"lat": 1, "name": "a"}]}')
case("lon beyond the globe",
     '{"waypoints": [{"lat": 1, "lon": 180.0000001}, {"lat": 1, "lon": -180},'
     ' {"lat": 1, "lon": "180"}, {"lat": 1, "lon": 181}]}')
JSON_ERRORS = [
    '"' + BS + 'uZZZZ"', '"' + BS + 'u12"', '"' + BS + 'ud800' + BS + 'uZZZZ"',
    '"' + BS + 'q"', "[1,]", '{"a":1,}', "-", "-x", "01", "1.", "1e", "1e+",
    "[1 2]", '{"a" 1}', "{1:2}", "nul", "Infinit", "-Infinit", "-NaN", '"abc',
    '"a' + BS, '"a\nb"', '"a\tb"', '"a' + chr(0x1F) + 'b"', "", "  ", "1 2",
    "0x10", "+1", ".5", "true false", "[tru]", "tRue", "True", "None",
    "'a'", "[", "{", '{"a"', '{"a":', "[1,", '{"a":1,', '{"a":1 "b"', "[,]",
    "{,}", "[1,,2]", '{"a"::1}', '{"a":1,,}', "]", "}", "[}", "{]", ",", ":",
    "1.5.5", "1e5e5", "--1", "-01", "00", "1_0", "1e0.5", "0e", "0.e1",
    "-.5", "[1]]", "{}}", "//c\n1", "/*c*/1", "1 //c", "\x0b1", "1\x0c",
    chr(0xA0) + "1", chr(0x2028) + "1", chr(0xFEFF) + "1", '"' + chr(0x80) + '"',
]
for i, spelling in enumerate(JSON_ERRORS):
    case(f"json spelled wrongly {i}: {spelling[:30]!r}", with_name(spelling))
case("a byte order mark before a project",
     b"\xef\xbb\xbf" + project([{"lat": 1, "lon": 2}]).encode())
case("white space before a project",
     " \r\n\t" + project([{"lat": 1, "lon": 2, "name": "a"}]))
case("text after a project", project([]) + " x")
case("two projects", project([]) + project([]))
case("a project and a line end", project([{"lat": 1, "lon": 2}]) + "\r\n")
case("an error after line ends of each kind",
     '{\r\n"waypoints":\r[\n\n{"lat": 1,\r\n "lon": 2,, }]}')
case("an error after a line end in a text",
     '{"waypoints": [{"name": "a\r\nb"}]}')
case("an error after characters of more than one byte",
     '{"waypoints": [{"name": "é船' + chr(0x1F6A2) + '", "lat": 1 "lon": 2}]}')
BAD_UTF8 = [b"\xff", b"\xc3", b"\xc3(", b"\xe2\x82", b"\xe2\x82(", b"\xe2(",
            b"\xf0\x9f\x9a", b"\xf0\x9f(", b"\xf0(", b"\xc0\x80", b"\xc1\xbf",
            b"\xe0\x80\x80", b"\xed\xa0\x80", b"\xed\xbf\xbf", b"\xf4\x90\x80\x80",
            b"\xf5\x80\x80\x80", b"\x80", b"\xbf", b"\xfe", b"\xf8\x88\x80\x80\x80",
            b"\xf0\x80\x80\x80", b"\xef\xbb\xbf", b"\xe2\x82\xac\xff"]
for i, raw in enumerate(BAD_UTF8):
    case(f"bytes that are not utf-8 {i} in a name",
         b'{"waypoints": [{"lat": 1, "lon": 2, "name": "ab' + raw + b'"}]}')
    case(f"bytes that are not utf-8 {i} at the end",
         b'{"waypoints": []}' + raw)
case("bytes that are not utf-8 far into the file",
     b'{"waypoints": [' + b" " * 20000 + b'{"name": "\xff"}]}')
case("a project in utf-16", project([{"lat": 1, "lon": 2}]).encode("utf-16"))
case("a project in utf-16 without a mark",
     project([{"lat": 1, "lon": 2}]).encode("utf-16-le"))
case("a project in latin-1",
     project([{"lat": 1, "lon": 2, "name": "café"}]).encode("latin-1"))
nested("a list five hundred deep", '{"waypoints": [{"lat": 1, "lon": 2, '
       '"name": ', "[", 500, '"deep"', "]", "}]}")
nested("a list deeper than is read here", '{"waypoints": [', "[", 1200, "1",
       "]", "]}", cpp="not read here")
nested("objects deeper than is read here", '{"waypoints": ', '{"a": ', 1200,
       "1", "}", "}", cpp="not read here")
nested("a list deeper than Python reads", "", "[", 200000, "", "]", "")
nested("a list left open very deep", '{"waypoints": ', "[", 990, "", "", "")
nested("three hundred waypoints in a project", '{"waypoints": [',
       '{"id": 1, "name": " n ", "lat": 1.5, "lon": -2.5}, ', 300,
       '{"lat": 0, "lon": 0}', "", "]}")

# -- documents cut short and changed, byte by byte ----------------------------

BASES = {
    "gpx": (
        '<?xml version="1.0" encoding="UTF-8" standalone="no"?>\n'
        '<!DOCTYPE gpx SYSTEM "g.dtd">\n<!-- by hand -->\n<?app note?>\n'
        f'<gpx xmlns="{NS11}" xmlns:x="urn:x" version="1.1" '
        'creator=\'Zoë &amp; "co"\'>\n'
        ' <wpt lat="40.5" lon="-73.25">\n'
        '  <name>Piér &lt;1&gt; &#65;<![CDATA[ & ]]></name>\n'
        '  <x:note x:kind="a">n</x:note>\n </wpt>\n'
        ' <wpt lat="x" lon="1"/>\n</gpx>\n').encode("utf-8"),
    "project": (
        '{\n "version": "5.3",\n "waypoints": [\n'
        '  {"id": 1, "name": "Piér ' + BS + '"A' + BS + '" ' + BS + 'u00e9'
        + BS + 'n", "lat": 40.5, "lon": -7.325e1},\n'
        '  {"name": null, "lat": "1", "lon": true, "x": [1, 2.5, false, {}]}\n'
        ' ]\n}\n').encode("utf-8"),
}
PUT = {"gpx": b'<>&"\'/= x:;\n\x00\xff',
       "project": b'{}[],:"' + BS.encode() + b'0-.en x\n\x00\xff'}
ADD = {"gpx": b'<&" x\xff', "project": b'{[,"' + BS.encode() + b'0 '}
BELOW = {"gpx": xml_outcome, "project": json_outcome}


def compact(value) -> str:
    return json.dumps(value, ensure_ascii=False, separators=(",", ":"))


def listed(items) -> str:
    """A JSON list, one item to a line."""
    return "[\n" + ",\n".join(compact(item) for item in items) + "\n]"


def numbers_listed(items) -> str:
    """A JSON list of whole numbers, thirty to a line."""
    return "[\n" + ",\n".join(
        ",".join(str(item) for item in items[start:start + 30])
        for start in range(0, len(items), 30)) + "\n]"


def written(path: Path, parts: dict):
    """A JSON object whose values are already JSON text."""
    path.write_text(
        "{\n" + ",\n".join(f"{compact(key)}: {text}"
                           for key, text in parts.items()) + "\n}\n",
        encoding="utf-8", newline="\n")


derived: dict = {}
derived_count = 0
for base_name, base in BASES.items():
    below = Outcomes()
    below_rows: list = []
    read_rows: list = []

    def derive(data: bytes, with_read: bool = False):
        # What the XML reader or the JSON reader alone makes of it (a
        # result as its hash), and for the files cut short or a byte
        # shorter what read_waypoints does.
        below_rows.append(below.index(for_cpp(
            hashed(BELOW[base_name](data)), data, as_xml=base_name == "gpx")))
        if with_read:
            read_rows.append(index_of(for_cpp(outcome_of(data), data)))

    # The order the C++ tests walk in as well: the document cut at every
    # length; then, byte by byte, that byte dropped and that byte changed
    # for each other byte of "put"; then each byte of "add" put in at
    # every place.
    for at in range(len(base) + 1):
        derive(base[:at], True)
    for at in range(len(base)):
        derive(base[:at] + base[at + 1:], True)
        for value in PUT[base_name]:
            if value != base[at]:
                derive(base[:at] + bytes([value]) + base[at + 1:])
    for at in range(len(base) + 1):
        for value in ADD[base_name]:
            derive(base[:at] + bytes([value]) + base[at:])
    derived_count += len(below_rows)
    derived[base_name] = "{\n" + ",\n".join([
        f'"base": {compact(content(base))}',
        f'"put": {compact(PUT[base_name].hex())}',
        f'"add": {compact(ADD[base_name].hex())}',
        f'"outcomes": {listed(below.listed)}',
        f'"below": {numbers_listed(below_rows)}',
        f'"read": {numbers_listed(read_rows)}']) + "\n}"

BLOB_TEXT = compact({name: data.hex() for name, data in BLOBS.items()})
written(OUT / "read.json", {
    "blobs": BLOB_TEXT, "outcomes": listed(outcomes),
    "cases": listed(cases),
    "derived": "{\n" + ",\n".join(
        f"{compact(name)}: {text}" for name, text in derived.items())
    + "\n}"})
written(OUT / "xml.json", {"blobs": BLOB_TEXT,
                           "outcomes": listed(xml_outcomes.listed),
                           "cases": listed(xml_cases)})
written(OUT / "json.json", {"blobs": BLOB_TEXT,
                            "outcomes": listed(json_outcomes.listed),
                            "cases": listed(json_cases)})

# -- files that cannot be opened ---------------------------------------------


def refusal(path) -> str:
    try:
        W.read_waypoints(path)
    except W.WaypointFileError as error:
        return str(error).replace(str(path), "{path}")
    raise AssertionError(path)


files = {"missing": refusal(SCRATCH / "no such file.gpx"),
         "folder": refusal(SCRATCH)}

# -- writing ---------------------------------------------

WRITES = {
    "plain": (None, [("Pier", 40.7536, -73.9832),
                     ("Fiji mooring", -17.0005, 179.9999),
                     ("WP 3", 41.79, 12.41)]),
    "empty": ("GeoLabeller test", []),
    "names": ("GeoLabeller test", [
        ('a < b & c > d "quoted" \'single\'', 1.0, 2.0),
        ("tab\there\nnew line", 3.0, 4.0),
        ("bell" + chr(7) + " return" + chr(13) + chr(10) + "escape" + chr(27)
         + " delete" + chr(127) + chr(0), 5.0, 6.0),
        ("", 7.0, 8.0), (" ", 9.0, 10.0), (chr(1) + chr(2), 11.0, 12.0),
        ("  padded  ", 13.0, 14.0), ("Åland – 船 " + chr(0x1F6A2), 15.0, 16.0),
        ("]]> &amp; <![CDATA[x]]>", 17.0, 18.0),
        ("next line" + chr(0x85) + " separator" + chr(0x2028) + " last"
         + chr(0xFFFE) + chr(0xFFFF), 19.0, 20.0)]),
    "numbers": ("GeoLabeller test", [
        ("tie", 12.000000005, -0.000000005), ("tie", 0.000000005, 0.000000015),
        ("edge", 89.999999995, -179.999999995), ("zero", 0.0, -0.0),
        ("small", 1e-9, -1e-9), ("smaller", 4e-9, -4e-9),
        ("large", 1e22, -1e22), ("beyond", 123.456, 456.789),
        ("no number", float("nan"), float("inf")),
        ("no number either", -float("nan"), float("-inf")),
        ("long", 45.123456785, 7.123456775), ("whole", 90.0, -180.0)]),
    "creator": ('Zoë\'s "GPS" <v1> & co\ttab\nline\rreturn  two', [
        ("a", 1.5, 2.5)]),
    "many": ("GeoLabeller test", [
        (f"WP {i}", round(rng.uniform(-90, 90), rng.randrange(0, 10)),
         rng.uniform(-180, 180)) for i in range(1, 401)]),
}
writes = []
for name, (creator, waypoints) in WRITES.items():
    path = OUT / "written" / f"{name}.gpx"
    count = W.write_gpx(path, [SimpleNamespace(name=n, lat=lat, lon=lon)
                               for n, lat, lon in waypoints], creator)
    data = path.read_bytes()
    writes.append({
        "case": name, "creator": creator,
        "waypoints": [[n, number(lat), number(lon)]
                      for n, lat, lon in waypoints],
        "count": count, "read": outcome_of(data)})

(OUT / "write.json").write_text(
    json.dumps({"created": CREATED, "app_version": W.app_version(),
                "extension": W.EXTENSION, "cases": writes, "files": files},
               ensure_ascii=True, indent=1),
    encoding="utf-8", newline="\n")

# -- into the project ---------------------------------------------


def brute(have, found):
    """plan_import as it was before the grid: every entry against every
    waypoint before it."""
    filed = [(n.strip().casefold(), lat, lon) for _i, n, lat, lon in have]
    fresh, already = [], 0
    for index, (n, lat, lon) in enumerate(found):
        key = n.strip().casefold()
        if any(W.same_place(lat, lon, a, b) and (not key or key == k)
               for k, a, b in filed):
            already += 1
            continue
        fresh.append(index)
        filed.append((key, lat, lon))
    return fresh, already


plans = []


def plan(name: str, have, found, next_id=None):
    """``have``: (name, lat, lon) of the project's waypoints, ids from 1;
    ``found``: (name, lat, lon) of the file's."""
    p = L.LabelProject()
    have = [(i, n, lat, lon) for i, (n, lat, lon) in enumerate(have, 1)]
    for i, n, lat, lon in have:
        p.waypoints.append(L.Waypoint(id=i, name=n, lat=lat, lon=lon))
    p._next_waypoint_id = next_id or len(have) + 1
    entries = [W.Found(n, lat, lon) for n, lat, lon in found]
    new, already = W.plan_import(p, entries)
    where = {id(entry): index for index, entry in enumerate(entries)}
    fresh = [where[id(entry)] for entry in new]
    assert (fresh, already) == brute(have, found), name
    made = W.apply_import(p, new)
    plans.append({
        "name": name, "next_id": next_id or len(have) + 1,
        "have": [[i, n, number(lat), number(lon)] for i, n, lat, lon in have],
        "found": [[n, number(lat), number(lon)] for n, lat, lon in found],
        "fresh": fresh, "already": already,
        "made": [[wp.id, wp.name, number(wp.lat), number(wp.lon)]
                 for wp in made],
        "next_id_after": p._next_waypoint_id})


T = W.SAME_PLACE_DEG
PIER_AT = (40.5, -73.25)
plan("an empty project takes every entry", [],
     [("Pier", *PIER_AT), ("", 1.0, 2.0), ("Fiji", -17.0005, 179.9999)])
plan("the same file a second time adds nothing",
     [("Pier", *PIER_AT), ("WP 2", 1.0, 2.0), ("Fiji", -17.0005, 179.9999)],
     [("Pier", *PIER_AT), ("", 1.0, 2.0), ("Fiji", -17.0005, 179.9999)])
plan("an unnamed entry at a named waypoint is here already",
     [("Pier", *PIER_AT)], [("", *PIER_AT), ("  ", *PIER_AT),
                            (chr(0xA0) + chr(0x3000), *PIER_AT)])
plan("another name at the same place is new",
     [("Pier", *PIER_AT)], [("Jetty", *PIER_AT), ("Pier 2", *PIER_AT)])
plan("case and padding aside", [("Pier", *PIER_AT), ("Straße", 1.0, 2.0),
                                ("ǅ", 3.0, 4.0), ("İstanbul", 5.0, 6.0)],
     [("  PIER ", *PIER_AT), ("pier", *PIER_AT), ("STRASSE", 1.0, 2.0),
      ("strasse" + chr(0x3000), 1.0, 2.0), ("ǆ", 3.0, 4.0), ("Ǆ", 3.0, 4.0),
      ("istanbul", 5.0, 6.0), ("i̇stanbul", 5.0, 6.0), ("Pier" + chr(0x200B),
                                                        *PIER_AT)])
plan("a project waypoint with padding in its name",
     [("  Pier  ", *PIER_AT), (chr(0xA0) + "Jetty", 1.0, 2.0), ("", 3.0, 4.0),
      (" ", 5.0, 6.0)],
     [("pier", *PIER_AT), ("JETTY", 1.0, 2.0), ("named", 3.0, 4.0),
      ("", 3.0, 4.0), ("", 5.0, 6.0), ("x", 5.0, 6.0)])
plan("the tolerance is a ten-millionth of a degree, on each axis",
     [("a", 10.0, 20.0)],
     [("a", 10.0 + T, 20.0), ("a", 10.0, 20.0 - T), ("a", 10.0 + T, 20.0 + T),
      ("a", 10.0 + 1.01 * T, 20.0), ("a", 10.0, 20.0 + 1.01 * T),
      ("a", 10.0 - 0.99 * T, 20.0 + 0.99 * T), ("a", 10.0 + 2 * T, 20.0),
      ("a", 10.0000001, 20.0), ("a", 10.00000011, 20.0),
      ("a", 9.9999999, 20.0000001), ("a", 9.99999989, 20.0)])
plan("the file's own repeats are added once", [],
     [("a", 1.0, 2.0), ("a", 1.0, 2.0), ("A ", 1.0 + T / 2, 2.0),
      ("", 1.0, 2.0), ("b", 1.0, 2.0), ("b", 1.0, 2.0), ("", 3.0, 4.0),
      ("", 3.0, 4.0), ("c", 3.0, 4.0), ("", 3.0, 4.0), ("c", 3.0, 4.0)])
plan("a chain of entries each within reach of the one before", [],
     [("", 5.0 + k * 0.9 * T, 6.0) for k in range(8)])
plan("around zero and the edges of the globe",
     [("a", 0.0, 0.0), ("b", -0.0, 180.0), ("c", 90.0, -180.0),
      ("d", -90.0, 0.0)],
     [("a", -0.0, -0.0), ("a", T, -T), ("a", -T, T), ("a", 1.5 * T, 0.0),
      ("b", 0.0, 180.0 - T), ("b", 0.0, -180.0), ("c", 90.0 - T, -180.0 + T),
      ("c", 90.0, 180.0), ("d", -90.0 + T / 2, T / 2), ("", 0.0, 0.0)])
plan("positions no grid holds",
     [("a", float("nan"), 1.0), ("b", float("inf"), 2.0), ("c", 1e300, 3.0),
      ("d", 1e308, -1e308), ("e", 4.0, float("-inf"))],
     [("a", float("nan"), 1.0), ("b", float("inf"), 2.0), ("c", 1e300, 3.0),
      ("c", 1e300, 3.0 + T / 2), ("d", 1e308, -1e308), ("", 1e308, -1e308),
      ("e", 4.0, float("-inf")), ("f", 1e17, 1e17), ("f", 1e17, 1e17),
      ("", 1e17 + 16, 1e17), ("g", 2.0 ** 60, 5.0), ("g", 2.0 ** 60, 5.0 + T),
      ("g", 2.0 ** 60 + 256, 5.0), ("h", float("nan"), float("nan")),
      ("h", float("nan"), float("nan")), ("", float("inf"), 2.0)])
plan("names given to what is added", [("Pier", *PIER_AT)],
     [("", 1.0, 2.0), ("  Jetty  ", 3.0, 4.0), (chr(0x3000), 5.0, 6.0),
      (chr(0xA0) + "Fiji" + chr(0x2003), 7.0, 8.0), ("WP 2", 9.0, 10.0),
      ("\t", 11.0, 12.0), ("a\tb", 13.0, 14.0)], next_id=7)

# Many waypoints on a fine lattice, the file's entries a part of a
# tolerance off them: every answer is one a cell edge could get wrong.
NAMES_POOL = ["", "", "pier", "Pier", " PIER ", "jetty", "Jetty", "Straße",
              "strasse", "x"]
for seed, origin in enumerate([(40.5, -73.25), (-0.00000005, 0.00000005),
                               (-33.0000001, 179.9999999), (89.9999, -180.0)]):
    lattice = [(origin[0] + rng.randrange(-20, 20) * T / 2,
                origin[1] + rng.randrange(-20, 20) * T / 2)
               for _ in range(120)]
    have = [(rng.choice(NAMES_POOL), lat, lon) for lat, lon in lattice]
    found = []
    for _ in range(300):
        lat, lon = rng.choice(lattice)
        found.append((rng.choice(NAMES_POOL),
                      lat + rng.choice([0, 0.5, -0.5, 1, -1, 1.5, -1.5, 2]) * T,
                      lon + rng.choice([0, 0.5, -0.5, 1, -1, 1.5, -1.5, 2]) * T))
    plan(f"a lattice of waypoints a part of the tolerance apart, {seed}",
         have, found)

PAIRS = [(1.0, 2.0, 1.0, 2.0), (1.0, 2.0, 1.0 + T, 2.0 - T),
         (1.0, 2.0, 1.0 + 1.01 * T, 2.0), (1.0, 2.0, 1.0, 2.0 + 1.01 * T),
         (0.0, 0.0, -0.0, -0.0), (0.0, 0.0, T, T), (0.0, 0.0, T, 1.0000001 * T),
         (10.0, 20.0, 10.0000001, 20.0), (10.0, 20.0, 10.00000011, 20.0),
         (float("nan"), 0.0, float("nan"), 0.0), (float("inf"), 0.0,
                                                  float("inf"), 0.0),
         (1e300, 1.0, 1e300, 1.0), (90.0, 180.0, 90.0, -180.0),
         (-90.0, -180.0, -90.0 + T, -180.0 + T)]
for _ in range(200):
    lat, lon = rng.uniform(-90, 90), rng.uniform(-180, 180)
    PAIRS.append((lat, lon, lat + rng.choice([0, 0.5, 1, -1, 1.2, -2]) * T,
                  lon + rng.choice([0, 0.5, 1, -1, 1.2, -2]) * T))
pairs = [[number(a), number(b), number(c), number(d), W.same_place(a, b, c, d)]
         for a, b, c, d in PAIRS]

(OUT / "plan.json").write_text(
    json.dumps({"same_place_deg": W.SAME_PLACE_DEG, "plans": plans,
                "pairs": pairs}, ensure_ascii=True,
               separators=(",", ":")).replace('{"name":', '\n{"name":'),
    encoding="utf-8", newline="\n")

raised = sorted({o["raises"].split(":")[0] for o in outcomes if "raises" in o})
print(f"waypoint_io: {len(cases)} files by hand, "
      f"{derived_count} derived, {len(xml_cases)} as XML, "
      f"{len(json_cases)} as JSON, "
      f"{len(outcomes)} outcomes ({sum(1 for o in outcomes if 'cpp' in o)} "
      f"with a C++ answer of their own; Python raised {', '.join(raised)}), "
      f"{len(writes)} written, {len(plans)} plans, {len(pairs)} pairs")
for outcome in outcomes:
    if "raises" in outcome and "cpp" not in outcome:
        print("  no C++ answer:", outcome["raises"][:100])
