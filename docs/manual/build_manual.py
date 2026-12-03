"""Builds the R3D programmer's manual (docs/manual/r3d_manual.pdf).

    python docs/manual/build_manual.py

1. builds and runs figures.c (through CMake), which draws the pictures with the engine itself;
2. draws the diagrams (diagrams.py);
3. turns manual.md into the PDF, taking every code example between //@ markers from figures.c.

Needs CMake and a C compiler, and Python with reportlab, matplotlib and Pillow.

manual.md is Markdown with a few additions:
    # / ## / ###                          chapter, section, subsection (numbered here)
    @snippet name | caption              the code between //@ name and //@end in figures.c
    @fig name | caption | width_cm       a picture figures.c drew
    @figures a | label ; b | label | caption        two pictures side by side
    @figures3 a | label ; b | label ; c | label | caption
    @dia name | caption | width_cm       a diagram from diagrams.py
    @figure img:name | caption | width_cm           a picture from docs/images
    > text                               a note
"""
import itertools
import os
import re
import subprocess
import sys

from PIL import Image as PILImage
from reportlab.lib import colors
from reportlab.lib.enums import TA_CENTER, TA_LEFT
from reportlab.lib.pagesizes import A4
from reportlab.lib.styles import ParagraphStyle
from reportlab.lib.units import cm
from reportlab.pdfbase import pdfmetrics
from reportlab.pdfbase.ttfonts import TTFont
from reportlab.platypus import (BaseDocTemplate, CondPageBreak, Frame, Image, KeepTogether, NextPageTemplate,
                                PageBreak, PageTemplate, Paragraph, Spacer, Table, TableStyle, XPreformatted)
from reportlab.platypus.tableofcontents import TableOfContents

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
BUILD = os.path.join(HERE, "build")
FIGURES = os.path.join(BUILD, "figures")
DIAGRAMS = os.path.join(BUILD, "diagrams")
OUTPUT = os.path.join(HERE, "r3d_manual.pdf")

TITLE = "R3D Programmer's Manual"
VERSION = "Version 0.1.0 \u00b7 December 2026"

# ---- fonts and styles ------------------------------------------------------------------------------------

FONT_DIR = "C:/Windows/Fonts"
pdfmetrics.registerFont(TTFont("Body", os.path.join(FONT_DIR, "segoeui.ttf")))
pdfmetrics.registerFont(TTFont("Body-Bold", os.path.join(FONT_DIR, "segoeuib.ttf")))
pdfmetrics.registerFont(TTFont("Body-Italic", os.path.join(FONT_DIR, "segoeuii.ttf")))
pdfmetrics.registerFont(TTFont("Body-BoldItalic", os.path.join(FONT_DIR, "segoeuiz.ttf")))
pdfmetrics.registerFont(TTFont("Light", os.path.join(FONT_DIR, "segoeuil.ttf")))
pdfmetrics.registerFont(TTFont("Mono", os.path.join(FONT_DIR, "consola.ttf")))
pdfmetrics.registerFont(TTFont("Mono-Bold", os.path.join(FONT_DIR, "consolab.ttf")))
pdfmetrics.registerFontFamily("Body", normal="Body", bold="Body-Bold", italic="Body-Italic",
                              boldItalic="Body-BoldItalic")
pdfmetrics.registerFontFamily("Mono", normal="Mono", bold="Mono-Bold", italic="Mono", boldItalic="Mono-Bold")

INK = colors.HexColor("#1f2a3c")
ACCENT = colors.HexColor("#2b4c7e")
MUTED = colors.HexColor("#6b7689")
RULE = colors.HexColor("#c9d3e3")
CODE_BG = colors.HexColor("#f4f6fa")
NOTE_BG = colors.HexColor("#fdf6e7")
NOTE_EDGE = colors.HexColor("#e0a33a")
TABLE_HEAD = colors.HexColor("#e8eef7")
TABLE_ALT = colors.HexColor("#f8f9fc")

PAGE_W, PAGE_H = A4
MARGIN_X = 1.9 * cm
MARGIN_TOP = 2.2 * cm
MARGIN_BOTTOM = 2.0 * cm
TEXT_W = PAGE_W - 2 * MARGIN_X

body = ParagraphStyle("body", fontName="Body", fontSize=9.8, leading=14.2, textColor=INK, spaceAfter=6.5)
bullet = ParagraphStyle("bullet", parent=body, leftIndent=14, bulletIndent=3, spaceAfter=3)
numbered = ParagraphStyle("numbered", parent=body, leftIndent=16, bulletIndent=1, spaceAfter=3)
h1 = ParagraphStyle("h1", fontName="Body-Bold", fontSize=22, leading=27, textColor=ACCENT, spaceBefore=4,
                    spaceAfter=16)
