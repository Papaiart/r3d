"""Diagrams of the R3D programmer's manual, drawn with matplotlib. Called by build_manual.py:

    python diagrams.py <output folder>
"""
import os
import sys

import matplotlib

matplotlib.use("Agg")
import matplotlib.axes
import matplotlib.pyplot as plt
from matplotlib import font_manager
from matplotlib.patches import Circle, FancyArrowPatch, FancyBboxPatch, Polygon, Rectangle

FONT_DIR = "C:/Windows/Fonts"
for name in ("segoeui.ttf", "segoeuib.ttf", "consola.ttf"):
    path = os.path.join(FONT_DIR, name)
    if os.path.exists(path):
        font_manager.fontManager.addfont(path)
plt.rcParams["font.family"] = "Segoe UI"
plt.rcParams["font.size"] = 10
TEXT_SCALE = 1.2                                    # the diagrams are printed at about 70% of their size


def _scaled_text(self, *args, _text=matplotlib.axes.Axes.text, **kwargs):
    kwargs["fontsize"] = kwargs.get("fontsize", 10) * TEXT_SCALE
    return _text(self, *args, **kwargs)


matplotlib.axes.Axes.text = _scaled_text

INK = "#1f2a3c"
ACCENT = "#2b4c7e"
LIGHT = "#e8eef7"
WARM = "#f4e3cf"
GREEN = "#dff0e2"
RED = "#f6dada"
GREY = "#8a94a6"
MONO = "Consolas"


def canvas(width, height):
    fig = plt.figure(figsize=(width, height), dpi=200)
    ax = fig.add_axes([0, 0, 1, 1])
    ax.set_xlim(0, width * 10)
    ax.set_ylim(0, height * 10)
    ax.axis("off")
    return fig, ax


def box(ax, x, y, w, h, title, lines=(), fill=LIGHT, title_size=10, mono_lines=True):
    ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0.4,rounding_size=1.2",
                                linewidth=1.1, edgecolor=ACCENT, facecolor=fill))
    if lines:
        step = 2.7
        block = 3.4 + step * len(lines)               # title line, then the others, centred in the box
        top = y + h / 2 + block / 2
        ax.text(x + w / 2, top - 1.4, title, ha="center", va="center", fontsize=title_size,
                fontweight="bold", color=INK)
        for i, line in enumerate(lines):
            ax.text(x + w / 2, top - 3.4 - step * (i + 0.5), line, ha="center", va="center", fontsize=7.6,
                    family=MONO if mono_lines else "Segoe UI", color=INK)
    else:
        ax.text(x + w / 2, y + h / 2, title, ha="center", va="center", fontsize=title_size,
                fontweight="bold", color=INK, wrap=True)


def arrow(ax, x0, y0, x1, y1, text=None, color=ACCENT, style="-|>", text_offset=(0, 1.6)):
    ax.add_patch(FancyArrowPatch((x0, y0), (x1, y1), arrowstyle=style, mutation_scale=12,
                                 linewidth=1.2, color=color))
    if text:
        ax.text((x0 + x1) / 2 + text_offset[0], (y0 + y1) / 2 + text_offset[1], text, ha="center",
                va="bottom", fontsize=8, color=GREY)


def save(fig, folder, name):
    fig.savefig(os.path.join(folder, name + ".png"), facecolor="white")
    plt.close(fig)


def modules(folder):
    fig, ax = canvas(8.0, 4.4)
    box(ax, 27, 31, 26, 9, "Your application", ["game loop, input, assets"], fill=WARM, mono_lines=False)
    box(ax, 2, 12, 22, 13, "r3d_model", ["r3d_model.h", "OBJ · MAP · IQM loaders", "allocate (R3D_REALLOC)"])
    box(ax, 29, 12, 22, 13, "r3d (core)", ["r3d.h  r3d.c", "meshes, lights, shadows,", "fog, sprites, lines"])
    box(ax, 56, 12, 22, 13, "extras in r3d", ["r3d_particles.h", "r3d_ui.h  r3d_font.h", "no allocation"])
    box(ax, 29, 0.6, 22, 7, "Your platform layer", ["copies color[] to the screen"], fill=GREEN, mono_lines=False)
    arrow(ax, 33, 31, 15, 25.6)
    arrow(ax, 40, 31, 40, 25.6)
    arrow(ax, 47, 31, 66, 25.6)
    ax.text(21, 29.2, "load models", ha="right", fontsize=8, color=GREY)
    ax.text(41, 27.6, "draw", ha="left", fontsize=8, color=GREY)
    ax.text(59, 29.2, "particles, UI", ha="left", fontsize=8, color=GREY)
    arrow(ax, 24.4, 18.5, 28.6, 18.5)
    arrow(ax, 55.6, 18.5, 51.4, 18.5)
    arrow(ax, 40, 12, 40, 8.2, "RGB565 buffer", text_offset=(7, -1.2))
    save(fig, folder, "diagram_modules")


