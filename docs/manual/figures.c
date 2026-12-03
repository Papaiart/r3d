/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * The examples of the programmer's manual (docs/manual), and the pictures they draw. build_manual.py compiles
 * and runs this file, then copies the code between the //@ name and //@end markers into the manual, so every
 * listing there is code that drew the picture next to it.
 *
 *   manual_figures <output folder> <repository root>
 */
#include "r3d.h"
#include "r3d_model.h"
#include "r3d_particles.h"
#include "r3d_ui.h"
#include "r3d_bmp.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265358979f

static const char *out_folder, *root_folder;

static void save(const char *name, const uint16_t *pixels, int width, int height)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s.bmp", out_folder, name);
    if (!save_bmp_565(path, pixels, width, height)) printf("cannot write %s\n", path);
}

//@ buffers
#define W 320
#define H 200
#define MAX_VERTICES 4096

static uint16_t color[W * H];      /* RGB565: what goes to the screen */
static uint16_t depth[W * H];      /* 16-bit depth, larger = nearer */
static uint8_t stencil[W * H];     /* only for shadow volumes; may be NULL without them */
static r3_clip_vertex scratch[MAX_VERTICES]; /* one per vertex of the largest mesh (two for shadows) */
//@end

//@ checker
/* A 2^bits x 2^bits checkerboard with room for its mipmaps after it. */
static void make_checker(r3_texture *texture, uint16_t *texels, int bits, int cell, uint16_t a, uint16_t b)
{
    int size = 1 << bits;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++)
            texels[y * size + x] = ((x / cell + y / cell) & 1) ? a : b;
    r3_texture_build_mips(texture, texels, NULL, bits, bits, 0);
}
//@end

//@ grid
/* A flat floor in the XZ plane: cells x cells squares, size units wide, facing up (+Y). Texture coordinates
   repeat `repeat` times across it; the lightmap coordinates run 0..1 once. Returns the triangle count. */
static int make_grid(r3_vertex *v, uint16_t *indices, int cells, float size, float repeat)
{
    int n = cells + 1, t = 0;
    for (int z = 0; z < n; z++)
        for (int x = 0; x < n; x++) {
            float fx = (float)x / cells, fz = (float)z / cells;
            r3_vertex vertex = { { (fx - 0.5f) * size, 0.0f, (fz - 0.5f) * size }, { 0, 1, 0 },
                                 fx * repeat, fz * repeat, fx, fz };
            v[z * n + x] = vertex;
        }
    for (int z = 0; z < cells; z++)
        for (int x = 0; x < cells; x++) {
            uint16_t a = (uint16_t)(z * n + x), b = (uint16_t)(a + 1), c = (uint16_t)(a + n), d = (uint16_t)(c + 1);
            /* counter-clockwise seen from above: a, c, b and b, c, d */
            indices[t++] = a; indices[t++] = c; indices[t++] = b;
            indices[t++] = b; indices[t++] = c; indices[t++] = d;
        }
    return t / 3;
}
//@end