h2 = ParagraphStyle("h2", fontName="Body-Bold", fontSize=14, leading=18, textColor=ACCENT, spaceBefore=14,
                    spaceAfter=7, keepWithNext=1)
h3 = ParagraphStyle("h3", fontName="Body-Bold", fontSize=11.5, leading=15, textColor=INK, spaceBefore=10,
                    spaceAfter=5, keepWithNext=1)
caption = ParagraphStyle("caption", fontName="Body-Italic", fontSize=8.6, leading=11.5, textColor=MUTED,
                         alignment=TA_CENTER, spaceBefore=4, spaceAfter=12)
code_caption = ParagraphStyle("code_caption", fontName="Body-Bold", fontSize=8.6, leading=11, textColor=ACCENT,
                              spaceBefore=6, spaceAfter=3, keepWithNext=1)
code_caption_free = ParagraphStyle("code_caption_free", parent=code_caption, keepWithNext=0)
cell = ParagraphStyle("cell", fontName="Body", fontSize=8.6, leading=11.4, textColor=INK)
cell_head = ParagraphStyle("cell_head", parent=cell, fontName="Body-Bold")
note_style = ParagraphStyle("note", parent=body, fontSize=9.2, leading=13.2, spaceAfter=0)
label_style = ParagraphStyle("label", fontName="Body", fontSize=8.4, leading=10.5, textColor=INK,
                             alignment=TA_CENTER)
toc_styles = [
    ParagraphStyle("toc0", fontName="Body-Bold", fontSize=10.5, leading=15, textColor=ACCENT, leftIndent=0,
                   spaceBefore=6),
    ParagraphStyle("toc1", fontName="Body", fontSize=9.4, leading=12.6, textColor=INK, leftIndent=18),
    ParagraphStyle("toc2", fontName="Body", fontSize=8.8, leading=11.6, textColor=MUTED, leftIndent=36),
]

# ---- inline markup -------------------------------------------------------------------------------------------


def escape(text):
    return text.replace("&", "&amp;").replace("<", "&lt;").replace(">", "&gt;")


def inline(text):
    """Markdown inline code, bold and italic to reportlab paragraph markup."""
    codes = []

    def keep(match):                                # code spans out of the way while bold and italic are read
        codes.append('<font name="Mono" color="#7a2335">%s</font>' % escape(match.group(1)))
        return "\x00%d\x00" % (len(codes) - 1)

    text = escape(re.sub(r"`([^`]+)`", keep, text))
    text = re.sub(r"\*\*(.+?)\*\*", r"<b>\1</b>", text)
    text = re.sub(r"(?<![\w*])\*(?!\s)(.+?)(?<!\s)\*(?![\w*])", r"<i>\1</i>", text)
    return re.sub("\x00(\\d+)\x00", lambda m: codes[int(m.group(1))], text)


# ---- code ------------------------------------------------------------------------------------------------------

C_KEYWORDS = set("""static const int float double char void unsigned signed long short struct typedef enum
union for while do if else return break continue sizeof switch case default uint8_t uint16_t uint32_t int8_t
int16_t int32_t size_t""".split())
TOKEN = re.compile(r"(/\*.*?\*/|//[^\n]*|\"(?:\\.|[^\"\\])*\"|'(?:\\.|[^'\\])*'|#\w+|\b\d+(?:\.\d*)?f?\b|\b\w+\b|.)",
                   re.S)


def highlight(code, language):
    if language not in ("c", "cmake"):
        return escape(code)
    out = []
    for token in TOKEN.findall(code):
        t = escape(token)
        if token.startswith("/*") or token.startswith("//") or (language == "cmake" and token.startswith("#")):
            out.append('<font color="#5f7a5a">%s</font>' % t)
        elif token.startswith('"') or token.startswith("'"):
            out.append('<font color="#a3501b">%s</font>' % t)
        elif token.startswith("#"):
            out.append('<font color="#7a3c9a">%s</font>' % t)
        elif token in C_KEYWORDS:
            out.append('<font color="#1d4fa0">%s</font>' % t)
        elif re.fullmatch(r"r3_\w+|R3_\w+", token):
            out.append('<font color="#0f6b6b">%s</font>' % t)
        elif re.fullmatch(r"\d+(?:\.\d*)?f?", token):
            out.append('<font color="#8a4b00">%s</font>' % t)
        else:
            out.append(t)
    return "".join(out)