def frame_order(folder):
    fig, ax = canvas(8.0, 2.3)
    steps = [("1  r3_clear", "colour, depth,\nstencil", LIGHT),
             ("2  opaque", "meshes, alpha cut,\nopaque lines", LIGHT),
             ("3  shadows", "volumes, then\nr3_apply_shadows", LIGHT),
             ("4  see-through", "ALPHA far to near,\nparticles, ADD", WARM),
             ("5  UI", "panels, HUD text,\n2D lines", GREEN)]
    w, gap = 13.2, 2.8
    for i, (title, text, fill) in enumerate(steps):
        x = 1.2 + i * (w + gap)
        ax.add_patch(FancyBboxPatch((x, 3), w, 16, boxstyle="round,pad=0.3,rounding_size=1.2",
                                    linewidth=1.1, edgecolor=ACCENT, facecolor=fill))
        ax.text(x + w / 2, 15.2, title, ha="center", va="center", fontsize=9.5, fontweight="bold", color=INK)
        ax.text(x + w / 2, 8.6, text, ha="center", va="center", fontsize=8, color=INK, linespacing=1.3)
        if i:
            arrow(ax, x - gap + 0.3, 11, x - 0.3, 11)
    save(fig, folder, "diagram_frame")


def coordinates(folder):
    fig, ax = canvas(8.0, 3.8)
    o = (16, 13)
    for (dx, dy, label, c) in ((14, 0, "+X", "#c0392b"), (0, 15, "+Y (up)", "#27ae60"), (-8, -7, "+Z (towards you)", "#2e6fd0")):
        arrow(ax, o[0], o[1], o[0] + dx, o[1] + dy, color=c)
        ax.text(o[0] + dx * 1.12, o[1] + dy * 1.1 + (1.5 if dy >= 0 else -2), label, color=c, ha="center",
                fontsize=9, fontweight="bold")
    ax.text(16, 34.5, "Right-handed, Y up", ha="center", fontsize=10, fontweight="bold", color=INK)
    # camera
    cx, cy = 52, 14
    ax.text(cx, 34.5, "The camera looks down its -Z", ha="center", fontsize=10, fontweight="bold", color=INK)
    ax.add_patch(Rectangle((cx - 4, cy - 2.5), 8, 5, facecolor=LIGHT, edgecolor=ACCENT))
    ax.add_patch(Polygon([(cx + 4, cy - 1.5), (cx + 7, cy - 3), (cx + 7, cy + 3), (cx + 4, cy + 1.5)],
                         facecolor=LIGHT, edgecolor=ACCENT))
    arrow(ax, cx + 7.5, cy, cx + 24, cy, "view direction (-Z)", color=GREY, text_offset=(0, 1.0))
    ax.text(cx, cy - 6, "r3_mat4_look_at(eye, target, up)", ha="center", family=MONO, fontsize=8, color=INK)
    # triangle winding
    tx, ty = 52, 23
    tri = [(tx + 8, ty), (tx + 20, ty), (tx + 14, ty + 8.5)]
    ax.add_patch(Polygon(tri, facecolor=WARM, edgecolor=ACCENT, linewidth=1.1))
    for i, (px, py) in enumerate(tri):
        ax.text(px + (-1.6 if i == 0 else 1.6 if i == 1 else 0), py + (-1.8 if i < 2 else 1.0), str(i),
                ha="center", fontsize=9, family=MONO, color=INK)
    ax.text(tx - 1, ty + 4.6, "front face:\n0 → 1 → 2\ncounter-clockwise", ha="center", va="center",
            fontsize=8, color=INK)
    save(fig, folder, "diagram_coordinates")


