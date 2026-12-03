/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for the far plane and for skipping whole meshes by their bounds: nothing past the far plane, a triangle
 * cut where it crosses it, lines and sprites alike, shadow volumes left whole; bounds that hold every vertex; and
 * meshes thrown at the camera from all sides, under every kind of matrix, drawing exactly what they draw without
 * bounds - while the ones out of view are skipped before their vertices are touched.
 *
 *   test_culling <output folder>
 *
 * The output folder receives a floor cut by the far plane (culling.bmp) for eyeballing.
 */
#include "r3d.h"
#include "test_util.h"

#define PI 3.14159265358979f
#define W 96
#define H 64

static uint16_t color[W * H], depth[W * H];
static uint8_t stencil[W * H];
static uint16_t color_b[W * H], depth_b[W * H];
static uint8_t stencil_b[W * H];
static r3_clip_vertex scratch[64], scratch_b[64], prepared[64];
static r3_context ctx, ctx_b;

static const uint16_t CLEAR = 0x0010;
static const uint16_t quad_indices[6] = { 0, 1, 2, 0, 2, 3 };

/* Camera at the origin looking down -Z, 90 degrees up and down, everything lit full white. */
static void reset(r3_context *c, uint16_t *col, uint16_t *dep, uint8_t *sten, r3_clip_vertex *scr)
{
    r3_init(c, W, H, col, dep, sten, scr, 64);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(c, &view, PI / 2.0f, 0.1f);
    c->ambient = r3_vec3_make(1.0f, 1.0f, 1.0f);
    r3_clear(c, CLEAR);
}

static r3_mesh mesh_of(const r3_vertex *v, const uint16_t *indices, int vertex_count, int triangle_count)
{
    r3_mesh m;
    memset(&m, 0, sizeof m);
    m.vertices = v;
    m.indices = indices;
    m.vertex_count = vertex_count;
    m.triangle_count = triangle_count;
    return m;
}

static int drawn(int x, int y) { return color[y * W + x] != CLEAR; }

/* A floor at y = -1 from z = -0.5 to z = -40, wide enough to fill the lower half of the view. */
static r3_vertex floor_vertices[4];
static void make_floor(void)
{
    const float z0 = -0.5f, z1 = -40.0f, x = 60.0f;
    const r3_vec3 corners[4] = { { -x, -1, z0 }, { x, -1, z0 }, { x, -1, z1 }, { -x, -1, z1 } };
    for (int i = 0; i < 4; i++) {
        memset(&floor_vertices[i], 0, sizeof floor_vertices[i]);
        floor_vertices[i].position = corners[i];
        floor_vertices[i].normal = r3_vec3_make(0, 1, 0);
    }
}

/* the floor's row at depth w: y = -1 projects to half_height + half_height / w */
static float floor_row(float w) { return H * 0.5f + H * 0.5f / w; }

static void test_far_plane(void)
{
    make_floor();
    r3_mesh floor_mesh = mesh_of(floor_vertices, quad_indices, 4, 2);
    r3_mat4 identity = r3_mat4_identity();

    reset(&ctx, color, depth, stencil, scratch);
    CHECK(isinf(ctx.far_plane), "no far plane after r3_init");
    r3_draw_mesh(&ctx, &floor_mesh, &identity);
    /* without a far plane the floor reaches up to its far edge at w = 40, just under the middle row */
    int lowest_clear = -1;
    for (int y = 0; y < H; y++)
        if (!drawn(W / 2, y)) lowest_clear = y;
    CHECK(lowest_clear >= 0 && lowest_clear < (int)floor_row(40.0f) + 1, "the whole floor: clear down to row %d",
          lowest_clear);

    const float far = 4.0f;
    reset(&ctx, color, depth, stencil, scratch);
    r3_set_far_plane(&ctx, far);
    CHECK(ctx.far_plane == far, "far plane set");
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&ctx, &view, PI / 2.0f, 0.1f);
    CHECK(ctx.far_plane == far, "r3_set_camera keeps the far plane");
    r3_draw_mesh(&ctx, &floor_mesh, &identity);
    /* rows of the floor nearer than the plane are drawn, rows past it are not; the row at the plane may go either
       way */
    int edge = (int)floor_row(far);
    int ok = 1;
    for (int y = 0; y < H; y++) {
        int expect_drawn = y > edge + 1, expect_clear = y < edge - 1;
        for (int x = 0; x < W; x++) {
            if (expect_drawn && !drawn(x, y)) ok = 0;
            if (expect_clear && drawn(x, y)) ok = 0;
        }
    }
    CHECK(ok, "the floor stops at the far plane (row %d)", edge);

    /* 0, negative, NaN and infinity all take the plane away */
    const float off[4] = { 0.0f, -3.0f, NAN, INFINITY };
    for (int i = 0; i < 4; i++) {
        r3_set_far_plane(&ctx, far);
        r3_set_far_plane(&ctx, off[i]);
        CHECK(isinf(ctx.far_plane) && ctx.far_plane > 0.0f, "far plane %g is no plane", off[i]);
    }

    /* a triangle wholly past it draws nothing at all */
    reset(&ctx, color, depth, stencil, scratch);
    r3_set_far_plane(&ctx, 0.4f);
    r3_draw_mesh(&ctx, &floor_mesh, &identity);
    int any = 0;
    for (int i = 0; i < W * H; i++) any |= color[i] != CLEAR;
    CHECK(!any, "a floor wholly past the far plane draws nothing");
}