//@ box
/* A cube of side 1 around the origin: 6 faces of 4 vertices, so every face has its own normal. */
static void make_box(r3_vertex v[24], uint16_t indices[36])
{
    static const float normals[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const float across[6][3] = { { 0, 0, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { -1, 0, 0 } };
    static const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int f = 0; f < 6; f++) {
        r3_vec3 n = r3_vec3_make(normals[f][0], normals[f][1], normals[f][2]);
        r3_vec3 t = r3_vec3_make(across[f][0], across[f][1], across[f][2]);
        r3_vec3 b = r3_vec3_make(n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x);
        for (int k = 0; k < 4; k++) {
            float cu = corners[k][0], cv = corners[k][1];
            r3_vertex vertex = { { (n.x + t.x * cu + b.x * cv) * 0.5f, (n.y + t.y * cu + b.y * cv) * 0.5f,
                                   (n.z + t.z * cu + b.z * cv) * 0.5f },
                                 n, (cu + 1.0f) * 0.5f, (1.0f - cv) * 0.5f, 0.0f, 0.0f };
            v[f * 4 + k] = vertex;
        }
        static const int quad[6] = { 0, 1, 2, 0, 2, 3 };
        for (int k = 0; k < 6; k++) indices[f * 6 + k] = (uint16_t)(f * 4 + quad[k]);
    }
}
//@end

//@ sphere
/* A sphere of radius 1: (slices + 1) x (stacks + 1) vertices, the normal is the position itself. */
static int make_sphere(r3_vertex *v, uint16_t *indices, int slices, int stacks)
{
    int t = 0, row = slices + 1;
    for (int j = 0; j <= stacks; j++)
        for (int i = 0; i <= slices; i++) {
            float phi = PI * j / stacks, theta = 2.0f * PI * i / slices; /* phi 0 = top */
            r3_vec3 p = r3_vec3_make(sinf(phi) * cosf(theta), cosf(phi), -sinf(phi) * sinf(theta));
            r3_vertex vertex = { p, p, 4.0f * i / slices, 2.0f * j / stacks, 0.0f, 0.0f };
            v[j * row + i] = vertex;
        }
    for (int j = 0; j < stacks; j++)
        for (int i = 0; i < slices; i++) {
            uint16_t a = (uint16_t)(j * row + i), b = (uint16_t)(a + 1), c = (uint16_t)(a + row), d = (uint16_t)(c + 1);
            indices[t++] = a; indices[t++] = c; indices[t++] = b;
            indices[t++] = b; indices[t++] = c; indices[t++] = d;
        }
    return t / 3;
}
//@end

/* shared geometry and textures */
static uint16_t checker_texels[R3_MIP_TEXELS(6, 6)], tile_texels[R3_MIP_TEXELS(6, 6)], warm_texels[R3_MIP_TEXELS(5, 5)];
static r3_texture checker, tiles, warm;
static r3_vertex floor_v[33 * 33], box_v[24], sphere_v[25 * 17];
static uint16_t floor_i[32 * 32 * 6], box_i[36], sphere_i[24 * 16 * 6];
static int32_t box_adjacency[36];
static r3_mesh floor_mesh, box_mesh, sphere_mesh;

static void build_shared(void)
{
    make_checker(&checker, checker_texels, 6, 8, r3_rgb565(235, 235, 235), r3_rgb565(70, 120, 200));
    make_checker(&tiles, tile_texels, 6, 16, r3_rgb565(200, 196, 184), r3_rgb565(120, 112, 100));
    make_checker(&warm, warm_texels, 5, 8, r3_rgb565(240, 170, 90), r3_rgb565(200, 90, 60));

    //@ meshes
    r3_mesh ground = { 0 };
    ground.vertices = floor_v;
    ground.indices = floor_i;
    ground.vertex_count = 33 * 33;
    ground.triangle_count = make_grid(floor_v, floor_i, 32, 16.0f, 8.0f);
    ground.texture = &tiles;
    r3_mesh_build_bounds(&ground); /* lets the renderer skip it whole when it is out of view */

    r3_mesh box = { 0 };
    make_box(box_v, box_i);
    box.vertices = box_v;
    box.indices = box_i;
    box.vertex_count = 24;
    box.triangle_count = 12;
    box.texture = &warm;
    r3_mesh_build_adjacency(&box, box_adjacency); /* needed for its shadow volume */
    r3_mesh_build_bounds(&box);
    //@end
    floor_mesh = ground;
    box_mesh = box;

    sphere_mesh.vertices = sphere_v;
    sphere_mesh.indices = sphere_i;
    sphere_mesh.vertex_count = 25 * 17;
    sphere_mesh.triangle_count = make_sphere(sphere_v, sphere_i, 24, 16);
    sphere_mesh.texture = &checker;
    r3_mesh_build_bounds(&sphere_mesh);
}

/* ---- 1. the first triangle ---------------------------------------------------------------------------- */

static void figure_triangle(void)
{
    //@ first_triangle
    r3_context ctx;
    r3_init(&ctx, W, H, color, depth, stencil, scratch, MAX_VERTICES);

    /* the camera at (0, 0, 3), looking at the origin, 60 degrees from top to bottom of the picture */
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0, 0, 3), r3_vec3_make(0, 0, 0), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 60.0f * PI / 180.0f, 0.1f);
    ctx.ambient = r3_vec3_make(1, 1, 1); /* full light from everywhere: the texture as it is */

    static const r3_vertex corners[3] = {
        /* position          normal       u     v */
        { { -1.2f, -1, 0 }, { 0, 0, 1 }, 0.0f, 1.0f },
        { {  1.2f, -1, 0 }, { 0, 0, 1 }, 1.0f, 1.0f },
        { {  0.0f,  1, 0 }, { 0, 0, 1 }, 0.5f, 0.0f },
    };
    static const uint16_t indices[3] = { 0, 1, 2 }; /* counter-clockwise seen from the front */
    r3_mesh triangle = { 0 };
    triangle.vertices = corners;
    triangle.indices = indices;
    triangle.vertex_count = 3;
    triangle.triangle_count = 1;
    triangle.texture = &checker;

    r3_clear(&ctx, r3_rgb565(20, 24, 34));
    r3_mat4 model = r3_mat4_identity();
    r3_draw_mesh(&ctx, &triangle, &model);
    /* color[] now holds the picture */
    //@end
    save("triangle", color, W, H);
}