def frustum(folder):
    fig, ax = canvas(8.0, 3.6)
    ex, ey = 4, 18
    near, far = 9, 66
    half = 0.24
    top_near, top_far = ey + near * half, ey + far * half
    bot_near, bot_far = ey - near * half, ey - far * half
    ax.add_patch(Polygon([(ex + near, top_near), (ex + far, top_far), (ex + far, bot_far), (ex + near, bot_near)],
                         facecolor=LIGHT, edgecolor="none"))
    ax.plot([ex, ex + far + 6], [ey, ey + (far + 6) * half], color=ACCENT, lw=1)
    ax.plot([ex, ex + far + 6], [ey, ey - (far + 6) * half], color=ACCENT, lw=1)
    ax.plot([ex + near] * 2, [bot_near, top_near], color=ACCENT, lw=1.6)
    ax.plot([ex + far] * 2, [bot_far, top_far], color=ACCENT, lw=1.6)
    ax.add_patch(Circle((ex, ey), 1.2, color=INK))
    ax.text(ex + near, top_near + 6.5, "near plane\n(r3_set_camera)", ha="center", va="top", fontsize=8, color=INK)
    ax.text(ex + far - 1.5, ey - 9, "far plane\n(r3_set_far_plane)", ha="right", va="center", fontsize=8,
            color=INK)
    ax.text(ex + 22, ey - 22 * half - 3.2, "field of view", fontsize=8, color=GREY, rotation=-13.5)
    spheres = [((28, 18, 4), GREEN, "inside:\ndrawn"), ((50, ey + 46 * half, 4.4), WARM, "crosses:\nclipped"),
               ((40, 3.6, 2.6), RED, "outside:\nskipped"), ((76, 18, 3.6), RED, "past far:\nskipped")]
    for (x, y, r), fill, label in spheres:
        ax.add_patch(Circle((x, y), r, facecolor=fill, edgecolor=ACCENT, lw=1.1, alpha=0.9))
        ax.text(x, y, label, ha="center", va="center", fontsize=7.2, color=INK)
    save(fig, folder, "diagram_frustum")


def rgb565(folder):
    fig, ax = canvas(8.0, 1.9)
    colors = ["#e57373"] * 5 + ["#81c784"] * 6 + ["#64b5f6"] * 5
    w = 4.4
    x0 = 4.8
    for i, c in enumerate(colors):
        bit = 15 - i
        ax.add_patch(Rectangle((x0 + i * w, 6), w, 6, facecolor=c, edgecolor="white", lw=1.5))
        ax.text(x0 + i * w + w / 2, 9, str(bit), ha="center", va="center", fontsize=8, family=MONO, color=INK)
    ax.text(x0 + 2.5 * w, 14, "red: 5 bits (0..31)", ha="center", fontsize=8.5, color=INK)
    ax.text(x0 + 8 * w, 14, "green: 6 bits (0..63)", ha="center", fontsize=8.5, color=INK)
    ax.text(x0 + 13.5 * w, 14, "blue: 5 bits (0..31)", ha="center", fontsize=8.5, color=INK)
    ax.text(40, 2, "r3_rgb565(r, g, b) = (r >> 3) << 11 | (g >> 2) << 5 | b >> 3", ha="center",
            fontsize=8.5, family=MONO, color=INK)
    save(fig, folder, "diagram_rgb565")


def pipeline(folder):
    fig, ax = canvas(8.0, 5.0)
    rows = [
        ("whole mesh", "bounding sphere vs. the six planes", "outside one: skip the mesh"),
        ("each vertex", "model · view, outcode (which planes it is outside)", "projected once if in front"),
        ("each triangle", "all corners outside one plane: drop", "crosses a plane: clip"),
        ("", "facing away or outside the band: drop", "light its corners (lazily)"),
        ("each row", "edges → spans of 16 pixels", "perspective divide per span"),
        ("each pixel", "depth test · texture (mip) · light", "normal map · fog · blend"),
    ]
    y = 45
    for i, (what, a, b) in enumerate(rows):
        fill = [WARM, LIGHT, LIGHT, LIGHT, GREEN, GREEN][i]
        ax.add_patch(FancyBboxPatch((14, y - 3.2), 64, 5.8, boxstyle="round,pad=0.25,rounding_size=1",
                                    linewidth=1, edgecolor=ACCENT, facecolor=fill))
        ax.text(12, y - 0.3, what, ha="right", va="center", fontsize=8.5, fontweight="bold", color=ACCENT)
        ax.text(16, y - 0.3, a, ha="left", va="center", fontsize=8.2, color=INK)
        ax.text(76, y - 0.3, b, ha="right", va="center", fontsize=8.2, color=GREY)
        if i < len(rows) - 1:
            arrow(ax, 46, y - 3.5, 46, y - 4.8)
        y -= 7.0
    ax.text(46, 1.6, "r3_draw_mesh(ctx, mesh, model)  →  color[], depth[]", ha="center", family=MONO,
            fontsize=8.5, color=INK)
    save(fig, folder, "diagram_pipeline")


