/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for r3_set_band, the way to draw one frame on several threads: a scene with everything the renderer does
 * (normal maps, mipmaps, fog, alpha cut, glass, additive meshes, stencil shadows, sprites, particles, a translucent
 * rectangle) drawn whole and drawn band by band, each band through a context of its own, must give the same bytes
 * in the colour and depth buffers. The bands are drawn one after another here, which is what threads do too: each
 * band touches only its own rows.
 *
 *   test_bands <output folder>
 *
 * The output folder receives the scene (bands.bmp).
 */
#include "r3d.h"
#include "r3d_particles.h"
#include "test_util.h"

#define W 96
#define H 64
#define GRID 8
#define GRID_VERTICES ((GRID + 1) * (GRID + 1))

static uint16_t color[W * H], depth[W * H];
static uint8_t stencil[W * H];
static r3_clip_vertex scratch_a[GRID_VERTICES * 2], scratch_b[GRID_VERTICES * 2];

static uint16_t floor_texels[R3_MIP_TEXELS(5, 5)], grate_texels[R3_MIP_TEXELS(4, 4)], white_texels[4];
static uint8_t floor_height[32 * 32], grate_alpha[R3_MIP_TEXELS(4, 4)], glass_alpha[4] = { 140, 140, 140, 140 };
static int8_t floor_xyz[R3_MIP_TEXELS(5, 5) * 3];
static uint16_t disc_texels[R3_MIP_TEXELS(4, 4)];
static uint8_t disc_alpha[R3_MIP_TEXELS(4, 4)];
static r3_texture floor_texture, grate_texture, glass_texture, white_texture, disc;
static r3_normal_map floor_normals;

static r3_vertex floor_vertices[GRID_VERTICES];
static uint16_t floor_indices[GRID * GRID * 6];
static float floor_tangents[GRID_VERTICES * 4];
static r3_vertex cube_vertices[24];
static uint16_t cube_indices[36];
static int32_t cube_adjacency[36];
static r3_vertex quad_vertices[4];
static const uint16_t quad_indices[6] = { 0, 1, 2, 0, 2, 3 };

static r3_particle particles[120];
static r3_sprite particle_sprites[120];
static r3_emitter smoke;

