/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for lines and wireframes: which pixels a 2D and a 3D line covers (both ways round, ends, joins, far-off
 * and steep lines, bands), clipping at the near plane and the sides, the depth test against what is in front and
 * behind, always-visible lines, blending and fog; for wireframes the exact pixels of a quad's edges, back faces,
 * adjacency drawing a shared edge once, and a grid of triangles at a grazing angle whose edges must all stay on
 * top of its own surface while hiding behind a wall in front of it.
 *
 *   test_lines <output folder>
 *
 * The expected pixels are worked out by hand: with a 90 degree camera at the origin, a point at depth w lands
 * 32 / w pixels from the centre per unit. The output folder receives the grazing floor with its wireframe
 * (lines.bmp) for eyeballing.
 */
#include "r3d.h"
#include "test_util.h"

#define W 64

static uint16_t color[W * W], depth[W * W];
static uint8_t stencil[W * W];
static r3_clip_vertex scratch[128];
static r3_context ctx;

static const uint16_t RED = 0xF800, GREY = 0x8410, FOG = 0x001F;

static int R(uint16_t c) { return c >> 11; }
static int B(uint16_t c) { return c & 31; }
static uint16_t pixel(int x, int y) { return color[y * W + x]; }
static int count(uint16_t c)
{
    int n = 0;
    for (int i = 0; i < W * W; i++) n += color[i] == c;
    return n;
}

/* Camera at the origin looking down -Z, 90 degrees: screen x = 32 + 32 * X / w, y = 32 - 32 * Y / w, w = -Z. The
   projection is set exactly, so that ends meant to sit on pixel centres do. */
static void reset(void)
{
    r3_init(&ctx, W, W, color, depth, stencil, scratch, 128);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&ctx, &view, 1.5707964f, 0.1f);
    ctx.projection_x = ctx.projection_y = 1.0f;
    ctx.ambient = r3_vec3_make(1.0f, 1.0f, 1.0f);
    r3_clear(&ctx, 0x0000);
}

static r3_line_style style_of(uint16_t c, r3_blend blend)
{
    r3_line_style s;
    memset(&s, 0, sizeof s);
    s.color = c;
    s.blend = blend;
    return s;
}

static void line(r3_vec3 a, r3_vec3 b, const r3_line_style *s)
{
    r3_vec3 points[2] = { a, b };
    r3_draw_lines(&ctx, points, 1, s);
}

/* whether exactly the pixels x0..x1 of row y have colour c (and no others anywhere) */
static int only_row(int y, int x0, int x1, uint16_t c)
{
    for (int x = x0; x <= x1; x++)
        if (pixel(x, y) != c) return 0;
    return count(c) == x1 - x0 + 1;
}

static void test_2d(void)
{
    reset();
    r3_draw_line_2d(&ctx, 2, 5, 9, 5, RED, 255);
    CHECK(only_row(5, 2, 9, RED), "2D: both ends included, x 2..9 of row 5 (%d red pixels)", count(RED));
    reset();
    r3_draw_line_2d(&ctx, 9, 5, 2, 5, RED, 255);
    CHECK(only_row(5, 2, 9, RED), "2D backwards: the same pixels");

    /* (0,0) to (4,2): y = x / 2 rounded half up: 0, 1, 1, 2, 2 */
    static const int expect_y[5] = { 0, 1, 1, 2, 2 };
    for (int backwards = 0; backwards < 2; backwards++) {
        reset();
        if (backwards) r3_draw_line_2d(&ctx, 4, 2, 0, 0, RED, 255);
        else r3_draw_line_2d(&ctx, 0, 0, 4, 2, RED, 255);
        int right = count(RED) == 5;
        for (int x = 0; x < 5; x++) right &= pixel(x, expect_y[x]) == RED;
        CHECK(right, "2D shallow line%s: (0,0) (1,1) (2,1) (3,2) (4,2)", backwards ? " backwards" : "");
    }

    reset();
    r3_draw_line_2d(&ctx, -2000000000, 10, 2000000000, 10, RED, 255);
    CHECK(only_row(10, 0, W - 1, RED), "2D: a line with far-off ends draws the row it crosses");
    reset();
    r3_draw_line_2d(&ctx, -1000000000, -1000000000, 1000000000, 1000000000, RED, 255);
    int diagonal = count(RED) == W;
    for (int i = 0; i < W; i++) diagonal &= pixel(i, i) == RED;
    CHECK(diagonal, "2D: a far-off diagonal draws the screen's diagonal (%d red)", count(RED));

    reset();
    r3_set_band(&ctx, 20, 30);
    r3_draw_line_2d(&ctx, 3, -100, 3, 1000, RED, 255);
    int band = count(RED) == 10;
    for (int y = 20; y < 30; y++) band &= pixel(3, y) == RED;
    CHECK(band, "2D: a steep line in a band draws only the band's rows (%d red)", count(RED));

    reset();
    r3_draw_line_2d(&ctx, 0, 0, 10, 0, 0xFFFF, 128);
    CHECK(R(pixel(5, 0)) >= 15 && R(pixel(5, 0)) <= 16, "2D alpha 128: white over black is half (red %d)",
          R(pixel(5, 0)));
    reset();
    r3_draw_line_2d(&ctx, 0, 0, 10, 0, 0xFFFF, 0);
    CHECK(count(0x0000) == W * W, "2D alpha 0 draws nothing");
}