/* ---- 2. a lit scene ------------------------------------------------------------------------------------- */

//@ camera_and_lights
static void set_up_scene(r3_context *ctx, int lights)
{
    r3_init(ctx, W, H, color, depth, stencil, scratch, MAX_VERTICES);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(3.2f, 2.6f, 4.6f), r3_vec3_make(0, 0.4f, 0),
                                   r3_vec3_make(0, 1, 0));
    r3_set_camera(ctx, &view, 50.0f * PI / 180.0f, 0.1f);
    ctx->ambient = r3_vec3_make(0.22f, 0.24f, 0.30f);

    if (lights & 1) { /* the sun: a direction, the same everywhere */
        r3_light *sun = &ctx->lights[ctx->light_count++];
        sun->type = R3_LIGHT_DIRECTIONAL;
        sun->direction = r3_vec3_normalize(r3_vec3_make(-0.5f, -1.0f, -0.3f)); /* where the light goes */
        sun->color = r3_vec3_make(0.75f, 0.70f, 0.60f);
    }
    if (lights & 2) { /* a lamp: a position and a range, fading with distance */
        r3_light *lamp = &ctx->lights[ctx->light_count++];
        lamp->type = R3_LIGHT_POINT;
        lamp->position = r3_vec3_make(-1.6f, 1.4f, 1.2f);
        lamp->color = r3_vec3_make(1.4f, 0.8f, 0.35f);
        lamp->range = 5.0f;
    }
}
//@end

//@ draw_scene
static void draw_scene(r3_context *ctx)
{
    r3_mat4 identity = r3_mat4_identity();
    r3_mat4 box_at = r3_mat4_translation(0.9f, 0.5f, -0.4f);
    r3_mat4 turn = r3_mat4_rotation_y(0.6f);
    r3_mat4 box_matrix = r3_mat4_multiply(&box_at, &turn);        /* turn first, then move */
    r3_mat4 sphere_matrix = r3_mat4_translation(-0.8f, 0.7f, 0.3f);
    r3_mat4 sphere_size = r3_mat4_scale(0.7f, 0.7f, 0.7f);
    sphere_matrix = r3_mat4_multiply(&sphere_matrix, &sphere_size);   /* scale first, then move */

    r3_clear(ctx, r3_rgb565(18, 22, 32));
    r3_draw_mesh(ctx, &floor_mesh, &identity);
    r3_draw_mesh(ctx, &box_mesh, &box_matrix);
    r3_draw_mesh(ctx, &sphere_mesh, &sphere_matrix);
}
//@end

static void figure_scene(void)
{
    r3_context ctx;
    set_up_scene(&ctx, 1 | 2);
    draw_scene(&ctx);
    save("scene", color, W, H);

    set_up_scene(&ctx, 0);
    draw_scene(&ctx);
    save("light_ambient", color, W, H);
    set_up_scene(&ctx, 1);
    draw_scene(&ctx);
    save("light_sun", color, W, H);
    set_up_scene(&ctx, 2);
    draw_scene(&ctx);
    save("light_lamp", color, W, H);
}

/* ---- 3. shadows -------------------------------------------------------------------------------------------- */

static void figure_shadows(void)
{
    r3_context ctx;
    set_up_scene(&ctx, 1);
    ctx.lights[0].direction = r3_vec3_normalize(r3_vec3_make(-0.9f, -1.0f, 0.6f)); /* the shadow falls front left */
    //@ shadows
    /* 1. everything opaque, so the depth buffer is complete */
    r3_mat4 identity = r3_mat4_identity();
    r3_mat4 box_matrix = r3_mat4_translation(0.0f, 0.5f, 0.0f);
    r3_clear(&ctx, r3_rgb565(18, 22, 32));
    r3_draw_mesh(&ctx, &floor_mesh, &identity);
    r3_draw_mesh(&ctx, &box_mesh, &box_matrix);

    /* 2. the shadow volume of every caster, away from the light, long enough to reach the ground */
    r3_draw_shadow_volume(&ctx, &box_mesh, &box_matrix, &ctx.lights[0], 20.0f);

    /* 3. darken what the volumes cover (and clear the stencil) */
    ctx.shadow_brightness = 110; /* 0 = black, 256 = no shadow */
    r3_apply_shadows(&ctx);
    //@end
    save("shadows", color, W, H);
}