def mesh_layout(folder):
    fig, ax = canvas(8.0, 3.0)
    ax.text(2, 27, "vertices[]", fontsize=9, fontweight="bold", color=INK, family=MONO)
    for i in range(5):
        ax.add_patch(Rectangle((2 + i * 9, 17), 8.4, 7, facecolor=LIGHT, edgecolor=ACCENT))
        ax.text(6.2 + i * 9, 20.5, "v%d" % i, ha="center", va="center", family=MONO, fontsize=8.5, color=INK)
    ax.text(2, 13.5, "position · normal · u v · lightmap_u lightmap_v", fontsize=7.8, color=GREY)
    ax.text(2, 8.5, "indices[] (3 per triangle)", fontsize=9, fontweight="bold", color=INK, family=MONO)
    idx = [0, 1, 2, 2, 1, 3, 3, 1, 4]
    for i, v in enumerate(idx):
        ax.add_patch(Rectangle((2 + i * 5, 0.8), 4.6, 5.4, facecolor=WARM if i // 3 % 2 == 0 else GREEN,
                               edgecolor=ACCENT))
        ax.text(4.3 + i * 5, 3.5, str(v), ha="center", va="center", family=MONO, fontsize=8.5, color=INK)
    # a little strip of triangles
    pts = {0: (56, 6), 1: (66, 22), 2: (64, 4), 3: (76, 8), 4: (78, 24)}
    for k, tri in enumerate(((0, 1, 2), (2, 1, 3), (3, 1, 4))):
        ax.add_patch(Polygon([pts[t] for t in tri], facecolor=WARM if k % 2 == 0 else GREEN, edgecolor=ACCENT))
    for k, (x, y) in pts.items():
        ax.text(x, y + (1.6 if y > 15 else -2.6), "v%d" % k, ha="center", family=MONO, fontsize=8, color=INK)
    ax.text(67, 27, "triangles share vertices", ha="center", fontsize=8.5, color=INK)
    save(fig, folder, "diagram_mesh")


def bands(folder):
    fig, ax = canvas(8.0, 3.0)
    box(ax, 2, 17, 22, 10, "one thread", ["camera, lights, fog;", "particles sorted"], fill=WARM)
    box(ax, 2, 2, 22, 10, "all threads", ["r3_prepare_mesh", "(any mesh, any thread)"])
    arrow(ax, 13, 16.4, 13, 12.8)
    for i in range(4):
        y = 22 - i * 6
        ax.add_patch(FancyBboxPatch((38, y), 38, 4.4, boxstyle="round,pad=0.2,rounding_size=0.8",
                                    linewidth=1, edgecolor=ACCENT, facecolor=GREEN))
        ax.text(57, y + 2.2, "thread %d: r3_set_band(rows %d%%-%d%%), draw the frame" % (i, 25 * i, 25 * i + 25),
                ha="center", va="center", fontsize=7.8, color=INK)
        arrow(ax, 24.6, 7.5, 37.6, y + 2.2, color=GREY)
    ax.text(57, 0.5, "same pixels as one thread, byte for byte", ha="center", fontsize=8, color=GREY)
    save(fig, folder, "diagram_bands")


def main():
    folder = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(folder, exist_ok=True)
    for draw in (modules, frame_order, coordinates, frustum, rgb565, pipeline, mesh_layout, bands):
        draw(folder)
    print("diagrams written to", folder)


if __name__ == "__main__":
    main()