static void test_lines_and_sprites(void)
{
    r3_line_style style;
    memset(&style, 0, sizeof style);
    style.color = 0xFFFF;
    /* a line straight into the screen just below the middle, from w = 1 to w = 30 */
    const r3_vec3 points[2] = { { 0.0f, -0.2f, -1.0f }, { 0.0f, -0.2f, -30.0f } };
    reset(&ctx, color, depth, stencil, scratch);
    r3_set_far_plane(&ctx, 2.0f);
    r3_draw_lines(&ctx, points, 1, &style);
    /* y = -0.2 at depth w is at row 32 + 6.4 / w: w = 1 -> 38.4, w = 2 -> 35.2, w = 30 -> 32.2 */
    int near_part = 0, far_part = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (drawn(x, y)) {
                if (y >= 36) near_part++;
                if (y <= 34) far_part++;
            }
    CHECK(near_part > 0 && far_part == 0, "a line stops at the far plane (%d near, %d past)", near_part, far_part);

    r3_sprite sprites[2];
    memset(sprites, 0, sizeof sprites);
    sprites[0].position = r3_vec3_make(-1.0f, 0.0f, -3.0f);  /* nearer than the plane */
    sprites[1].position = r3_vec3_make(1.0f, 0.0f, -6.0f);   /* past it */
    for (int i = 0; i < 2; i++) {
        sprites[i].size = 1.0f;
        sprites[i].r = sprites[i].g = sprites[i].b = sprites[i].a = 255;
    }
    reset(&ctx, color, depth, stencil, scratch);
    r3_set_far_plane(&ctx, 5.0f);
    r3_draw_sprites(&ctx, sprites, 2, NULL, R3_BLEND_OPAQUE, 0);
    int left = 0, right = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (drawn(x, y)) {
                if (x < W / 2) left++;
                else right++;
            }
    CHECK(left > 0 && right == 0, "a sprite past the far plane is left out (%d nearer, %d past)", left, right);
}

