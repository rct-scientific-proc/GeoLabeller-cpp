"""The pages of the How-To guide: how fpdf2 is told to lay them out.

Nothing here knows what the guide says. ``Guide`` gives the builder the few
kinds of block the guide is made of - a chapter heading, a paragraph, a
numbered list, a table of keys or of menu items, a tip, a picture with its
caption - and ``Pictures`` turns a saved window into what the PDF holds of
it: the part that is shown, stored the smaller of two ways.

Text is checked as it is laid out: the built-in fonts hold Latin-1 only, and
a character outside it would come out as a question mark.
"""
from __future__ import annotations

import io
from datetime import date
from pathlib import Path

from fpdf import FPDF
from fpdf.enums import XPos, YPos
from PIL import Image

PAGE_W = 210.0
MARGIN = 18.0
BODY_W = PAGE_W - 2 * MARGIN
INK = (17, 17, 17)
MUTED = (110, 110, 110)
RULE = (200, 200, 200)
TIP_BG = (240, 245, 238)
TIP_RULE = (120, 170, 110)
ACCENT = (25, 70, 120)

# A picture's pixel on the page, in mm, for a part cut out of the window. A
# whole window is fitted to the width of the text.
PIXEL_MM = 0.17
JPEG_QUALITY = 76
# Where a page's text starts and where it must end.
TOP = MARGIN + 3
BOTTOM = 297.0 - 20
# A chapter starts where the one before ended when this much of the page is
# left; with less, it starts a page.
CHAPTER_ROOM = 95.0
# What a heading inside a chapter takes of the page.
HEADING_ROOM = 9.5


class Unwritable(Exception):
    """Text the PDF's fonts cannot write, or that would be read as markup."""


def checked(text: str) -> str:
    try:
        text.encode("latin-1")
    except UnicodeEncodeError as problem:
        bad = text[problem.start:problem.end]
        raise Unwritable(f"not in Latin-1: {bad!r} in: {text[:90]}") from None
    # ** is bold; these three would be read as italics, underline and
    # struck-through.
    for marker in ("__", "--", "~~"):
        if marker in text:
            raise Unwritable(f"{marker!r} would be read as markup in: "
                             f"{text[:90]}")
    return text


def flowed(text: str) -> str:
    """A paragraph written over several source lines, as one line."""
    return " ".join(text.split())


class Pictures:
    """The saved windows as the PDF holds them."""

    def __init__(self, scratch: Path):
        self.scratch = scratch
        self.made: dict[tuple, tuple[Path, int, int]] = {}
        self.bytes = 0

    def prepared(self, source: Path, crop) -> tuple[Path, int, int]:
        """The file to embed for ``source`` cut to ``crop``, and its size in
        pixels. ``crop``: None for the whole window, (left, top, right,
        bottom), or ("middle", width, height)."""
        key = (source, crop)
        if key in self.made:
            return self.made[key]
        image = Image.open(source).convert("RGB")
        width, height = image.size
        if crop is not None:
            if crop[0] == "middle":
                w, h = min(crop[1], width), min(crop[2], height)
                left, top = (width - w) // 2, (height - h) // 2
                box = (left, top, left + w, top + h)
            else:
                box = (max(0, crop[0]), max(0, crop[1]),
                       min(width, crop[2]), min(height, crop[3]))
            image = image.crop(box)
        # Imagery compresses best as a JPEG; a dialog of flat colours is
        # smaller, and sharper, as a PNG of its few colours.
        jpeg = io.BytesIO()
        image.save(jpeg, "JPEG", quality=JPEG_QUALITY, subsampling=0,
                   optimize=True)
        png = io.BytesIO()
        image.quantize(256, method=Image.Quantize.MEDIANCUT,
                       dither=Image.Dither.NONE).save(png, "PNG", optimize=True)
        as_png = png.tell() <= jpeg.tell()
        data = (png if as_png else jpeg).getvalue()
        out = self.scratch / f"{len(self.made):03d}_{source.stem}" \
                             f"{'.png' if as_png else '.jpg'}"
        out.write_bytes(data)
        self.bytes += len(data)
        self.made[key] = (out, image.size[0], image.size[1])
        return self.made[key]