static void build(void)
{
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            int line = x % 8 == 0 || y % 8 == 0;
            floor_texels[y * 32 + x] = line ? r3_rgb565(60, 60, 60) : r3_rgb565(170 + (x * 3 & 31), 150, 120);
            floor_height[y * 32 + x] = (uint8_t)(line ? 0 : 200);
        }
    r3_texture_build_mips(&floor_texture, floor_texels, NULL, 5, 5, 0);
    r3_normal_map_from_height(&floor_normals, floor_xyz, floor_height, 5, 5, 2.0f);
    r3_normal_map_build_mips(&floor_normals, floor_xyz);
    for (int i = 0; i < 16 * 16; i++) {
        grate_texels[i] = r3_rgb565(90, 100, 120);
        grate_alpha[i] = (uint8_t)((i % 16) % 4 == 0 || (i / 16) % 4 == 0 ? 255 : 0);
    }
    r3_texture_build_mips(&grate_texture, grate_texels, grate_alpha, 4, 4, 128);
    for (int i = 0; i < 4; i++) white_texels[i] = 0xFFFF;
    white_texture.texels = white_texels;
    white_texture.width_bits = white_texture.height_bits = 1;
    glass_texture = white_texture;
    glass_texture.alpha = glass_alpha;
    r3_particle_disc(&disc, disc_texels, disc_alpha, 4, 0.2f);
    r3_texture_build_mips(&disc, disc_texels, disc_alpha, 4, 4, 0);

    for (int z = 0; z <= GRID; z++)
        for (int x = 0; x <= GRID; x++) {
            r3_vertex *v = &floor_vertices[z * (GRID + 1) + x];
            v->position = r3_vec3_make(-6.0f + 12.0f * x / GRID, -1.0f, -1.0f - 14.0f * z / GRID);
            v->normal = r3_vec3_make(0, 1, 0);
            v->u = 3.0f * x / GRID;
            v->v = 3.5f * z / GRID;
        }
    uint16_t *out = floor_indices;
    for (int z = 0; z < GRID; z++)
        for (int x = 0; x < GRID; x++) {
            uint16_t i0 = (uint16_t)(z * (GRID + 1) + x), i1 = i0 + 1, i3 = (uint16_t)(i0 + GRID + 1), i2 = i3 + 1;
            *out++ = i0; *out++ = i1; *out++ = i2;
            *out++ = i0; *out++ = i2; *out++ = i3;
        }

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
            v->position = r3_vec3_make((n.x + t.x * cu + b.x * cv) * 0.5f, (n.y + t.y * cu + b.y * cv) * 0.5f,
                                       (n.z + t.z * cu + b.z * cv) * 0.5f);
            v->normal = n;
            v->u = (cu + 1.0f) * 0.5f;
            v->v = (cv + 1.0f) * 0.5f;
        }
        uint16_t base = (uint16_t)(f * 4);
        uint16_t *o = &cube_indices[f * 6];
        o[0] = base; o[1] = base + 1; o[2] = base + 2;
        o[3] = base; o[4] = base + 2; o[5] = base + 3;
    }
    float quad[4][4] = { { -1, -1, 0, 1 }, { 1, -1, 1, 1 }, { 1, 1, 1, 0 }, { -1, 1, 0, 0 } };
    for (int k = 0; k < 4; k++) {
        quad_vertices[k].position = r3_vec3_make(quad[k][0], quad[k][1], 0.0f);
        quad_vertices[k].normal = r3_vec3_make(0, 0, 1);
        quad_vertices[k].u = quad[k][2];
        quad_vertices[k].v = quad[k][3];
    }

    r3_emitter_desc d;
    memset(&d, 0, sizeof d);
    d.rate = 60.0f;
    d.position = r3_vec3_make(1.5f, -0.8f, -6.0f);
    d.position_spread = r3_vec3_make(0.3f, 0.0f, 0.3f);
    d.direction = r3_vec3_make(0, 1, 0);
    d.spread = 0.4f; d.speed_min = 0.6f; d.speed_max = 1.2f;
    d.life_min = 1.0f; d.life_max = 2.0f;
    d.size_start = 0.5f; d.size_end = 1.4f;
    d.color_start = r3_vec3_make(0.5f, 0.5f, 0.55f); d.color_end = r3_vec3_make(0.8f, 0.8f, 0.85f);
    d.alpha_start = 0.6f; d.alpha_end = 0.0f;
    d.texture = &disc; d.blend = R3_BLEND_ALPHA;
    r3_emitter_init(&smoke, &d, particles, particle_sprites, 120, 7);
    for (int i = 0; i < 90; i++) r3_emitter_update(&smoke, 1.0f / 30.0f);
}

static r3_mesh mesh_of(r3_vertex *v, const uint16_t *indices, int vertex_count, int triangle_count,
                       const r3_texture *texture, r3_blend blend)
{
    r3_mesh m;
    memset(&m, 0, sizeof m);
    m.vertices = v;
    m.indices = indices;
    m.vertex_count = vertex_count;
    m.triangle_count = triangle_count;
    m.texture = texture;
    m.blend = blend;
    return m;
}

/* The whole frame through one context limited to rows begin .. end - 1. prepared: particles from
   r3_emitter_prepare (done by the caller) rather than r3_emitter_draw. */