/* ---- 4. transparency ------------------------------------------------------------------------------------- */

static uint16_t grate_texels[R3_MIP_TEXELS(5, 5)];
static uint8_t grate_alpha[R3_MIP_TEXELS(5, 5)];

static void figure_blending(void)
{
    r3_context ctx;
    set_up_scene(&ctx, 1);
    r3_mat4 near_view = r3_mat4_look_at(r3_vec3_make(0.4f, 1.3f, 3.0f), r3_vec3_make(0, 0.7f, 0), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &near_view, 0.9f, 0.1f);
    ctx.ambient = r3_vec3_make(0.5f, 0.5f, 0.55f);
    r3_mat4 identity = r3_mat4_identity();
    r3_clear(&ctx, r3_rgb565(18, 22, 32));
    r3_draw_mesh(&ctx, &floor_mesh, &identity);

    //@ grate_texture
    /* a grate: solid bars, holes with alpha 0 */
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            int bar = (x % 8) < 2 || (y % 8) < 2;
            grate_texels[y * 32 + x] = r3_rgb565(150, 160, 170);
            grate_alpha[y * 32 + x] = bar ? 255 : 0;
        }
    r3_texture grate;
    r3_texture_build_mips(&grate, grate_texels, grate_alpha, 5, 5, 128); /* 128: the cut it is drawn with */
    //@end

    //@ blend_modes
    r3_mesh pane = box_mesh;          /* three thin boxes, the same geometry drawn three ways */
    r3_mat4 thin = r3_mat4_scale(1.0f, 1.5f, 0.05f);
    pane.texture = &grate;
    pane.alpha_cut = 128;             /* 1. alpha cut: texels below 128 are holes; still opaque */
    r3_mat4 left = r3_mat4_translation(-1.4f, 0.75f, 0.0f);
    left = r3_mat4_multiply(&left, &thin);
    r3_draw_mesh(&ctx, &pane, &left);

    /* translucent ones after everything opaque, from far to near */
    pane.texture = &checker;
    pane.alpha_cut = 0;
    pane.blend = R3_BLEND_ALPHA;      /* 2. glass: colour * a + pixel * (1 - a) */
    pane.transparency = 140;          /* 0 = the texture's own alpha, 255 = invisible */
    r3_mat4 middle = r3_mat4_translation(0.0f, 0.75f, 0.0f);
    middle = r3_mat4_multiply(&middle, &thin);
    r3_draw_mesh(&ctx, &pane, &middle);

    pane.texture = &warm;
    pane.blend = R3_BLEND_ADD;        /* 3. glow: pixel + colour * a, saturating */
    pane.transparency = 60;
    r3_mat4 right = r3_mat4_translation(1.4f, 0.75f, 0.0f);
    right = r3_mat4_multiply(&right, &thin);
    r3_draw_mesh(&ctx, &pane, &right);
    //@end
    save("blending", color, W, H);
}

/* ---- 5. lightmap -------------------------------------------------------------------------------------- */

static uint16_t lightmap_texels[32 * 32];

static void figure_lightmap(void)
{
    //@ lightmap
    /* a baked light: a warm pool in the middle of the floor, fading to nothing at the edges */
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            float dx = (x - 15.5f) / 16.0f, dy = (y - 15.5f) / 16.0f;
            float light = 1.0f - sqrtf(dx * dx + dy * dy) * 1.6f;
            if (light < 0.0f) light = 0.0f;
            lightmap_texels[y * 32 + x] = r3_rgb565((int)(250 * light), (int)(190 * light), (int)(110 * light));
        }
    r3_texture lightmap = { lightmap_texels, 5, 5, NULL, 0 }; /* 2^5 x 2^5, no alpha, no mipmaps */

    r3_mesh lit_floor = floor_mesh;
    lit_floor.lightmap = &lightmap; /* read with lightmap_u, lightmap_v; added to the vertex light */
    //@end
    r3_context ctx;
    set_up_scene(&ctx, 0);
    ctx.ambient = r3_vec3_make(0.15f, 0.16f, 0.22f);
    r3_mat4 identity = r3_mat4_identity();
    r3_clear(&ctx, r3_rgb565(10, 12, 18));
    r3_draw_mesh(&ctx, &lit_floor, &identity);
    save("lightmap", color, W, H);
}

/* ---- 6. mipmaps ---------------------------------------------------------------------------------------- */