static void test_3d(void)
{
    r3_line_style red = style_of(RED, R3_BLEND_OPAQUE);
    /* w = 2: X -1..1 is x 16..48, Y 0.21875 is y 28.5 */
    for (int backwards = 0; backwards < 2; backwards++) {
        reset();
        r3_vec3 a = r3_vec3_make(-1.0f, 0.21875f, -2.0f), b = r3_vec3_make(1.0f, 0.21875f, -2.0f);
        if (backwards) line(b, a, &red);
        else line(a, b, &red);
        CHECK(only_row(28, 16, 47, RED), "3D%s: x 16..47 of row 28 (%d red)", backwards ? " backwards" : "", count(RED));
    }
    /* depth is 1 / w scaled as the meshes write it: near * 65000 / w */
    CHECK(depth[28 * W + 16] == 3250 && depth[28 * W + 47] == 3250, "an opaque line writes depth 3250, got %d",
          depth[28 * W + 16]);

    reset();
    line(r3_vec3_make(0.53125f, -1.0f, -2.0f), r3_vec3_make(0.53125f, 1.0f, -2.0f), &red);
    int column = count(RED) == 32;
    for (int y = 16; y < 48; y++) column &= pixel(40, y) == RED;
    CHECK(column, "3D steep: rows 16..47 of column 40 (%d red)", count(RED));

    /* Lines across the whole view, cut by its sides at both ends: the ends are on the screen's border, where no
       pixel centre is, so both ways round must give the same pixels, rounding and all. */
    static uint16_t forward[W * W];
    uint32_t seed = 12345;
    int differing_lines = 0;
    for (int i = 0; i < 2000; i++) {
        float f[6];
        for (int k = 0; k < 6; k++) {
            seed = seed * 1664525u + 1013904223u;
            f[k] = (float)(seed >> 8) / 16777216.0f;
        }
        float z0 = -1.0f - 9.0f * f[4], z1 = -1.0f - 9.0f * f[5];
        int steep = i & 1; /* every other line from top to bottom instead of left to right */
        r3_vec3 a = steep ? r3_vec3_make((f[0] - 0.5f) * -z0, -30.0f, z0) : r3_vec3_make(-30.0f, (f[0] - 0.5f) * -z0, z0);
        r3_vec3 b = steep ? r3_vec3_make((f[1] - 0.5f) * -z1, 30.0f, z1) : r3_vec3_make(30.0f, (f[1] - 0.5f) * -z1, z1);
        r3_line_style over = red;
        over.always_visible = 1;
        reset();
        line(a, b, &over);
        memcpy(forward, color, sizeof forward);
        reset();
        line(b, a, &over);
        differing_lines += memcmp(forward, color, sizeof forward) != 0;
    }
    CHECK(differing_lines == 0, "lines across the view: %d of 2000 differ when drawn the other way round", differing_lines);

    /* ends on pixel centres: x 16.5 to 20.5 takes the centre it starts at and leaves the far one */
    r3_vec3 left = r3_vec3_make(-0.96875f, 0.21875f, -2.0f), right = r3_vec3_make(-0.71875f, 0.21875f, -2.0f);
    reset();
    line(left, right, &red);
    CHECK(only_row(28, 16, 19, RED), "from x 16.5 to 20.5: 16..19 (%d red)", count(RED));
    reset();
    line(right, left, &red);
    CHECK(only_row(28, 17, 20, RED), "from x 20.5 to 16.5: 17..20 (%d red)", count(RED));

    /* a closed loop of additive lines through pixel centres 16.5 .. 20.5: every pixel of the outline once */
    reset();
    r3_line_style glow = style_of((uint16_t)(8 << 11), R3_BLEND_ADD);
    float lo = -0.96875f, hi = -0.71875f;
    r3_vec3 loop[8] = { { lo, -lo, -2 }, { hi, -lo, -2 }, { hi, -lo, -2 }, { hi, -hi, -2 },
                        { hi, -hi, -2 }, { lo, -hi, -2 }, { lo, -hi, -2 }, { lo, -lo, -2 } };
    r3_draw_lines(&ctx, loop, 4, &glow);
    int once = 0, other = 0;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            int edge = x >= 16 && x <= 20 && y >= 16 && y <= 20 && (x == 16 || x == 20 || y == 16 || y == 20);
            if (edge) once += R(pixel(x, y)) == 8;
            else other += pixel(x, y) != 0;
        }
    CHECK(once == 16 && other == 0, "a closed loop draws its 16 outline pixels once each (%d once, %d elsewhere)",
          once, other);
    CHECK(depth[16 * W + 16] == 0, "additive lines write no depth");
}