static void draw_frame(r3_clip_vertex *scratch, int begin, int end, int prepared)
{
    r3_context ctx;
    r3_init(&ctx, W, H, color, depth, stencil, scratch, GRID_VERTICES * 2);
    r3_set_band(&ctx, begin, end);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0.5f, 1.5f, 2.0f), r3_vec3_make(0.0f, -0.5f, -6.0f), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 1.1f, 0.1f);
    ctx.ambient = r3_vec3_make(0.15f, 0.15f, 0.2f);
    r3_light *lamp = &ctx.lights[ctx.light_count++];
    lamp->type = R3_LIGHT_POINT;
    lamp->position = r3_vec3_make(-1.5f, 1.5f, -4.0f);
    lamp->color = r3_vec3_make(1.2f, 1.0f, 0.8f);
    lamp->range = 12.0f;
    r3_light *sun = &ctx.lights[ctx.light_count++];
    sun->type = R3_LIGHT_DIRECTIONAL;
    sun->direction = r3_vec3_normalize(r3_vec3_make(0.3f, -1.0f, -0.4f));
    sun->color = r3_vec3_make(0.2f, 0.25f, 0.35f);
    r3_set_fog(&ctx, r3_rgb565(40, 46, 60), 6.0f, 18.0f);
    r3_clear(&ctx, r3_rgb565(40, 46, 60));

    r3_mat4 identity = r3_mat4_identity();
    r3_mesh floor_mesh = mesh_of(floor_vertices, floor_indices, GRID_VERTICES, GRID * GRID * 2, &floor_texture,
                                 R3_BLEND_OPAQUE);
    floor_mesh.normal_map = &floor_normals;
    floor_mesh.tangents = floor_tangents;
    r3_draw_mesh(&ctx, &floor_mesh, &identity);

    r3_mesh cube = mesh_of(cube_vertices, cube_indices, 24, 12, &floor_texture, R3_BLEND_OPAQUE);
    cube.adjacency = cube_adjacency;
    r3_mat4 t = r3_mat4_translation(-1.0f, -0.3f, -5.0f), turn = r3_mat4_rotation_y(0.6f);
    r3_mat4 cube_matrix = r3_mat4_multiply(&t, &turn);
    r3_draw_mesh(&ctx, &cube, &cube_matrix);

    r3_mesh grate = mesh_of(quad_vertices, quad_indices, 4, 2, &grate_texture, R3_BLEND_OPAQUE);
    grate.alpha_cut = 128;
    r3_mat4 gt = r3_mat4_translation(2.0f, 0.0f, -7.0f), gs = r3_mat4_scale(1.5f, 1.0f, 1.0f);
    r3_mat4 grate_matrix = r3_mat4_multiply(&gt, &gs);
    r3_draw_mesh(&ctx, &grate, &grate_matrix);

    r3_draw_shadow_volume(&ctx, &cube, &cube_matrix, lamp, 30.0f);
    r3_apply_shadows(&ctx);

    if (prepared) r3_emitter_draw_prepared(&ctx, &smoke);
    else r3_emitter_draw(&ctx, &smoke);
    r3_sprite glows[3] = { { { -2.0f, 0.5f, -6.0f }, 1.5f, 255, 180, 80, 200 },
                           { { 0.0f, 1.0f, -9.0f }, 2.5f, 120, 200, 255, 160 },
                           { { 3.0f, -0.5f, -14.0f }, 3.0f, 255, 255, 255, 255 } };
    r3_draw_sprites(&ctx, glows, 3, &disc, R3_BLEND_ADD, 0);

    r3_mesh glass = mesh_of(quad_vertices, quad_indices, 4, 2, &glass_texture, R3_BLEND_ALPHA);
    r3_mat4 qt = r3_mat4_translation(-0.5f, 0.2f, -3.5f), qr = r3_mat4_rotation_y(-0.4f);
    r3_mat4 glass_matrix = r3_mat4_multiply(&qt, &qr);
    r3_draw_mesh(&ctx, &glass, &glass_matrix);
    r3_mesh beam = mesh_of(quad_vertices, quad_indices, 4, 2, &white_texture, R3_BLEND_ADD);
    beam.transparency = 180;
    r3_mat4 bt = r3_mat4_translation(1.0f, 0.5f, -4.5f), bs = r3_mat4_scale(0.3f, 2.0f, 1.0f);
    r3_mat4 beam_matrix = r3_mat4_multiply(&bt, &bs);
    r3_draw_mesh(&ctx, &beam, &beam_matrix);

    r3_fill_rect(&ctx, 4, 40, 50, 20, r3_rgb565(0, 0, 0), 120);
}

/* once per frame, before the bands: sorts the smoke far to near for the camera draw_frame uses */
static void prepare_particles(void)
{
    r3_context ctx;
    r3_init(&ctx, W, H, color, depth, stencil, scratch_a, GRID_VERTICES * 2);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0.5f, 1.5f, 2.0f), r3_vec3_make(0.0f, -0.5f, -6.0f), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 1.1f, 0.1f);
    r3_emitter_prepare(&ctx, &smoke);
}