/* A closed box, 24 vertices and 12 triangles facing out. */
static r3_vertex box_vertices[24];
static uint16_t box_indices[36];
static int32_t box_adjacency[36];
static r3_mesh make_box(void)
{
    static const float faces[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    for (int f = 0; f < 6; f++) {
        r3_vec3 n = r3_vec3_make(faces[f][0], faces[f][1], faces[f][2]);
        r3_vec3 u = fabsf(n.x) > 0.5f ? r3_vec3_make(0, 1, 0) : r3_vec3_make(1, 0, 0);
        r3_vec3 v = r3_vec3_make(n.y * u.z - n.z * u.y, n.z * u.x - n.x * u.z, n.x * u.y - n.y * u.x);
        const float su[4] = { -1, 1, 1, -1 }, sv[4] = { -1, -1, 1, 1 };
        for (int k = 0; k < 4; k++) {
            r3_vertex *out = &box_vertices[f * 4 + k];
            memset(out, 0, sizeof *out);
            out->position = r3_vec3_make(n.x + u.x * su[k] + v.x * sv[k], n.y + u.y * su[k] + v.y * sv[k],
                                         n.z + u.z * su[k] + v.z * sv[k]);
            out->normal = n;
            out->u = su[k] * 0.5f + 0.5f;
            out->v = sv[k] * 0.5f + 0.5f;
        }
        for (int k = 0; k < 6; k++) box_indices[f * 6 + k] = (uint16_t)(f * 4 + quad_indices[k]);
    }
    r3_mesh m = mesh_of(box_vertices, box_indices, 24, 12);
    r3_mesh_build_adjacency(&m, box_adjacency);
    return m;
}

static void test_shadows_not_cut(void)
{
    /* A box in front of a wall, its shadow volume running on far past the wall and past the far plane. The
       volumes count where they are behind the surface, so the part past the plane is what closes them: the
       same stencil with and without a far plane. */
    r3_mesh box = make_box();
    r3_mat4 model = r3_mat4_translation(0.0f, 0.0f, -3.0f);
    r3_vertex wall[4];
    const r3_vec3 corners[4] = { { -20, -20, -5 }, { 20, -20, -5 }, { 20, 20, -5 }, { -20, 20, -5 } };
    for (int i = 0; i < 4; i++) {
        memset(&wall[i], 0, sizeof wall[i]);
        wall[i].position = corners[i];
        wall[i].normal = r3_vec3_make(0, 0, 1);
    }
    r3_mesh wall_mesh = mesh_of(wall, quad_indices, 4, 2);
    r3_mat4 identity = r3_mat4_identity();
    r3_light light;
    memset(&light, 0, sizeof light);
    light.type = R3_LIGHT_DIRECTIONAL;
    light.direction = r3_vec3_normalize(r3_vec3_make(0.3f, -0.2f, -1.0f));
    reset(&ctx, color, depth, stencil, scratch);
    reset(&ctx_b, color_b, depth_b, stencil_b, scratch_b);
    r3_set_far_plane(&ctx_b, 6.0f);
    r3_draw_mesh(&ctx, &wall_mesh, &identity);
    r3_draw_mesh(&ctx_b, &wall_mesh, &identity);
    r3_draw_shadow_volume(&ctx, &box, &model, &light, 30.0f);
    r3_draw_shadow_volume(&ctx_b, &box, &model, &light, 30.0f);
    int shadowed = 0;
    for (int i = 0; i < W * H; i++) shadowed += stencil[i] != 0;
    CHECK(shadowed > 100, "the box shadows the wall (%d pixels)", shadowed);
    CHECK(!memcmp(stencil, stencil_b, sizeof stencil), "a far plane leaves shadow volumes whole");
}

static uint32_t seed = 12345u;
static float rnd(float low, float high)
{
    seed = seed * 1664525u + 1013904223u;
    return low + (high - low) * (float)(seed >> 8) / 16777216.0f;
}

static void test_bounds(void)
{
    r3_mesh box = make_box();
    r3_mesh_build_bounds(&box);
    CHECK(vec_close(box.bounds_center, r3_vec3_make(0, 0, 0), 1e-6f), "box centred");
    CHECK(box.bounds_radius >= sqrtf(3.0f) && box.bounds_radius < sqrtf(3.0f) * 1.001f, "box radius %g",
          box.bounds_radius);

    /* random clouds: every vertex inside */
    r3_vertex cloud[50];
    memset(cloud, 0, sizeof cloud);
    int ok = 1;
    for (int trial = 0; trial < 200; trial++) {
        int count = 1 + trial % 50;
        r3_vec3 offset = r3_vec3_make(rnd(-1000, 1000), rnd(-1000, 1000), rnd(-1000, 1000));
        float size = rnd(0.001f, 100.0f);
        for (int i = 0; i < count; i++)
            cloud[i].position = r3_vec3_make(offset.x + rnd(-size, size), offset.y + rnd(-size, size) * 0.1f,
                                             offset.z + rnd(-size, size));
        r3_mesh m = mesh_of(cloud, quad_indices, count, 0);
        r3_mesh_build_bounds(&m);
        if (!(m.bounds_radius > 0.0f)) ok = 0;
        for (int i = 0; i < count; i++) {
            float dx = cloud[i].position.x - m.bounds_center.x, dy = cloud[i].position.y - m.bounds_center.y;
            float dz = cloud[i].position.z - m.bounds_center.z;
            if (sqrtf(dx * dx + dy * dy + dz * dz) > m.bounds_radius) ok = 0;
        }
    }
    CHECK(ok, "bounds hold every vertex of random clouds");

    r3_mesh empty = mesh_of(cloud, quad_indices, 0, 0);
    empty.bounds_radius = 5.0f;
    r3_mesh_build_bounds(&empty);
    CHECK(empty.bounds_radius == 0.0f, "no vertices: no bounds");

    cloud[0].position = r3_vec3_make(0, 0, 0);
    cloud[1].position = r3_vec3_make(NAN, 0, 0);
    cloud[2].position = r3_vec3_make(1, 0, 0);
    r3_mesh broken = mesh_of(cloud, quad_indices, 3, 0);
    r3_mesh_build_bounds(&broken);
    CHECK(!(broken.bounds_radius <= 1e30f), "a NaN vertex: bounds that never cull (%g)", broken.bounds_radius);
}

/* A model matrix of a random kind: rotation and scale (any order, so shear too), mirrored or not, placed
   anywhere around the camera - in view, beside it, behind it, past the far plane. */
static r3_mat4 random_model(int trial)
{
    r3_mat4 rx = r3_mat4_rotation_x(rnd(0, 2 * PI)), ry = r3_mat4_rotation_y(rnd(0, 2 * PI)),
            rz = r3_mat4_rotation_z(rnd(0, 2 * PI));
    r3_mat4 r = r3_mat4_multiply(&rx, &ry);
    r = r3_mat4_multiply(&r, &rz);
    float sx = rnd(0.05f, 3.0f), sy = rnd(0.05f, 3.0f), sz = rnd(0.05f, 3.0f);
    if (trial % 7 == 0) sx = -sx; /* mirrored */
    r3_mat4 s = r3_mat4_scale(sx, sy, sz);
    r3_mat4 linear = trial % 2 ? r3_mat4_multiply(&r, &s) : r3_mat4_multiply(&s, &r); /* S * R shears */
    if (trial % 3 == 0) { /* and again, for a shear that is not a scale after a rotation */
        r3_mat4 r2 = r3_mat4_rotation_y(rnd(0, 2 * PI));
        r3_mat4 s2 = r3_mat4_scale(rnd(0.2f, 2.0f), rnd(0.2f, 2.0f), rnd(0.2f, 2.0f));
        linear = r3_mat4_multiply(&linear, &r2);
        linear = r3_mat4_multiply(&s2, &linear);
    }
    r3_mat4 t = r3_mat4_translation(rnd(-25, 25), rnd(-18, 18), rnd(-35, 12));
    return r3_mat4_multiply(&t, &linear);
}

static int frames_equal(void)
{
    return !memcmp(color, color_b, sizeof color) && !memcmp(depth, depth_b, sizeof depth) &&
           ctx.blend_phase == ctx_b.blend_phase;
}

/* Every draw call, with bounds into ctx and without into ctx_b, must make the same frame. */
static void test_culling_draws_the_same(void)
{
    r3_mesh with = make_box(), without = with;
    r3_mesh_build_bounds(&with);
    static const r3_blend blends[3] = { R3_BLEND_OPAQUE, R3_BLEND_ALPHA, R3_BLEND_ADD };
    r3_line_style lines;
    memset(&lines, 0, sizeof lines);
    lines.color = 0x07E0;
    lines.blend = R3_BLEND_ALPHA;
    lines.transparency = 100;
    lines.back_faces = 1;

    int skipped = 0, kept = 0, mismatches = 0, skipped_but_visible = 0;
    const int trials = 3000;
    for (int trial = 0; trial < trials; trial++) {
        if (trial % 50 == 0) { /* a new frame now and then: some far planes, some cameras turned */
            reset(&ctx, color, depth, stencil, scratch);
            reset(&ctx_b, color_b, depth_b, stencil_b, scratch_b);
            r3_mat4 view = r3_mat4_look_at(r3_vec3_make(rnd(-2, 2), rnd(-2, 2), rnd(-2, 2)),
                                           r3_vec3_make(rnd(-5, 5), rnd(-5, 5), -20.0f), r3_vec3_make(0, 1, 0));
            float fov = rnd(0.4f, 2.4f), near = rnd(0.05f, 1.0f);
            r3_set_camera(&ctx, &view, fov, near);
            r3_set_camera(&ctx_b, &view, fov, near);
            float far = trial % 100 == 0 ? 0.0f : rnd(5.0f, 30.0f);
            r3_set_far_plane(&ctx, far);
            r3_set_far_plane(&ctx_b, far);
        }
        r3_mat4 model = random_model(trial);
        with.blend = without.blend = blends[trial % 3];
        with.transparency = without.transparency = with.blend == R3_BLEND_OPAQUE ? 0 : 90;

        /* r3_draw_mesh: scratch untouched when skipped (no vertex is even transformed) */
        scratch[0].outcode = 0xFF;
        uint16_t before[W * H];
        memcpy(before, color_b, sizeof before);
        r3_draw_mesh(&ctx, &with, &model);
        r3_draw_mesh(&ctx_b, &without, &model);
        int was_skipped = scratch[0].outcode == 0xFF;
        if (was_skipped) {
            skipped++;
            if (memcmp(before, color_b, sizeof before)) skipped_but_visible++;
        } else {
            kept++;
        }
        if (!frames_equal()) mismatches++;

        /* the prepared pair */
        r3_prepare_mesh(&ctx, &with, &model, prepared);
        r3_draw_prepared_mesh(&ctx, &with, prepared);
        r3_prepare_mesh(&ctx_b, &without, &model, scratch_b);
        r3_draw_prepared_mesh(&ctx_b, &without, scratch_b);
        if (!frames_equal()) mismatches++;

        /* wireframes, on their own and prepared */
        r3_draw_mesh_wireframe(&ctx, &with, &model, &lines);
        r3_draw_mesh_wireframe(&ctx_b, &without, &model, &lines);
        r3_draw_prepared_mesh_wireframe(&ctx, &with, prepared, &lines);
        r3_draw_prepared_mesh_wireframe(&ctx_b, &without, scratch_b, &lines);
        if (!frames_equal()) mismatches++;
        if (mismatches) break;
    }
    CHECK(!mismatches, "meshes skipped by their bounds draw what they draw without them (%d mismatches)", mismatches);
    CHECK(!skipped_but_visible, "no skipped mesh would have drawn a pixel (%d did)", skipped_but_visible);
    CHECK(skipped > trials / 4 && kept > trials / 10, "both kinds were tried: %d skipped, %d drawn", skipped, kept);
    printf("culling: %d of %d meshes skipped\n", skipped, trials);
}

/* a mesh with no bounds is never skipped, whatever its matrix */
static void test_no_bounds_no_skip(void)
{
    r3_mesh box = make_box();
    reset(&ctx, color, depth, stencil, scratch);
    r3_mat4 behind = r3_mat4_translation(0, 0, 50);
    scratch[0].outcode = 0xFF;
    r3_draw_mesh(&ctx, &box, &behind);
    CHECK(scratch[0].outcode != 0xFF, "without bounds the vertices are transformed");
    r3_mesh_build_bounds(&box);
    scratch[0].outcode = 0xFF;
    r3_draw_mesh(&ctx, &box, &behind);
    CHECK(scratch[0].outcode == 0xFF, "with bounds a box behind the camera is skipped");
    /* scaled up around the camera it surrounds it: some of it is in view, so it must be drawn */
    r3_mat4 around = r3_mat4_scale(10, 10, 10);
    scratch[0].outcode = 0xFF;
    r3_draw_mesh(&ctx, &box, &around);
    CHECK(scratch[0].outcode != 0xFF, "a box scaled around the camera is not skipped");
}

/* With fog, a far plane at the fog's end and the background cleared to the fog colour, a frame drawn in the
   documented order - opaque meshes and lines, then the see-through ones from far to near - comes out the same as
   without the plane: all it leaves out is what would have been fog colour. */
static float view_depth(const r3_context *c, r3_vec3 p)
{
    const float *v = c->view.m;
    return -(v[2] * p.x + v[6] * p.y + v[10] * p.z + v[14]);
}

static void draw_fog_scene(r3_context *c, uint16_t *col, uint16_t *dep, uint8_t *sten, r3_clip_vertex *scr, float far)
{
    const uint16_t haze = r3_rgb565(90, 100, 120);
    reset(c, col, dep, sten, scr);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0.0f, 0.5f, 0.0f), r3_vec3_make(0.3f, 0.2f, -10.0f), r3_vec3_make(0, 1, 0));
    r3_set_camera(c, &view, 1.2f, 0.1f);
    c->ambient = r3_vec3_make(0.4f, 0.4f, 0.4f);
    c->lights[0].type = R3_LIGHT_DIRECTIONAL;
    c->lights[0].direction = r3_vec3_normalize(r3_vec3_make(0.4f, -1.0f, -0.3f));
    c->lights[0].color = r3_vec3_make(0.8f, 0.7f, 0.6f);
    c->light_count = 1;
    r3_set_fog(c, haze, 3.0f, 12.0f);
    r3_set_far_plane(c, far);
    r3_clear(c, haze);

    /* opaque: the floor, a row of boxes into the distance, two lines into it */
    make_floor();
    r3_mesh floor_mesh = mesh_of(floor_vertices, quad_indices, 4, 2);
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(c, &floor_mesh, &identity);
    r3_mesh box = make_box();
    r3_mesh_build_bounds(&box);
    r3_vec3 box_at[3][12];
    for (int pass = 0; pass < 3; pass++)
        for (int i = 0; i < 12; i++)
            box_at[pass][i] = r3_vec3_make(-4.0f + 1.5f * (float)pass + 0.3f * (float)i, 0.0f, -2.0f - 2.5f * (float)i);
    for (int i = 0; i < 12; i++) {
        r3_mat4 at = r3_mat4_translation(box_at[0][i].x, box_at[0][i].y, box_at[0][i].z);
        r3_draw_mesh(c, &box, &at);
    }
    r3_line_style style;
    memset(&style, 0, sizeof style);
    style.color = 0xF800;
    const r3_vec3 points[4] = { { 1.0f, 0.0f, -1.0f }, { 3.0f, 2.0f, -35.0f }, { -2.0f, -0.5f, -2.0f }, { -1.0f, 1.5f, -38.0f } };
    r3_draw_lines(c, points, 2, &style);

    /* see-through: ALPHA boxes and sprites together from far to near, then the additive ones */
    r3_sprite sprites[16];
    memset(sprites, 0, sizeof sprites);
    for (int i = 0; i < 16; i++) { /* already far to near */
        sprites[i].position = r3_vec3_make(2.0f - 0.2f * (float)i, 1.0f, -30.0f + 1.8f * (float)i);
        sprites[i].size = 1.5f;
        sprites[i].r = 255; sprites[i].g = 180; sprites[i].b = 60; sprites[i].a = 200;
    }
    box.blend = R3_BLEND_ALPHA;
    box.transparency = 80;
    for (int b = 11, s = 0; b >= 0 || s < 16;) {
        int box_next = s == 16 || (b >= 0 && view_depth(c, box_at[1][b]) > view_depth(c, sprites[s].position));
        if (box_next) {
            r3_mat4 at = r3_mat4_translation(box_at[1][b].x, box_at[1][b].y, box_at[1][b].z);
            r3_draw_mesh(c, &box, &at);
            b--;
        } else {
            r3_draw_sprites(c, &sprites[s++], 1, NULL, R3_BLEND_ALPHA, 0);
        }
    }
    box.blend = R3_BLEND_ADD;
    for (int i = 0; i < 12; i++) {
        r3_mat4 at = r3_mat4_translation(box_at[2][i].x, box_at[2][i].y, box_at[2][i].z);
        r3_draw_mesh(c, &box, &at);
    }
    r3_draw_sprites(c, sprites, 16, NULL, R3_BLEND_ADD, 0);
}