static void figure_mipmaps(void)
{
    static r3_vertex v[17 * 17];
    static uint16_t idx[16 * 16 * 6];
    r3_mesh far_floor = { 0 };
    far_floor.vertices = v;
    far_floor.indices = idx;
    far_floor.vertex_count = 17 * 17;
    far_floor.triangle_count = make_grid(v, idx, 16, 80.0f, 60.0f);
    for (int pass = 0; pass < 2; pass++) {
        //@ mipmaps
        r3_texture flat = checker;  /* the same texels ... */
        flat.mip_levels = 0;        /* ... but only the base level: far away it shimmers */
        far_floor.texture = pass ? &checker : &flat; /* checker: made by r3_texture_build_mips */
        //@end
        r3_context ctx;
        r3_init(&ctx, W, H, color, depth, stencil, scratch, MAX_VERTICES);
        r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0, 1.2f, 30.0f), r3_vec3_make(0, 0.4f, 0), r3_vec3_make(0, 1, 0));
        r3_set_camera(&ctx, &view, 1.0f, 0.1f);
        ctx.ambient = r3_vec3_make(1, 1, 1);
        r3_mat4 identity = r3_mat4_identity();
        r3_clear(&ctx, r3_rgb565(150, 170, 200));
        r3_draw_mesh(&ctx, &far_floor, &identity);
        save(pass ? "mip_on" : "mip_off", color, W, H);
    }
}

/* ---- 7. normal maps -------------------------------------------------------------------------------------- */

static uint8_t brick_height[64 * 64];
static int8_t brick_xyz[R3_MIP_TEXELS(6, 6) * 3];
static uint16_t brick_texels[R3_MIP_TEXELS(6, 6)];
static float wall_tangents[33 * 33 * 4];

static void figure_normal_map(void)
{
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int row = y / 16, shifted = (x + (row & 1) * 16) % 32;
            int mortar = (y % 16) < 2 || shifted < 2;
            brick_height[y * 64 + x] = (uint8_t)(mortar ? 40 : 200 + ((x * 7 + y * 13) % 23));
            brick_texels[y * 64 + x] = mortar ? r3_rgb565(170, 165, 155) : r3_rgb565(170, 80, 60);
        }
    r3_texture bricks;
    r3_texture_build_mips(&bricks, brick_texels, NULL, 6, 6, 0);

    static r3_vertex wall_v[33 * 33];
    static uint16_t wall_i[32 * 32 * 6];
    r3_mesh wall = { 0 };
    wall.vertices = wall_v;
    wall.indices = wall_i;
    wall.vertex_count = 33 * 33;
    wall.triangle_count = make_grid(wall_v, wall_i, 32, 4.0f, 2.0f);
    wall.texture = &bricks;

    //@ normal_map
    r3_normal_map bumps;
    r3_normal_map_from_height(&bumps, brick_xyz, brick_height, 6, 6, 3.0f); /* brighter = higher */
    r3_normal_map_build_mips(&bumps, brick_xyz);
    r3_mesh_build_tangents(&wall, wall_tangents); /* 4 floats per vertex, from the UVs */
    wall.normal_map = &bumps;
    wall.tangents = wall_tangents;
    //@end

    r3_mat4 stand_up = r3_mat4_rotation_x(PI / 2.0f); /* the grid faces +Y; turned to face the camera (+Z) */
    for (int pass = 0; pass < 2; pass++) {
        r3_context ctx;
        r3_init(&ctx, W, H, color, depth, stencil, scratch, MAX_VERTICES);
        r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0, 0, 3.2f), r3_vec3_make(0, 0, 0), r3_vec3_make(0, 1, 0));
        r3_set_camera(&ctx, &view, 1.0f, 0.1f);
        ctx.ambient = r3_vec3_make(0.12f, 0.12f, 0.15f);
        r3_light *lamp = &ctx.lights[ctx.light_count++];
        lamp->type = R3_LIGHT_POINT;
        lamp->position = r3_vec3_make(-2.2f, 1.0f, 0.6f); /* low and to the side: the bumps throw light */
        lamp->color = r3_vec3_make(1.8f, 1.6f, 1.3f);
        lamp->range = 6.0f;
        r3_mesh drawn = wall;
        if (!pass) drawn.normal_map = NULL;
        r3_clear(&ctx, r3_rgb565(10, 10, 14));
        r3_draw_mesh(&ctx, &drawn, &stand_up);
        save(pass ? "normal_on" : "normal_off", color, W, H);
    }
}

/* ---- 8. fog and the far plane ---------------------------------------------------------------------------- */