static uint16_t white_texel = 0xFFFF;

static r3_mesh quad_mesh(r3_vertex *v, const r3_vec3 *corners)
{
    static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    memset(v, 0, 4 * sizeof *v);
    for (int i = 0; i < 4; i++) {
        v[i].position = corners[i];
        v[i].normal = r3_vec3_make(0, 0, 1);
    }
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    return mesh;
}

static void test_depth_and_clipping(void)
{
    r3_line_style red = style_of(RED, R3_BLEND_OPAQUE);
    r3_vec3 wall_corners[4] = { { -1, -1, -1 }, { 0, -1, -1 }, { 0, 1, -1 }, { -1, 1, -1 } }; /* x 0..32, w 1 */
    r3_vertex wall_vertices[4];
    r3_mesh wall = quad_mesh(wall_vertices, wall_corners);
    r3_texture white = { &white_texel, 0, 0, NULL, 0 };
    wall.texture = &white;
    r3_mat4 identity = r3_mat4_identity();
    uint16_t lit = 0;

    /* behind the wall: only the half beside it shows */
    reset();
    r3_draw_mesh(&ctx, &wall, &identity);
    lit = pixel(10, 10);
    line(r3_vec3_make(-1.0f, 0.21875f, -2.0f), r3_vec3_make(1.0f, 0.21875f, -2.0f), &red);
    int shown = 1, hidden = 1;
    for (int x = 16; x < 32; x++) hidden &= pixel(x, 28) == lit;
    for (int x = 32; x < 48; x++) shown &= pixel(x, 28) == RED;
    CHECK(hidden && shown && count(RED) == 16, "behind a wall: hidden where it is, drawn beside it (%d red)", count(RED));

    /* in front of it: all of it, same pixels (w 0.5, everything scaled by a quarter) */
    reset();
    r3_draw_mesh(&ctx, &wall, &identity);
    line(r3_vec3_make(-0.25f, 0.0546875f, -0.5f), r3_vec3_make(0.25f, 0.0546875f, -0.5f), &red);
    CHECK(only_row(28, 16, 47, RED), "in front of the wall: all 32 pixels (%d red)", count(RED));

    /* always visible: through the wall, and no depth written */
    reset();
    r3_draw_mesh(&ctx, &wall, &identity);
    r3_line_style over = red;
    over.always_visible = 1;
    line(r3_vec3_make(-1.0f, 0.21875f, -2.0f), r3_vec3_make(1.0f, 0.21875f, -2.0f), &over);
    CHECK(only_row(28, 16, 47, RED), "always visible: through the wall (%d red)", count(RED));
    CHECK(depth[28 * W + 40] == 0 && depth[28 * W + 20] == 6500, "always visible writes no depth (%d, %d)",
          depth[28 * W + 40], depth[28 * W + 20]);

    /* Lying on a wall tilted back by 0.3 per unit up (z = -2 + 0.3 y): a pixel's centre is up to half a row from
       the line, where the wall is up to about 0.5% nearer than the line. The slack lets the line win. */
    r3_vec3 tilted_corners[4] = { { -1, -1, -2.3f }, { 1, -1, -2.3f }, { 1, 1, -1.7f }, { -1, 1, -1.7f } };
    r3_vertex tilted_vertices[4];
    r3_mesh tilted = quad_mesh(tilted_vertices, tilted_corners);
    static const float heights[4] = { 0.06805f, 0.2f, -0.15f, 0.33f };
    for (int h = 0; h < 4; h++) {
        float y = heights[h];
        r3_vec3 a = r3_vec3_make(-0.5f, y, -2.0f + 0.3f * y), b = r3_vec3_make(0.5f, y, -2.0f + 0.3f * y);
        reset();
        line(a, b, &over);
        int drawn = count(RED);
        reset();
        r3_draw_mesh(&ctx, &tilted, &identity);
        line(a, b, &red);
        CHECK(drawn > 10 && count(RED) == drawn, "a line lying on a tilted wall at y %.3f shows whole (%d of %d)", y,
              count(RED), drawn);
    }

    /* from behind the camera: cut at the near plane, then at the left edge (w 0.5), to x 16 at w 1 */
    reset();
    line(r3_vec3_make(-0.5f, 0.0f, 1.0f), r3_vec3_make(-0.5f, 0.0f, -1.0f), &red);
    CHECK(only_row(32, 0, 15, RED), "through the near plane and the left side: x 0..15 of row 32 (%d red)", count(RED));
    reset();
    line(r3_vec3_make(0.0f, 0.0f, 1.0f), r3_vec3_make(1.0f, 0.0f, 2.0f), &red);
    line(r3_vec3_make(NAN, 0.0f, -2.0f), r3_vec3_make(1.0f, 0.0f, -2.0f), &red);
    line(r3_vec3_make(INFINITY, 0.0f, -2.0f), r3_vec3_make(1.0f, 0.0f, -2.0f), &red);
    CHECK(count(RED) == 0, "behind the camera, NaN and infinite ends: nothing (%d red)", count(RED));
}