def code_block(code, language="c"):
    lines = code.rstrip("\n").split("\n")
    longest = max(len(line) for line in lines) if lines else 1
    padding = 7
    available = TEXT_W - 2 * padding - 2
    size = min(8.2, available / (0.55 * max(longest, 1)))
    style = ParagraphStyle("code", fontName="Mono", fontSize=size, leading=size * 1.32, textColor=INK,
                           backColor=CODE_BG, borderColor=RULE, borderWidth=0.5, borderPadding=padding,
                           leftIndent=padding, rightIndent=padding, spaceBefore=padding + 2,
                           spaceAfter=padding + 8)
    return XPreformatted(highlight("\n".join(lines), language), style)


def load_snippets(path):
    snippets, name, lines = {}, None, []
    for line in open(path, encoding="utf-8").read().split("\n"):
        stripped = line.strip()
        if stripped.startswith("//@end"):
            body_lines = lines
            indent = min((len(l) - len(l.lstrip()) for l in body_lines if l.strip()), default=0)
            snippets[name] = "\n".join(l[indent:] for l in body_lines).strip("\n")
            name = None
        elif stripped.startswith("//@ "):
            name, lines = stripped[4:].strip(), []
        elif name is not None:
            lines.append(line)
    return snippets


# ---- the document ------------------------------------------------------------------------------------------------


class Manual(BaseDocTemplate):
    def __init__(self, path):
        super().__init__(path, pagesize=A4, leftMargin=MARGIN_X, rightMargin=MARGIN_X, topMargin=MARGIN_TOP,
                         bottomMargin=MARGIN_BOTTOM, title=TITLE, author="PapaiArt",
                         subject="Programmer's manual of the R3D software renderer")
        frame = Frame(MARGIN_X, MARGIN_BOTTOM, TEXT_W, PAGE_H - MARGIN_TOP - MARGIN_BOTTOM, id="text",
                      leftPadding=0, rightPadding=0, topPadding=0, bottomPadding=0)
        self.addPageTemplates([PageTemplate(id="cover", frames=[frame], onPage=self.cover_page),
                               PageTemplate(id="front", frames=[frame], onPageEnd=self.front_page),
                               PageTemplate(id="body", frames=[frame], onPageEnd=self.body_page)])
        self.chapter = ""

    def cover_page(self, canvas, doc):
        canvas.saveState()
        canvas.setFillColor(ACCENT)
        canvas.rect(0, PAGE_H - 9.2 * cm, PAGE_W, 9.2 * cm, stroke=0, fill=1)
        canvas.setFillColor(colors.white)
        canvas.setFont("Body-Bold", 34)
        canvas.drawString(MARGIN_X, PAGE_H - 4.4 * cm, "R3D")
        canvas.setFont("Light", 24)
        canvas.drawString(MARGIN_X, PAGE_H - 5.7 * cm, "Programmer's Manual")
        canvas.setFont("Body", 11)
        canvas.drawString(MARGIN_X, PAGE_H - 7.0 * cm, "A small, portable software renderer in C99")
        canvas.setFillColor(MUTED)
        canvas.setFont("Body", 9.5)
        canvas.drawString(MARGIN_X, 2.6 * cm, VERSION)
        canvas.drawString(MARGIN_X, 2.0 * cm, "R3D render engine \u00b7 Copyright (c) 2026 PapaiArt \u00b7 BSD 2-Clause License")
        canvas.restoreState()

    def _furniture(self, canvas, left_text, right_text):
        canvas.saveState()
        canvas.setStrokeColor(RULE)
        canvas.setLineWidth(0.6)
        y = PAGE_H - MARGIN_TOP + 0.55 * cm
        canvas.line(MARGIN_X, y, PAGE_W - MARGIN_X, y)
        canvas.setFont("Body", 8)
        canvas.setFillColor(MUTED)
        canvas.drawString(MARGIN_X, y + 0.18 * cm, left_text)
        canvas.drawRightString(PAGE_W - MARGIN_X, y + 0.18 * cm, right_text)
        canvas.setFont("Body", 8.5)
        canvas.drawCentredString(PAGE_W / 2, 1.1 * cm, str(canvas.getPageNumber()))
        canvas.restoreState()

    def front_page(self, canvas, doc):
        self._furniture(canvas, TITLE, "")

    def body_page(self, canvas, doc):
        self._furniture(canvas, TITLE, self.chapter)

    def afterFlowable(self, flowable):
        level = getattr(flowable, "toc_level", None)
        if level is None:
            return
        text = flowable.toc_text
        key = flowable.toc_key
        self.canv.bookmarkPage(key)
        self.canv.addOutlineEntry(text, key, level=level, closed=level > 0)
        if level == 0:
            self.chapter = text
        self.notify("TOCEntry", (level, text, self.page, key))