static void draw_box_field(r3_context *ctx)
{
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(ctx, &floor_mesh, &identity);
    for (int z = 0; z < 8; z++)
        for (int x = -1; x <= 1; x++) {
            r3_mat4 at = r3_mat4_translation(x * 2.5f, 0.5f, 4.0f - z * 2.6f);
            r3_draw_mesh(ctx, &box_mesh, &at);
        }
}

static void figure_fog_and_far(void)
{
    r3_mesh big_floor = floor_mesh;
    static r3_vertex v[33 * 33];
    memcpy(v, floor_v, sizeof v);
    for (int i = 0; i < 33 * 33; i++) { v[i].position.x *= 3.0f; v[i].position.z *= 3.0f; v[i].u *= 3; v[i].v *= 3; }
    big_floor.vertices = v;
    r3_mesh_build_bounds(&big_floor);
    r3_mesh saved = floor_mesh;
    floor_mesh = big_floor;
    for (int pass = 0; pass < 3; pass++) {
        r3_context ctx;
        set_up_scene(&ctx, 1);
        r3_mat4 view = r3_mat4_look_at(r3_vec3_make(1.0f, 4.5f, 8.0f), r3_vec3_make(0, 0.0f, -6.0f), r3_vec3_make(0, 1, 0));
        r3_set_camera(&ctx, &view, 0.9f, 0.1f);
        uint16_t sky = r3_rgb565(18, 22, 32);
        if (pass == 1) {
            //@ fog
            uint16_t haze = r3_rgb565(120, 130, 150);
            r3_set_fog(&ctx, haze, 4.0f, 18.0f); /* from 4 units on it thickens, from 18 on it is all fog */
            r3_clear(&ctx, haze);                /* the background is the fog colour too */
            //@end
        } else if (pass == 2) {
            //@ far_plane
            r3_set_far_plane(&ctx, 12.0f); /* nothing further than 12 units is drawn; 0 turns it off */
            r3_clear(&ctx, sky);
            //@end
        } else {
            r3_clear(&ctx, sky);
        }
        draw_box_field(&ctx);
        save(pass == 0 ? "far_none" : pass == 1 ? "fog" : "far_plane", color, W, H);
    }
    floor_mesh = saved;
}

/* ---- 9. particles ---------------------------------------------------------------------------------------- */

static uint16_t disc_texels[32 * 32];
static uint8_t disc_alpha[32 * 32];
static r3_particle fire_particles[400], smoke_particles[300];
static r3_sprite fire_sprites[400], smoke_sprites[300];

static void figure_particles(void)
{
    //@ particles
    r3_texture disc;
    r3_particle_disc(&disc, disc_texels, disc_alpha, 5, 0.0f); /* a soft white dot, 32 x 32 */

    r3_emitter_desc fire_desc = { 0 };
    fire_desc.rate = 160;                                  /* particles per second */
    fire_desc.position = r3_vec3_make(0, 0.1f, 0);
    fire_desc.position_spread = r3_vec3_make(0.25f, 0, 0.25f);
    fire_desc.direction = r3_vec3_make(0, 1, 0);
    fire_desc.spread = 0.35f;                              /* cone half angle, radians */
    fire_desc.speed_min = 0.8f;  fire_desc.speed_max = 1.6f;
    fire_desc.life_min = 0.5f;   fire_desc.life_max = 1.0f;
    fire_desc.size_start = 0.5f; fire_desc.size_end = 0.1f;
    fire_desc.color_start = r3_vec3_make(1, 0.85f, 0.35f);
    fire_desc.color_end = r3_vec3_make(1, 0.2f, 0);
    fire_desc.alpha_start = 1;   fire_desc.alpha_end = 0;
    fire_desc.texture = &disc;
    fire_desc.blend = R3_BLEND_ADD;                        /* fire adds light */

    r3_emitter_desc smoke_desc = fire_desc;
    smoke_desc.rate = 40;
    smoke_desc.position.y = 1.0f;
    smoke_desc.speed_min = 0.4f; smoke_desc.speed_max = 0.7f;
    smoke_desc.life_min = 2.0f;  smoke_desc.life_max = 3.0f;
    smoke_desc.size_start = 0.3f; smoke_desc.size_end = 1.4f;
    smoke_desc.color_start = smoke_desc.color_end = r3_vec3_make(0.35f, 0.35f, 0.38f);
    smoke_desc.alpha_start = 0.6f; smoke_desc.alpha_end = 0;
    smoke_desc.blend = R3_BLEND_ALPHA;                     /* smoke covers; sorted far to near */

    r3_emitter fire, smoke;
    r3_emitter_init(&fire, &fire_desc, fire_particles, fire_sprites, 400, 1234);
    r3_emitter_init(&smoke, &smoke_desc, smoke_particles, smoke_sprites, 300, 99);
    for (int frame = 0; frame < 150; frame++) { /* two and a half seconds at 60 frames a second */
        r3_emitter_update(&fire, 1.0f / 60.0f);
        r3_emitter_update(&smoke, 1.0f / 60.0f);
    }
    //@end
    r3_context ctx;
    set_up_scene(&ctx, 0);
    ctx.ambient = r3_vec3_make(0.25f, 0.22f, 0.22f);
    r3_light *glow = &ctx.lights[ctx.light_count++];
    glow->type = R3_LIGHT_POINT;
    glow->position = r3_vec3_make(0, 0.5f, 0);
    glow->color = r3_vec3_make(1.6f, 0.8f, 0.3f);
    glow->range = 4.0f;
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0, 1.3f, 4.0f), r3_vec3_make(0, 0.9f, 0), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 0.9f, 0.1f);
    r3_mat4 identity = r3_mat4_identity();
    r3_clear(&ctx, r3_rgb565(8, 8, 12));
    r3_draw_mesh(&ctx, &floor_mesh, &identity);
    //@ particles_draw
    /* after everything opaque: */
    r3_emitter_draw(&ctx, &smoke);
    r3_emitter_draw(&ctx, &fire);
    //@end
    save("particles", color, W, H);
}