static void test_blend_and_fog(void)
{
    r3_vec3 a = r3_vec3_make(-1.0f, 0.21875f, -2.0f), b = r3_vec3_make(1.0f, 0.21875f, -2.0f);
    reset();
    r3_line_style add = style_of(RED, R3_BLEND_ADD);
    line(a, b, &add);
    CHECK(only_row(28, 16, 47, RED) && depth[28 * W + 20] == 0, "additive red over black: red, no depth");

    reset();
    r3_line_style half = style_of(RED, R3_BLEND_ALPHA);
    half.transparency = 128;
    line(a, b, &half);
    CHECK(R(pixel(20, 28)) >= 15 && R(pixel(20, 28)) <= 16, "alpha, transparency 128: half red, got %d", R(pixel(20, 28)));
    reset();
    half.transparency = 255;
    uint32_t phase = ctx.blend_phase;
    line(a, b, &half);
    CHECK(count(0) == W * W && ctx.blend_phase == phase, "transparency 255: nothing");

    reset();
    r3_set_fog(&ctx, FOG, 0.0f, 1.0f);
    r3_line_style red = style_of(RED, R3_BLEND_OPAQUE);
    line(a, b, &red);
    CHECK(only_row(28, 16, 47, FOG), "past the fog's end: the fog colour (%d fog pixels)", count(FOG));
    reset();
    r3_set_fog(&ctx, FOG, 0.0f, 1.0f);
    line(a, b, &add);
    CHECK(count(0) == W * W, "past the fog's end an additive line adds nothing");
    reset();
    r3_set_fog(&ctx, FOG, 0.0f, 4.0f); /* w 2: halfway, 16 of 32 steps */
    line(a, b, &red);
    uint16_t c = pixel(30, 28);
    CHECK(R(c) == 16 && B(c) == 16, "halfway into the fog: red and blue 16 each, got %d, %d", R(c), B(c));
}

/* a quad facing the camera at w 2, corners on the pixel centres 16.5 and 47.5 */
static const float Q = 0.96875f;