static uint16_t whole_color[W * H], whole_depth[W * H];

static int compare(const char *what)
{
    int differing = 0;
    for (int i = 0; i < W * H; i++) differing += color[i] != whole_color[i] || depth[i] != whole_depth[i];
    CHECK(differing == 0, "%s: %d pixels differ from the whole frame", what, differing);
    return differing;
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    build();
    r3_mesh floor_mesh = mesh_of(floor_vertices, floor_indices, GRID_VERTICES, GRID * GRID * 2, NULL, R3_BLEND_OPAQUE);
    r3_mesh_build_tangents(&floor_mesh, floor_tangents);
    r3_mesh cube = mesh_of(cube_vertices, cube_indices, 24, 12, NULL, R3_BLEND_OPAQUE);
    r3_mesh_build_adjacency(&cube, cube_adjacency);

    /* the frame as one context draws it */
    draw_frame(scratch_a, 0, H, 0);
    memcpy(whole_color, color, sizeof color);
    memcpy(whole_depth, depth, sizeof depth);
    int spread = 0;
    for (int i = 1; i < W * H; i++) spread += color[i] != color[0];
    CHECK(spread > W * H / 3, "the scene fills the frame (%d pixels differ from the corner)", spread);

    /* bands of every odd size, in order and backwards, with two contexts taking turns; particles prepared once */
    static const int cuts[][6] = { { 0, 1, 8, 9, 37, H }, { 0, 13, 26, 39, 52, H }, { 0, 30, 31, 32, 33, H } };
    for (int c = 0; c < 3; c++) {
        memset(color, 0xAB, sizeof color);
        memset(depth, 0xCD, sizeof depth);
        memset(stencil, 0x5A, sizeof stencil);
        prepare_particles();
        for (int b = 4; b >= 0; b--) draw_frame(b & 1 ? scratch_a : scratch_b, cuts[c][b], cuts[c][b + 1], 1);
        char what[64];
        snprintf(what, sizeof what, "bands %d %d %d %d %d", cuts[c][1], cuts[c][2], cuts[c][3], cuts[c][4], cuts[c][5]);
        compare(what);
    }

    /* a band writes its own rows and nothing else: on threads, a write outside would race with the next band */
    memset(color, 0xAB, sizeof color);
    memset(depth, 0xCD, sizeof depth);
    memset(stencil, 0x5A, sizeof stencil);
    prepare_particles();
    draw_frame(scratch_a, 21, 38, 1);
    int outside = 0, inside = 0;
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++) {
            int i = y * W + x, untouched = color[i] == 0xABAB && depth[i] == 0xCDCD && stencil[i] == 0x5A;
            if (y >= 21 && y < 38) inside += color[i] == whole_color[i] && depth[i] == whole_depth[i] && stencil[i] == 0;
            else outside += !untouched;
        }
    CHECK(outside == 0, "a band of rows 21..37 wrote %d pixels outside it", outside);
    CHECK(inside == W * 17, "and drew its own rows as the whole frame does (%d of %d)", inside, W * 17);

    /* an empty band draws nothing, and set_band keeps to the frame */
    memcpy(color, whole_color, sizeof color);
    memcpy(depth, whole_depth, sizeof depth);
    draw_frame(scratch_a, 20, 20, 0);
    compare("an empty band");
    r3_context clamp;
    r3_init(&clamp, W, H, color, depth, stencil, scratch_a, GRID_VERTICES * 2);
    r3_set_band(&clamp, -5, H + 9);
    CHECK(clamp.band_begin == 0 && clamp.band_end == H, "band clamped to 0..%d, got %d..%d", H, clamp.band_begin, clamp.band_end);
    r3_set_band(&clamp, 40, 10);
    CHECK(clamp.band_begin == 40 && clamp.band_end == 40, "an upside-down band is empty");

    char path[512];
    snprintf(path, sizeof path, "%s/bands.bmp", out);
    save_bmp_565(path, whole_color, W, H);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