/* ---- 10. lines and wireframes -------------------------------------------------------------------------- */

static int32_t sphere_adjacency[24 * 16 * 3];

static void figure_lines(void)
{
    r3_context ctx;
    set_up_scene(&ctx, 1);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(2.2f, 1.6f, 3.2f), r3_vec3_make(0, 0.2f, 0), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 0.9f, 0.1f);
    r3_mesh ball = sphere_mesh;
    r3_mesh_build_adjacency(&ball, sphere_adjacency);
    r3_clear(&ctx, r3_rgb565(18, 22, 32));
    //@ lines
    r3_mat4 ball_matrix = r3_mat4_identity();
    r3_draw_mesh(&ctx, &ball, &ball_matrix);

    r3_line_style edges = { 0 };            /* zero: opaque, depth tested, writes depth */
    edges.color = r3_rgb565(90, 255, 160);
    r3_draw_mesh_wireframe(&ctx, &ball, &ball_matrix, &edges); /* stays on its own surface */

    r3_vec3 axes[6] = { { 0, 0, 0 }, { 1.8f, 0, 0 }, { 0, 0, 0 }, { 0, 1.8f, 0 }, { 0, 0, 0 }, { 0, 0, 1.8f } };
    r3_line_style gizmo = { 0 };
    gizmo.always_visible = 1;               /* through everything; writes no depth */
    for (int i = 0; i < 3; i++) {
        gizmo.color = i == 0 ? r3_rgb565(255, 80, 80) : i == 1 ? r3_rgb565(80, 255, 80) : r3_rgb565(90, 140, 255);
        r3_draw_lines(&ctx, &axes[i * 2], 1, &gizmo); /* two points per line, world space */
    }
    r3_draw_line_2d(&ctx, 8, 8, W - 9, 8, r3_rgb565(255, 255, 255), 160);    /* pixels, no depth */
    r3_draw_line_2d(&ctx, 8, H - 9, W - 9, H - 9, r3_rgb565(255, 255, 255), 160);
    //@end
    save("lines", color, W, H);
}

/* ---- 11. an OBJ model -------------------------------------------------------------------------------------- */

static char *read_file(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *data = (char *)malloc((size_t)length + 1);
    if (data && fread(data, 1, (size_t)length, file) != (size_t)length) { free(data); data = NULL; }
    fclose(file);
    if (data) *size = (size_t)length;
    return data;
}

//@ resolver
static const r3_texture *resolve(void *user, r3_material *material)
{
    (void)user;
    printf("material %s, texture file %s\n", material->name,
           material->texture_file ? material->texture_file : "(none)");
    return &checker; /* a real program finds material->texture_file among its textures */
}
//@end