HEADING_KEYS = itertools.count()


def heading(text, level, number):
    style = (h1, h2, h3)[level]
    label = "%s  %s" % (number, text) if number else text
    if level == 0 and number:
        markup = '<font color="#9aabc6">%s</font>&nbsp;&nbsp;%s' % (number, inline(text))
    else:
        markup = inline(label) if not number else '%s&nbsp;&nbsp;%s' % (number, inline(text))
    p = Paragraph(markup, style)
    p.toc_level = level
    p.toc_text = re.sub(r"`", "", label)
    p.toc_key = "h%d" % next(HEADING_KEYS)
    return p


def picture(path, width_cm, upscale=1):
    with PILImage.open(path) as im:
        w, h = im.size
    width = min(width_cm * cm, TEXT_W)
    return Image(path, width=width, height=width * h / w)


class Builder:
    def __init__(self, snippets):
        self.snippets = snippets
        self.figure = 0
        self.example = 0
        self.numbers = [0, 0, 0]
        self.story = []

    def caption(self, text):
        self.figure += 1
        return Paragraph("<b>Figure %d.</b> %s" % (self.figure, inline(text)), caption)

    def figure_file(self, kind, name):
        if kind == "fig":
            return os.path.join(FIGURES, name + ".png")
        if kind == "dia":
            return os.path.join(DIAGRAMS, name + ".png")
        return os.path.join(ROOT, "docs", "images", name + ".png")

    def single(self, kind, name, text, width):
        path = self.figure_file(kind, name)
        self.story.append(KeepTogether([Spacer(1, 4), picture(path, width), self.caption(text)]))

    def several(self, parts, text):
        count = len(parts)
        gap = 0.35 * cm
        width = (TEXT_W - gap * (count - 1)) / count
        images, labels = [], []
        for name, label in parts:
            path = self.figure_file("fig", name)
            images.append(picture(path, width / cm))
            labels.append(Paragraph(inline(label), label_style))
        table = Table([images, labels], colWidths=[width + gap] * count)
        table.setStyle(TableStyle([("ALIGN", (0, 0), (-1, -1), "CENTER"), ("VALIGN", (0, 0), (-1, -1), "TOP"),
                                   ("LEFTPADDING", (0, 0), (-1, -1), 0), ("RIGHTPADDING", (0, 0), (-1, -1), 0),
                                   ("TOPPADDING", (0, 1), (-1, 1), 3)]))
        self.story.append(KeepTogether([Spacer(1, 4), table, self.caption(text)]))

    def snippet(self, name, text):
        if name not in self.snippets:
            raise SystemExit("no snippet %r in figures.c" % name)
        self.example += 1
        title = "Example %d. %s" % (self.example, inline(text))
        block = code_block(self.snippets[name])
        lines = self.snippets[name].count("\n") + 1
        if lines < 18:
            self.story.append(KeepTogether([Paragraph(title, code_caption), block]))
        else:                                       # long: may run on to the next page
            self.story.append(CondPageBreak(4 * cm))
            self.story.append(Paragraph(title, code_caption_free))
            self.story.append(block)

    def table(self, rows):
        cells = [[c.strip() for c in row.strip().strip("|").split("|")] for row in rows]
        header, data = cells[0], [r for r in cells[2:]]
        columns = len(header)
        lengths = [max(len(re.sub(r"[`*]", "", r[i])) if i < len(r) else 0 for r in [header] + data)
                   for i in range(columns)]
        lengths = [max(8, min(l, 70)) for l in lengths]
        # no column narrower than its longest word, so names never break in the middle
        words = [max((len(w) for r in [header] + data if i < len(r) for w in re.sub(r"[`*]", "", r[i]).split()),
                     default=1) for i in range(columns)]
        floors = [TEXT_W * 0.0115 * w + 12 for w in words]
        total = sum(lengths)
        widths = [max(TEXT_W * l / total, f) for l, f in zip(lengths, floors)]
        spare = TEXT_W - sum(widths)
        if spare < 0:
            shrinkable = [w - f if w > f else 0 for w, f in zip(widths, floors)]
            total_shrink = sum(shrinkable) or 1
            widths = [w + spare * s / total_shrink for w, s in zip(widths, shrinkable)]
        body_rows = [[Paragraph(inline(c), cell_head) for c in header]]
        for r in data:
            body_rows.append([Paragraph(inline(r[i] if i < len(r) else ""), cell) for i in range(columns)])
        t = Table(body_rows, colWidths=widths, repeatRows=1)
        style = [("BACKGROUND", (0, 0), (-1, 0), TABLE_HEAD), ("LINEBELOW", (0, 0), (-1, 0), 0.8, ACCENT),
                 ("LINEBELOW", (0, -1), (-1, -1), 0.5, RULE), ("VALIGN", (0, 0), (-1, -1), "TOP"),
                 ("TOPPADDING", (0, 0), (-1, -1), 3.5), ("BOTTOMPADDING", (0, 0), (-1, -1), 4),
                 ("LEFTPADDING", (0, 0), (-1, -1), 5), ("RIGHTPADDING", (0, 0), (-1, -1), 5)]
        for i in range(2, len(body_rows), 2):
            style.append(("BACKGROUND", (0, i), (-1, i), TABLE_ALT))
        t.setStyle(TableStyle(style))
        self.story.append(Spacer(1, 3))
        self.story.append(t)
        self.story.append(Spacer(1, 10))

    def note(self, text):
        p = Paragraph("<b>Note.</b> " + inline(text), note_style)
        t = Table([[p]], colWidths=[TEXT_W])
        t.setStyle(TableStyle([("BACKGROUND", (0, 0), (-1, -1), NOTE_BG),
                               ("LINEBEFORE", (0, 0), (0, -1), 2.5, NOTE_EDGE),
                               ("LEFTPADDING", (0, 0), (-1, -1), 10), ("RIGHTPADDING", (0, 0), (-1, -1), 10),
                               ("TOPPADDING", (0, 0), (-1, -1), 7), ("BOTTOMPADDING", (0, 0), (-1, -1), 8)]))
        self.story.append(Spacer(1, 2))
        self.story.append(t)
        self.story.append(Spacer(1, 10))

    def number(self, level):
        self.numbers[level] += 1
        for i in range(level + 1, 3):
            self.numbers[i] = 0
        return ".".join(str(n) for n in self.numbers[:level + 1])

    def build(self, text):
        lines = text.split("\n")
        i = 0
        paragraph = []

        def flush():
            if paragraph:
                self.story.append(Paragraph(inline(" ".join(paragraph)), body))
                paragraph.clear()

        while i < len(lines):
            line = lines[i]
            stripped = line.strip()
            if not stripped:
                flush()
                i += 1
                continue
            m = re.match(r"(#{1,3}) (.*)", line)
            if m:
                flush()
                level = len(m.group(1)) - 1
                if level == 0:
                    self.story.append(NextPageTemplate("body"))
                    self.story.append(PageBreak())
                else:
                    self.story.append(CondPageBreak(4 * cm))
                self.story.append(heading(m.group(2).strip(), level, self.number(level)))
                i += 1
                continue
            if stripped.startswith("```"):
                flush()
                language = stripped[3:].strip() or "text"
                j = i + 1
                while not lines[j].strip().startswith("```"):
                    j += 1
                self.story.append(code_block("\n".join(lines[i + 1:j]), language))
                i = j + 1
                continue
            if stripped.startswith("@"):
                flush()
                command, _, rest = stripped.partition(" ")
                fields = [f.strip() for f in rest.split("|")]
                if command == "@snippet":
                    self.snippet(fields[0], fields[1] if len(fields) > 1 else "")
                elif command in ("@fig", "@dia"):
                    self.single(command[1:], fields[0], fields[1], float(fields[2]) if len(fields) > 2 else 12)
                elif command == "@figure":
                    kind, name = fields[0].split(":")
                    self.single(kind, name, fields[1], float(fields[2]) if len(fields) > 2 else 12)
                elif command in ("@figures", "@figures3"):
                    groups = [g.strip() for g in rest.split(" ; ")]
                    parts = []
                    for g in groups:
                        f = [x.strip() for x in g.split("|")]
                        parts.append((f[0], f[1]))
                    last = [x.strip() for x in groups[-1].split("|")]
                    self.several(parts, last[2])
                else:
                    raise SystemExit("unknown command " + command)
                i += 1
                continue
            if stripped.startswith("|"):
                flush()
                j = i
                while j < len(lines) and lines[j].strip().startswith("|"):
                    j += 1
                self.table(lines[i:j])
                i = j
                continue
            if stripped.startswith("> "):
                flush()
                self.note(stripped[2:])
                i += 1
                continue
            if stripped.startswith("- "):
                flush()
                while i < len(lines) and lines[i].strip().startswith("- "):
                    item = lines[i].strip()[2:]
                    i += 1
                    while i < len(lines) and lines[i].startswith("  ") and lines[i].strip():
                        item += " " + lines[i].strip()
                        i += 1
                    self.story.append(Paragraph(inline(item), bullet, bulletText="\u2022"))
                self.story.append(Spacer(1, 4))
                continue
            m = re.match(r"(\d+)\. (.*)", stripped)
            if m:
                flush()
                while i < len(lines):
                    m = re.match(r"(\d+)\. (.*)", lines[i].strip())
                    if not m:
                        break
                    self.story.append(Paragraph(inline(m.group(2)), numbered, bulletText=m.group(1) + "."))
                    i += 1
                self.story.append(Spacer(1, 4))
                continue
            paragraph.append(stripped)
            i += 1
        flush()