static void test_far_plane_at_fog_end(void)
{
    draw_fog_scene(&ctx, color, depth, stencil, scratch, 0.0f);
    draw_fog_scene(&ctx_b, color_b, depth_b, stencil_b, scratch_b, 12.0f);
    int differ = 0, skipped_drawn = 0;
    for (int i = 0; i < W * H; i++) {
        differ += color[i] != color_b[i];
        skipped_drawn += depth[i] != depth_b[i]; /* what the plane left out had written depth: it was drawn */
    }
    CHECK(skipped_drawn > 0, "the far plane left something out (%d pixels of depth)", skipped_drawn);
    CHECK(!differ, "a far plane at the fog's end changes no pixel (%d did)", differ);
}

static void render_picture(const char *out)
{
    make_floor();
    r3_mesh floor_mesh = mesh_of(floor_vertices, quad_indices, 4, 2);
    r3_mat4 identity = r3_mat4_identity();
    reset(&ctx, color, depth, stencil, scratch);
    r3_set_far_plane(&ctx, 6.0f);
    r3_draw_mesh(&ctx, &floor_mesh, &identity);
    char path[512];
    snprintf(path, sizeof path, "%s/culling.bmp", out);
    save_bmp_565(path, color, W, H);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_far_plane();
    test_lines_and_sprites();
    test_shadows_not_cut();
    test_bounds();
    test_no_bounds_no_skip();
    test_culling_draws_the_same();
    test_far_plane_at_fog_end();
    render_picture(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