static void figure_obj(void)
{
    char path[512];
    snprintf(path, sizeof path, "%s/tests/assets/suzanne.obj", root_folder);
    size_t size = 0;
    char *text = read_file(path, &size);
    if (!text) { printf("cannot read %s\n", path); return; }
    r3_context ctx;
    set_up_scene(&ctx, 1 | 2);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0.8f, 0.6f, 3.0f), r3_vec3_make(0, 0.05f, 0), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 0.8f, 0.1f);
    ctx.lights[1].position = r3_vec3_make(-1.5f, 1.0f, 1.5f);
    r3_clear(&ctx, r3_rgb565(18, 22, 32));
    //@ load_obj
    r3_load_params params = { 0 };
    params.resolve_texture = resolve; /* called once per material */
    r3_model model;
    if (!r3_load_obj(&model, text, size, NULL, 0, &params)) {   /* text: the file's bytes; no MTL */
        printf("cannot load: %s\n", params.error);
        return;
    }
    r3_mat4 turn = r3_mat4_rotation_y(-0.35f);
    for (int i = 0; i < model.mesh_count; i++) r3_draw_mesh(&ctx, &model.meshes[i], &turn);
    r3_model_free(&model);
    //@end
    free(text);
    save("obj", color, W, H);
}

/* ---- 12. UI ----------------------------------------------------------------------------------------------------- */

static void figure_ui(void)
{
    r3_context ctx;
    set_up_scene(&ctx, 1 | 2);
    static int shadows = 1, fog = 0;
    static float volume = 0.65f;
    //@ ui
    r3_ui ui;
    r3_ui_init(&ui, &ctx, 1);              /* scale 1: 6 x 8 pixels per character */
    r3_ui_input input = { 0 };
    input.mouse_x = 60; input.mouse_y = 40; /* from the platform: the mouse over "Resume" */

    for (int frame = 0; frame < 2; frame++) {  /* every frame: */
        draw_scene(&ctx);
        r3_ui_begin(&ui, &input);
        r3_ui_panel_begin(&ui, "Options", 12, 12, 130, 0);   /* height 0: fits what it held last frame */
        if (r3_ui_button(&ui, "Resume")) printf("resume\n");
        r3_ui_checkbox(&ui, "Shadows", &shadows);
        r3_ui_checkbox(&ui, "Fog", &fog);
        r3_ui_slider(&ui, "Volume", &volume, 0.0f, 1.0f);
        r3_ui_separator(&ui);
        r3_ui_label(&ui, "Loading %d%%", 70);
        r3_ui_progress(&ui, 0.7f);
        r3_ui_panel_end(&ui);
        r3_ui_text(&ui, W - 60, 6, r3_rgb565(255, 230, 90), "%d fps", 60);
        r3_ui_end(&ui);
    }
    //@end
    save("ui", color, W, H);
}

/* ---- 13. bands -------------------------------------------------------------------------------------------- */

static r3_clip_vertex band_scratch[4][MAX_VERTICES];

static void figure_bands(void)
{
    r3_context ctx;
    set_up_scene(&ctx, 1 | 2);
    //@ bands
    enum { BANDS = 4 };
    for (int i = 0; i < BANDS; i++) {     /* on thread i; here one after the other */
        r3_context band = ctx;              /* same buffers, camera, lights and fog */
        band.scratch = band_scratch[i];     /* but a scratch of its own */
        r3_set_band(&band, H * i / BANDS, H * (i + 1) / BANDS);
        draw_scene(&band);                  /* clears and draws only rows of its band */
    }
    //@end
    r3_ui ui;
    r3_ui_init(&ui, &ctx, 1);
    r3_ui_input none = { 0 };
    none.mouse_x = none.mouse_y = -1;
    r3_ui_begin(&ui, &none);
    for (int i = 0; i < 4; i++) {
        int y = H * i / 4;
        if (i) r3_draw_line_2d(&ctx, 0, y, W - 1, y, r3_rgb565(255, 220, 80), 255);
        r3_fill_rect(&ctx, 1, y + 1, 6 * 20 + 6, 8 + 4, r3_rgb565(10, 12, 20), 200);
        r3_ui_text(&ui, 4, y + 3, r3_rgb565(255, 220, 80), "band %d: rows %d-%d", i, y, H * (i + 1) / 4 - 1);
    }
    r3_ui_end(&ui);
    save("bands", color, W, H);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: manual_figures <output folder> <repository root>\n");
        return 2;
    }
    out_folder = argv[1];
    root_folder = argv[2];
    build_shared();
    figure_triangle();
    figure_scene();
    figure_shadows();
    figure_blending();
    figure_lightmap();
    figure_mipmaps();
    figure_normal_map();
    figure_fog_and_far();
    figure_particles();
    figure_lines();
    figure_obj();
    figure_ui();
    figure_bands();
    printf("r3_clip_vertex: %d bytes\n", (int)sizeof(r3_clip_vertex));
    printf("figures written to %s\n", out_folder);
    return 0;
}
