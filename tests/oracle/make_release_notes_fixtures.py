"""Expected results for the C++ release-notes reader, written by the Python app.

Run from the repository root with the app's own environment:

    ../python/.venv/Scripts/python.exe tests/oracle/make_release_notes_fixtures.py

It writes tests/fixtures/release_notes/cases.json. The file is
committed, so a C++ test run needs no Python; run this again only when
app/release_notes.py changes how it reads the notes.

What it writes: texts - the newest releases of the app's own notes, and
made-up notes that try the reader's edges - each with the releases
app.release_notes.parse finds in it.
"""
import json
import os
import sys
import tempfile
from pathlib import Path

os.environ.setdefault("GEOLABELLER_SETTINGS_DIR", tempfile.mkdtemp())
os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")
CPP = Path(__file__).resolve().parents[2]     # this repository
ROOT = CPP.parent / "python"                  # the Python app, beside it
sys.path.insert(0, str(ROOT))

from app import release_notes as R                          # noqa: E402

OUT = CPP / "tests" / "fixtures" / "release_notes"
OUT.mkdir(parents=True, exist_ok=True)

NBSP = chr(0xA0)
THIN = chr(0x2009)
LINE_SEP = chr(0x2028)
ARABIC_2 = chr(0x662)

# The app's own notes, as far as the eighth release heading.
real = (ROOT / "docs" / "RELEASE_NOTES.md").read_text(encoding="utf-8")
lines, seen = [], 0
for line in real.splitlines(keepends=True):
    if R.HEADING.match(line.rstrip()):
        seen += 1
        if seen > 8:
            break
    lines.append(line)
excerpt = "".join(lines)

texts = [
    excerpt,
    "",
    "No release here.\n\n* a list nobody owns\n",
    "## 1.0.0 (2026-01-02)\n",
    "## 1.0.0 (2026-01-02) - First\n\nOne paragraph\nof two lines.\n\n"
    "Another.\n",
    # A title's own spaces; a heading that is not one.
    "## 1.2.3 (2026-01-02) -   Spaced title  \nText.\n"
    "## 1.2.4 (2026-01-03) extra\nStill 1.2.3.\n"
    "## 1.2 (2026-01-03)\n## 1.2.5 (2026-1-03)\n## 1.2.6 (2026-01-03) -\n"
    "## 1.2.7 (2026-01-03) - \n### 1.2.8 (2026-01-03)\n"
    " ## 1.2.9 (2026-01-03)\n##  1.3.0 (2026-01-03)\n"
    "## 1.3.1 (2026-01-03)-x\n## 1.3.2 (2026-01-03) - x - y\n",
    # Lists: the three markers, wrapped items, blank lines between items,
    # a paragraph that ends the list, an indented line with no list.
    "## 2.0.0 (2026-02-03)\n"
    "* star one\n  wrapped\n\twrapped by a tab\n* star two\n\n"
    "- dash after a blank\n\n  still the dash item\n"
    "12. numbered\nnot indented: a paragraph\n  indented, no list now\n"
    "- a new list\n",
    # Markers that are not markers.
    "## 2.0.1 (2026-02-03)\n*no space\n-no space\n1.no space\n1 . no\n"
    "*\n-\n3.\n+ plus\n* \n- x\n",
    # Line ends and spaces of every kind.
    "## 2.1.0 (2026-02-03) - Ends\r\nline one\r\nline two\r\rnext\x0cform"
    "\x0bvertical" + LINE_SEP + "separated\x1cfs\x85nel\n",
    "## 2.1.1 (2026-02-03)\n*" + NBSP + "nbsp after the star\n"
    "-" + THIN + THIN + "thin spaces\n" + NBSP + "indented by nbsp\n"
    "para" + NBSP + "\n" + NBSP + "\nnext para\n",
    # Digits of another script are digits to the reader.
    "## 1." + ARABIC_2 + ".3 (2026-01-02)\n" + ARABIC_2 + ". item\n",
    # Trailing spaces, text before the first heading, two releases.
    "# Title\n\nIntro.\n\n## 3.0.0 (2026-03-04) - Three   \n\nA.  \n\n"
    "## 2.9.9 (2026-03-01)\n- only item   \n   \n- second\n\nTail.\n",
    # No newline at the end; a list at the very end.
    "## 3.0.1 (2026-03-04)\npara\n* item",
]


def block(kind, content):
    if kind == "p":
        return {"list": False, "text": content}
    return {"list": True, "items": content}


cases = []
for text in texts:
    cases.append({
        "text": text,
        "releases": [{"version": release.version, "date": release.date,
                      "title": release.title,
                      "blocks": [block(*b) for b in release.blocks]}
                     for release in R.parse(text)]})

(OUT / "cases.json").write_text(
    json.dumps(cases, ensure_ascii=True, indent=1), encoding="utf-8")
print(f"{len(cases)} texts, "
      f"{sum(len(c['releases']) for c in cases)} releases -> {OUT}")