static void test_wireframe_quad(void)
{
    r3_vec3 corners[4] = { { -Q, -Q, -2 }, { Q, -Q, -2 }, { Q, Q, -2 }, { -Q, Q, -2 } };
    r3_vertex v[4];
    r3_mesh quad = quad_mesh(v, corners);
    r3_mat4 identity = r3_mat4_identity();
    int32_t adjacency[6];

    /* The outline: bottom 0 -> 1 takes x 16..46 of row 47, right 1 -> 2 rows 17..47, top 2 -> 3 x 17..47,
       left 3 -> 0 rows 16..46: each corner once. The diagonal y = 63 - x adds x 17..46, and the corner it starts
       from once more: both corners when it is drawn both ways (0 -> 2 and 2 -> 0), only corner 2 at (47, 16) when
       adjacency leaves it to triangle 0 (2 -> 0). */
    for (int adjacent = 0; adjacent < 2; adjacent++) {
        quad.adjacency = NULL;
        if (adjacent) r3_mesh_build_adjacency(&quad, adjacency);
        reset();
        r3_line_style glow = style_of((uint16_t)(8 << 11), R3_BLEND_ADD);
        r3_draw_mesh_wireframe(&ctx, &quad, &identity, &glow);
        int edge = 0, diagonal = 0, other = 0;
        for (int y = 0; y < W; y++)
            for (int x = 0; x < W; x++) {
                int r = R(pixel(x, y));
                int on_outline = x >= 16 && x <= 47 && y >= 16 && y <= 47 && (x == 16 || x == 47 || y == 16 || y == 47);
                int diagonal_start = (x == 47 && y == 16) || (!adjacent && x == 16 && y == 47);
                if (on_outline) edge += r == (diagonal_start ? 16 : 8);
                else if (x + y == 63) diagonal += r == (adjacent ? 8 : 16);
                else other += pixel(x, y) != 0;
            }
        CHECK(edge == 124, "%s: the outline once, the diagonal's start twice (%d of 124)",
              adjacent ? "adjacency" : "no adjacency", edge);
        CHECK(diagonal == 30, "%s: the shared diagonal %s (%d of 30)", adjacent ? "adjacency" : "no adjacency",
              adjacent ? "once" : "twice", diagonal);
        CHECK(other == 0, "nothing else (%d pixels)", other);
    }

    /* facing away: nothing, unless back faces are asked for */
    r3_vec3 turned[4] = { corners[3], corners[2], corners[1], corners[0] };
    r3_mesh back = quad_mesh(v, turned);
    r3_line_style red = style_of(RED, R3_BLEND_OPAQUE);
    reset();
    r3_draw_mesh_wireframe(&ctx, &back, &identity, &red);
    CHECK(count(RED) == 0, "a quad facing away draws no edges (%d red)", count(RED));
    red.back_faces = 1;
    r3_draw_mesh_wireframe(&ctx, &back, &identity, &red);
    CHECK(count(RED) == 154, "with back_faces it does: 124 + 30 pixels (%d red)", count(RED));

    /* A floor 0.01 below the eye, from w 3 to 10, is all but edge-on: it fits in row 32, and its plane at the
       row's centre is at w 0.64. Behind a wall at w 2 its edges must stay hidden all the same. */
    r3_vec3 low_corners[4] = { { -1, -0.01f, -3 }, { 1, -0.01f, -3 }, { 1, -0.01f, -10 }, { -1, -0.01f, -10 } };
    r3_vec3 wall_corners[4] = { { -1, -0.5f, -2 }, { 1, -0.5f, -2 }, { 1, 0.5f, -2 }, { -1, 0.5f, -2 } };
    r3_vertex low_vertices[4], wall_vertices[4];
    r3_mesh low = quad_mesh(low_vertices, low_corners), wall = quad_mesh(wall_vertices, wall_corners);
    reset();
    r3_draw_mesh_wireframe(&ctx, &low, &identity, &red);
    int edges = count(RED);
    reset();
    r3_draw_mesh(&ctx, &wall, &identity);
    r3_draw_mesh_wireframe(&ctx, &low, &identity, &red);
    CHECK(edges > 10 && count(RED) == 0, "an edge-on floor's %d edge pixels stay behind the wall (%d show)", edges,
          count(RED));

    /* too many vertices for the scratch: nothing, like r3_draw_mesh */
    reset();
    ctx.scratch_capacity = 3;
    r3_draw_mesh_wireframe(&ctx, &quad, &identity, &red);
    CHECK(count(RED) == 0, "a mesh bigger than the scratch draws nothing");
}