# ---- steps -------------------------------------------------------------------------------------------------------


def run(command, **kwargs):
    print(">", " ".join(command))
    subprocess.run(command, check=True, **kwargs)


def make_figures():
    os.makedirs(FIGURES, exist_ok=True)
    run(["cmake", "-S", HERE, "-B", BUILD], stdout=subprocess.DEVNULL)
    run(["cmake", "--build", BUILD, "--config", "Release"], stdout=subprocess.DEVNULL)
    exe = os.path.join(BUILD, "Release", "manual_figures.exe")
    if not os.path.exists(exe):
        exe = os.path.join(BUILD, "manual_figures")
    run([exe, FIGURES, ROOT])
    for name in os.listdir(FIGURES):
        if name.endswith(".bmp"):
            with PILImage.open(os.path.join(FIGURES, name)) as im:
                im = im.convert("RGB")
                im.resize((im.width * 3, im.height * 3), PILImage.NEAREST).save(
                    os.path.join(FIGURES, name[:-4] + ".png"))


def make_diagrams():
    run([sys.executable, os.path.join(HERE, "diagrams.py"), DIAGRAMS])


def make_pdf():
    snippets = load_snippets(os.path.join(HERE, "figures.c"))
    builder = Builder(snippets)
    story = builder.story
    # cover
    story.append(Spacer(1, 7.6 * cm))
    hero = os.path.join(ROOT, "docs", "images", "hero.png")
    story.append(picture(hero, TEXT_W / cm))
    story.append(Spacer(1, 0.5 * cm))
    story.append(Paragraph("A level loaded from a Quake .map file and drawn by R3D at 480 x 270 in RGB565.",
                           caption))
    story.append(NextPageTemplate("front"))
    story.append(PageBreak())
    # contents
    story.append(Paragraph("Contents", h1))
    toc = TableOfContents(levelStyles=toc_styles, dotsMinLevel=0)
    story.append(toc)
    story.append(NextPageTemplate("front"))
    story.append(PageBreak())
    story.append(Paragraph("About this manual", h1))
    for text in (
        "This manual explains how to draw with R3D, from the first triangle to models, shadows, particles, a "
        "user interface and several threads. It is meant to be read in order the first time; the API reference "
        "at the end, and the tables in every chapter, are there for looking things up later.",
        "Every numbered example is real code: it is copied from `docs/manual/figures.c`, which is compiled and "
        "run to draw the figures next to the examples. The examples share the buffers of Example 1 and a few "
        "helpers (a checkerboard texture, a floor, a box, a sphere) defined along the way.",
        "Type names, functions and fields are set `like this`. Sizes are in pixels unless they say otherwise; "
        "distances in the 3D world are in your own units, whatever one unit means in your program.",
        "To rebuild this PDF after changing the engine or the examples, run `python docs/manual/build_manual.py`.",
    ):
        story.append(Paragraph(inline(text), body))
    builder.build(open(os.path.join(HERE, "manual.md"), encoding="utf-8").read())
    doc = Manual(OUTPUT)
    doc.multiBuild(story)
    print("wrote", OUTPUT, "-", builder.figure, "figures,", builder.example, "examples")


def main():
    if "--pdf-only" not in sys.argv:
        make_figures()
        make_diagrams()
    make_pdf()


if __name__ == "__main__":
    main()