class Guide(FPDF):
    def __init__(self, version: str, pictures: Pictures, running_title: str,
                 contents_pages: int = 1):
        super().__init__(format="A4", unit="mm")
        self.version = version
        self.pictures = pictures
        self.running_title = running_title
        self.contents_pages = contents_pages
        self.set_margins(MARGIN, MARGIN, MARGIN)
        self.set_auto_page_break(True, margin=20)
        self.set_title(running_title)
        self.set_creator("cpp/docs/build_howto.py")
        self.figures = 0
        self.after_part = False
        # A heading is not drawn when it is asked for, but with the block
        # that follows it, on the page that block is on: ("chapter" or
        # "h2", its text).
        self.pending: tuple[str, str] | None = None

    # -- every page ----------------------------------------------------------

    def header(self):
        if self.page_no() == 1:
            return
        self.set_font("Helvetica", "", 8)
        self.set_text_color(*MUTED)
        self.set_xy(MARGIN, 9)
        self.cell(BODY_W, 5, checked(self.running_title), align="L")
        self.set_xy(MARGIN, 9)
        self.cell(BODY_W, 5, checked(f"Version {self.version}"), align="R")
        self.set_draw_color(*RULE)
        self.set_line_width(0.2)
        self.line(MARGIN, 15, PAGE_W - MARGIN, 15)
        self.set_xy(MARGIN, TOP)
        self.set_text_color(*INK)

    def footer(self):
        if self.page_no() == 1:
            return
        self.set_y(-13)
        self.set_font("Helvetica", "", 8)
        self.set_text_color(*MUTED)
        self.cell(0, 5, f"Page {self.page_no()}", align="C")
        self.set_text_color(*INK)

    # -- the first pages -----------------------------------------------------

    def title_page(self, icon: Path | None, subtitle: str, blurb: list[str]):
        self.add_page()
        self.set_y(62)
        if icon is not None:
            self.image(str(icon), x=(PAGE_W - 30) / 2, w=30)
            self.ln(8)
        self.set_font("Helvetica", "B", 26)
        self.set_text_color(*ACCENT)
        self.cell(0, 12, "GeoLabeller", align="C",
                  new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.set_font("Helvetica", "", 16)
        self.set_text_color(*INK)
        self.cell(0, 9, checked(subtitle), align="C",
                  new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.ln(5)
        self.set_draw_color(*RULE)
        self.line(PAGE_W / 2 - 30, self.get_y(), PAGE_W / 2 + 30, self.get_y())
        self.ln(6)
        self.set_font("Helvetica", "", 10.5)
        self.set_text_color(*MUTED)
        self.cell(0, 6, checked(f"Version {self.version}"), align="C",
                  new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.cell(0, 6, date.today().strftime("Generated %d %B %Y"), align="C",
                  new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.ln(14)
        self.set_font("Helvetica", "", 10)
        self.set_text_color(*INK)
        for paragraph in blurb:
            self.set_x(MARGIN + 22)
            self.multi_cell(BODY_W - 44, 5.2, checked(flowed(paragraph)),
                            align="C", new_x=XPos.LMARGIN, new_y=YPos.NEXT)
            self.ln(2.5)

    def contents(self):
        """The pages the table of contents will be written on, once every
        chapter has a page number. fpdf2 must be told how many pages that
        will be, and refuses any other number: the builder tries one, then
        two. It leaves a new page open after them."""
        self.add_page()
        self.insert_toc_placeholder(lambda pdf, outline: pdf.write_contents(outline),
                                    pages=self.contents_pages)

    def at_top(self) -> bool:
        """Nothing has been written on this page yet."""
        return self.page_no() > 0 and self.get_y() <= TOP + 0.01

    def write_contents(self, outline):
        self.set_xy(MARGIN, TOP)
        self.set_font("Helvetica", "B", 15)
        self.set_text_color(*ACCENT)
        self.cell(0, 9, "Contents", new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.ln(2)
        # Two columns: the chapters are many and their titles short.
        gap = 8.0
        column_w = (BODY_W - gap) / 2
        top = self.get_y()
        bottom = self.h - 22
        column = 0
        left = MARGIN
        for entry in outline:
            if entry.level == 0:
                height, size, style, colour, indent = 6.4, 10, "B", ACCENT, 0.0
            elif entry.level == 1:
                height, size, style, colour, indent = 4.8, 9, "B", INK, 3.0
            else:
                height, size, style, colour, indent = 4.0, 8, "", MUTED, 8.0
            # A heading is not left alone at the foot of a column.
            room = height + (10.0 if entry.level < 2 else 0.0)
            if self.get_y() + room > bottom:
                column += 1
                if column == 2:
                    column = 0
                    self._perform_page_break()
                    top = TOP
                left = MARGIN + column * (column_w + gap)
                self.set_y(top)
            if entry.level == 0 and self.get_y() > top:
                self.ln(1.8)
            link = self.add_link(page=entry.page_number)
            number_w = 8.0
            name_w = column_w - indent - number_w
            name = checked(entry.name)
            # A title too long for its column is written smaller, not over
            # its page number.
            self.set_font("Helvetica", style, size)
            wide = self.get_string_width(name) + 2.0
            if wide > name_w:
                self.set_font("Helvetica", style, size * name_w / wide)
            self.set_text_color(*colour)
            self.set_x(left + indent)
            self.cell(name_w, height, name, link=link)
            self.set_font("Helvetica", "", size)
            self.set_text_color(*MUTED)
            self.cell(number_w, height, str(entry.page_number), align="R",
                      link=link, new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.set_text_color(*INK)

    # -- headings ------------------------------------------------------------

    def keep_together(self, mm: float):
        if self.will_page_break(mm):
            self.add_page()

    def part(self, text: str):
        """A group of chapters: always the top of a page."""
        self.begin(0)
        if not self.at_top():
            self.add_page()
        self.start_section(checked(text), level=0)
        self.set_font("Helvetica", "B", 10)
        self.set_text_color(*MUTED)
        self.cell(0, 6, checked(text.upper()), new_x=XPos.LMARGIN,
                  new_y=YPos.NEXT)
        self.set_draw_color(*ACCENT)
        self.set_line_width(0.5)
        self.line(MARGIN, self.get_y() + 0.5, PAGE_W - MARGIN,
                  self.get_y() + 0.5)
        self.set_line_width(0.2)
        self.ln(6)
        self.set_text_color(*INK)
        self.after_part = True

    def chapter(self, number: int, title: str):
        """A chapter's heading: under its part's banner, or below the
        chapter before it under a rule, or - with little of the page left -
        at the top of the next."""
        self.begin(0)
        self.pending = ("chapter", checked(f"{number}. {title}"))

    def h2(self, text: str):
        # Under a chapter's heading, the two go on the page together.
        self.begin(HEADING_ROOM + 10)
        self.pending = ("h2", checked(text))

    def begin(self, room: float):
        """Every block calls this before it draws, with the height it must
        have under a heading: the heading that is waiting is drawn now, on
        a new page if the block would not fit under it on this one."""
        if self.pending is None:
            return
        kind, text = self.pending
        self.pending = None
        if kind == "chapter":
            if self.after_part or self.at_top():
                pass
            elif self.get_y() + max(CHAPTER_ROOM, 26 + room) > BOTTOM:
                self.add_page()
            else:
                self.ln(5)
                self.set_draw_color(*RULE)
                self.set_line_width(0.2)
                self.line(MARGIN, self.get_y(), PAGE_W - MARGIN, self.get_y())
                self.ln(6)
            self.after_part = False
            self.start_section(text, level=1)
            self.set_font("Helvetica", "B", 15)
            self.set_text_color(*ACCENT)
            self.multi_cell(0, 8, text, align="L", new_x=XPos.LMARGIN,
                            new_y=YPos.NEXT)
            self.ln(1.5)
        else:
            self.keep_together(HEADING_ROOM + room)
            if not self.at_top():
                self.ln(2.5)
            self.start_section(text, level=2)
            self.set_font("Helvetica", "B", 11.5)
            self.set_text_color(*INK)
            self.multi_cell(0, 6, text, align="L", new_x=XPos.LMARGIN,
                            new_y=YPos.NEXT)
            self.ln(0.8)
        self.set_text_color(*INK)

    # -- text ----------------------------------------------------------------

    def body(self, text: str):
        self.begin(10)
        self.set_font("Helvetica", "", 9.5)
        self.set_text_color(*INK)
        self.multi_cell(0, 4.8, checked(flowed(text)), align="L", markdown=True,
                        new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.ln(1.6)

    def steps(self, items: list[str]):
        self.begin(12)
        self.set_text_color(*INK)
        for number, item in enumerate(items, 1):
            self.keep_together(10)
            self.set_font("Helvetica", "B", 9.5)
            self.set_x(MARGIN + 2)
            self.cell(7, 4.8, f"{number}.")
            self.set_font("Helvetica", "", 9.5)
            self.multi_cell(BODY_W - 9, 4.8, checked(flowed(item)), align="L",
                            markdown=True, new_x=XPos.LMARGIN, new_y=YPos.NEXT)
            self.ln(0.7)
        self.ln(1.2)

    def bullets(self, items: list[str]):
        self.begin(12)
        self.set_text_color(*INK)
        for item in items:
            self.keep_together(10)
            self.set_font("Helvetica", "", 9.5)
            self.set_x(MARGIN + 3)
            self.cell(4, 4.8, "-")
            self.multi_cell(BODY_W - 7, 4.8, checked(flowed(item)), align="L",
                            markdown=True, new_x=XPos.LMARGIN, new_y=YPos.NEXT)
            self.ln(0.6)
        self.ln(1.2)

    def table(self, rows: list[tuple[str, str]], first: float = 46.0):
        """Two columns: a key or a menu item, and what it does."""
        self.begin(14)
        self.set_text_color(*INK)
        self.set_draw_color(*RULE)
        for name, what in rows:
            self.set_font("Helvetica", "", 9)
            lines = self.multi_cell(BODY_W - first - 2, 4.5,
                                    checked(flowed(what)), align="L",
                                    markdown=True, dry_run=True, output="LINES")
            self.set_font("Helvetica", "B", 9)
            names = self.multi_cell(first - 2, 4.5, checked(name), align="L",
                                    dry_run=True, output="LINES")
            height = 4.5 * max(len(lines), len(names)) + 1.6
            self.keep_together(height)
            top = self.get_y()
            self.set_xy(MARGIN + 1, top + 0.8)
            self.multi_cell(first - 2, 4.5, name, align="L",
                            new_x=XPos.LMARGIN, new_y=YPos.NEXT)
            self.set_font("Helvetica", "", 9)
            self.set_xy(MARGIN + first, top + 0.8)
            self.multi_cell(BODY_W - first - 2, 4.5, flowed(what), align="L",
                            markdown=True, new_x=XPos.LMARGIN, new_y=YPos.NEXT)
            self.set_y(top + height)
            self.line(MARGIN, top + height, PAGE_W - MARGIN, top + height)
        self.ln(3)

    def tip(self, text: str, label: str = "Tip"):
        text = checked(flowed(f"**{label}.** {text}"))
        self.set_font("Helvetica", "", 9)
        lines = self.multi_cell(BODY_W - 8, 4.5, text, align="L", markdown=True,
                                dry_run=True, output="LINES")
        height = 4.5 * len(lines) + 4
        self.begin(height + 2)
        self.keep_together(height + 2)
        top = self.get_y()
        self.set_fill_color(*TIP_BG)
        self.rect(MARGIN, top, BODY_W, height, style="F")
        self.set_draw_color(*TIP_RULE)
        self.set_line_width(0.8)
        self.line(MARGIN + 0.4, top, MARGIN + 0.4, top + height)
        self.set_line_width(0.2)
        self.set_xy(MARGIN + 5, top + 2)
        self.set_text_color(*INK)
        self.multi_cell(BODY_W - 8, 4.5, text, align="L", markdown=True,
                        new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.set_y(top + height + 3)

    # -- pictures ------------------------------------------------------------

    def _caption(self, text: str):
        self.set_font("Helvetica", "I", 8.5)
        self.set_text_color(*MUTED)
        self.set_x(MARGIN + 8)
        self.multi_cell(BODY_W - 16, 4.1, checked(flowed(text)), align="C",
                        new_x=XPos.LMARGIN, new_y=YPos.NEXT)
        self.set_text_color(*INK)
        self.ln(3.2)

    def _caption_height(self, text: str) -> float:
        self.set_font("Helvetica", "I", 8.5)
        lines = self.multi_cell(BODY_W - 16, 4.1, checked(flowed(text)),
                                align="C", dry_run=True, output="LINES")
        return 4.1 * len(lines) + 3.2

    def figure(self, source: Path, caption: str, crop=None,
               width: float | None = None):
        """One picture, centred, with its caption below. ``width``: mm on
        the page; left out, a whole window fills the text's width and a
        part of one is shown a little larger."""
        path, w, h = self.pictures.prepared(source, crop)
        if width is None:
            width = BODY_W if crop is None else min(BODY_W, w * PIXEL_MM)
        height = width * h / w
        # No taller than a page, under the heading that is waiting for it.
        room = BOTTOM - TOP - self._caption_height(caption) - 4
        if self.pending is not None:
            room -= 30
        if height > room:
            width *= room / height
            height = room
        self.begin(height + self._caption_height(caption) + 3)
        self.keep_together(height + self._caption_height(caption) + 2)
        self.ln(1.0)
        x = MARGIN + (BODY_W - width) / 2
        y = self.get_y()
        self.image(str(path), x=x, y=y, w=width, h=height)
        self.set_draw_color(*RULE)
        self.set_line_width(0.2)
        self.rect(x, y, width, height)
        self.set_y(y + height + 1.6)
        self._caption(caption)
        self.figures += 1

    def stack(self, sources: list[tuple[Path, object]], caption: str):
        """Strips one under another under one caption, each (file, crop),
        all at the scale that fits the widest to the text."""
        gap = 1.6
        made = [self.pictures.prepared(source, crop) for source, crop in sources]
        scale = min(PIXEL_MM * 1.15, BODY_W / max(w for _path, w, _h in made))
        height = sum(h for _path, _w, h in made) * scale + gap * (len(made) - 1)
        self.begin(height + self._caption_height(caption) + 3)
        self.keep_together(height + self._caption_height(caption) + 2)
        self.ln(1.0)
        y = self.get_y()
        self.set_draw_color(*RULE)
        self.set_line_width(0.2)
        for path, w, h in made:
            x = MARGIN + (BODY_W - w * scale) / 2
            self.image(str(path), x=x, y=y, w=w * scale, h=h * scale)
            self.rect(x, y, w * scale, h * scale)
            y += h * scale + gap
        self.set_y(y - gap + 1.6)
        self._caption(caption)
        self.figures += len(made)

    def row(self, sources: list[tuple[Path, object]], caption: str):
        """Pictures side by side under one caption, each (file, crop)."""
        gap = 4.0
        made = [self.pictures.prepared(source, crop) for source, crop in sources]
        # The same scale for each; the row as wide as the text at most.
        total = sum(w for _path, w, _h in made)
        scale = min(PIXEL_MM, (BODY_W - gap * (len(made) - 1)) / total)
        height = max(h for _path, _w, h in made) * scale
        self.begin(height + self._caption_height(caption) + 3)
        self.keep_together(height + self._caption_height(caption) + 2)
        self.ln(1.0)
        used = total * scale + gap * (len(made) - 1)
        x = MARGIN + (BODY_W - used) / 2
        y = self.get_y()
        self.set_draw_color(*RULE)
        self.set_line_width(0.2)
        for path, w, h in made:
            self.image(str(path), x=x, y=y, w=w * scale, h=h * scale)
            self.rect(x, y, w * scale, h * scale)
            x += w * scale + gap
        self.set_y(y + height + 1.6)
        self._caption(caption)
        self.figures += len(made)