/* a cube of side 2 around (0, 0, -4), faces wound counter-clockwise from outside */
static r3_vertex cube_vertices[24];
static uint16_t cube_indices[36];

static r3_mesh cube_mesh(void)
{
    static const float normals[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const float tangents[6][3] = { { 0, 1, 0 }, { 0, 1, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 } };
    static const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int f = 0; f < 6; f++) {
        r3_vec3 n = r3_vec3_make(normals[f][0], normals[f][1], normals[f][2]);
        r3_vec3 t = r3_vec3_make(tangents[f][0], tangents[f][1], tangents[f][2]);
        r3_vec3 b = r3_vec3_make(n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x);
        for (int k = 0; k < 4; k++) {
            r3_vertex *v = &cube_vertices[f * 4 + k];
            float cu = corners[k][0], cv = corners[k][1];
            memset(v, 0, sizeof *v);
            v->position = r3_vec3_make(n.x + t.x * cu + b.x * cv, n.y + t.y * cu + b.y * cv,
                                       n.z + t.z * cu + b.z * cv - 4.0f);
            v->normal = n;
        }
        uint16_t base = (uint16_t)(f * 4);
        uint16_t *o = &cube_indices[f * 6];
        o[0] = base; o[1] = base + 1; o[2] = base + 2;
        o[3] = base; o[4] = base + 2; o[5] = base + 3;
    }
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = cube_vertices;
    mesh.indices = cube_indices;
    mesh.vertex_count = 24;
    mesh.triangle_count = 12;
    return mesh;
}

static void test_wireframe_cube(void)
{
    /* From inside its x and y extent only the front face (w 3) faces the camera. The back face's top edge
       (y 1, w 5) is row 25.6 from x 25.6 to 38.4; the front face's edges and diagonal are nowhere near (32, 25). */
    r3_mesh cube = cube_mesh();
    r3_mat4 identity = r3_mat4_identity();
    r3_line_style red = style_of(RED, R3_BLEND_OPAQUE);
    reset();
    r3_draw_mesh_wireframe(&ctx, &cube, &identity, &red);
    CHECK(pixel(32, 25) == 0 && pixel(32, 21) == RED, "front faces only: the front's top edge (row 21), not the back's");
    reset();
    red.back_faces = 1;
    r3_draw_mesh_wireframe(&ctx, &cube, &identity, &red);
    CHECK(pixel(32, 25) == RED, "back_faces: the back face's top edge too");
    /* over the solid cube the back edges are hidden behind its front */
    reset();
    r3_draw_mesh(&ctx, &cube, &identity);
    r3_draw_mesh_wireframe(&ctx, &cube, &identity, &red);
    CHECK(pixel(32, 25) != RED && pixel(32, 21) == RED, "over the solid cube: the front's edges, not the back's");
}

/* A floor of 8 x 8 cells seen at a grazing angle, and a wall floating above it nearer the camera. */
#define GRID 8
static r3_vertex floor_vertices[(GRID + 1) * (GRID + 1)];
static uint16_t floor_indices[GRID * GRID * 6];
static int32_t floor_adjacency[GRID * GRID * 6];

static void grazing_view(void)
{
    reset();
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0, 0, 0), r3_vec3_make(0.0f, -0.12f, -1.0f), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 1.2f, 0.1f);
}

static void test_wireframe_on_surface(const char *out)
{
    for (int z = 0; z <= GRID; z++)
        for (int x = 0; x <= GRID; x++) {
            r3_vertex *v = &floor_vertices[z * (GRID + 1) + x];
            memset(v, 0, sizeof *v);
            /* a slight rise along z, so the cells are not all in one plane */
            v->position = r3_vec3_make(-4.0f + 8.0f * x / GRID, -0.3f + 0.02f * ((x + z) & 1), -0.5f - 40.0f * z / GRID);
            v->normal = r3_vec3_make(0, 1, 0);
        }
    uint16_t *o = floor_indices;
    for (int z = 0; z < GRID; z++)
        for (int x = 0; x < GRID; x++) {
            uint16_t i0 = (uint16_t)(z * (GRID + 1) + x), i1 = i0 + 1, i3 = (uint16_t)(i0 + GRID + 1), i2 = i3 + 1;
            *o++ = i0; *o++ = i1; *o++ = i2;
            *o++ = i0; *o++ = i2; *o++ = i3;
        }
    r3_mesh floor_mesh;
    memset(&floor_mesh, 0, sizeof floor_mesh);
    floor_mesh.vertices = floor_vertices;
    floor_mesh.indices = floor_indices;
    floor_mesh.vertex_count = (GRID + 1) * (GRID + 1);
    floor_mesh.triangle_count = GRID * GRID * 2;
    r3_texture grey = { &white_texel, 0, 0, NULL, 0 };
    uint16_t grey_texel = GREY;
    grey.texels = &grey_texel;
    floor_mesh.texture = &grey;

    r3_vec3 wall_corners[4] = { { -1.0f, -0.25f, -3.0f }, { 1.0f, -0.25f, -3.0f }, { 1.0f, 0.3f, -3.0f }, { -1.0f, 0.3f, -3.0f } };
    r3_vertex wall_vertices[4];
    r3_mesh wall = quad_mesh(wall_vertices, wall_corners);
    r3_mat4 identity = r3_mat4_identity();
    r3_line_style red = style_of(RED, R3_BLEND_OPAQUE), over = red;
    over.always_visible = 1;
    static uint8_t wire[W * W], walled[W * W];
    static uint16_t wall_color[W * W];

    for (int adjacent = 0; adjacent < 2; adjacent++) {
        floor_mesh.adjacency = NULL;
        if (adjacent) r3_mesh_build_adjacency(&floor_mesh, floor_adjacency);
        const char *how = adjacent ? "with adjacency" : "without adjacency";

        /* where the edges are, drawn over nothing */
        grazing_view();
        r3_draw_mesh_wireframe(&ctx, &floor_mesh, &identity, &over);
        int wire_pixels = 0;
        for (int i = 0; i < W * W; i++) wire_pixels += wire[i] = color[i] == RED;
        CHECK(wire_pixels > 300, "%s: the floor's edges cover %d pixels", how, wire_pixels);

        /* over the floor itself: every one of them */
        grazing_view();
        r3_draw_mesh(&ctx, &floor_mesh, &identity);
        r3_draw_mesh_wireframe(&ctx, &floor_mesh, &identity, &red);
        int missing = 0, stray = 0;
        for (int i = 0; i < W * W; i++) {
            missing += wire[i] && color[i] != RED;
            stray += !wire[i] && color[i] == RED;
        }
        CHECK(missing == 0 && stray == 0, "%s: over its own surface every edge pixel shows (%d missing, %d stray)",
              how, missing, stray);
        if (adjacent) {
            char path[512];
            snprintf(path, sizeof path, "%s/lines.bmp", out);
            save_bmp_565(path, color, W, W);
        }

        /* the wall in front hides them all */
        grazing_view();
        r3_draw_mesh(&ctx, &wall, &identity);
        int wall_pixels = 0;
        for (int i = 0; i < W * W; i++) wall_pixels += walled[i] = depth[i] != 0;
        memcpy(wall_color, color, sizeof wall_color);
        grazing_view();
        r3_draw_mesh(&ctx, &floor_mesh, &identity);
        r3_draw_mesh(&ctx, &wall, &identity);
        r3_draw_mesh_wireframe(&ctx, &floor_mesh, &identity, &red);
        int through = 0, behind = 0;
        for (int i = 0; i < W * W; i++) {
            through += walled[i] && color[i] != wall_color[i];
            behind += walled[i] && wire[i];
        }
        CHECK(wall_pixels > 100 && behind > 10, "%s: the wall (%d pixels) covers %d edge pixels", how, wall_pixels, behind);
        CHECK(through == 0, "%s: no edge shows through the wall (%d pixels)", how, through);
    }
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_2d();
    test_3d();
    test_depth_and_clipping();
    test_blend_and_fog();
    test_wireframe_quad();
    test_wireframe_cube();
    test_wireframe_on_surface(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
