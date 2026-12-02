/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d.h"
#include <math.h>
#include <stdio.h>
#include <time.h>

#define WIDTH 320
#define HEIGHT 240
#define FLOOR_CELLS 16
#define FLOOR_VERTEX_COUNT ((FLOOR_CELLS + 1) * (FLOOR_CELLS + 1))
#define FLOOR_TRIANGLE_COUNT (FLOOR_CELLS * FLOOR_CELLS * 2)
#define FRAME_COUNT 240

static uint16_t color_buffer[WIDTH * HEIGHT], depth_buffer[WIDTH * HEIGHT];
static uint8_t stencil_buffer[WIDTH * HEIGHT];
static r3_clip_vertex scratch[FLOOR_VERTEX_COUNT];

static uint16_t checker_texels[64 * 64], brick_texels[32 * 32], floor_lumels[32 * 32];
static r3_vertex floor_vertices[FLOOR_VERTEX_COUNT];
static uint16_t floor_indices[FLOOR_TRIANGLE_COUNT * 3];
static r3_vertex cube_vertices[24];
static uint16_t cube_indices[36];
static int32_t cube_adjacency[36];

static void build_textures(void)
{
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++)
            checker_texels[y * 64 + x] = ((x >> 3) ^ (y >> 3)) & 1 ? r3_rgb565(210, 205, 190) : r3_rgb565(120, 110, 100);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            int row = y / 8, brick_x = (x + (row & 1) * 8) % 16;
            int grain = ((x * 7 + y * 13) ^ (x * y)) & 31;
            brick_texels[y * 32 + x] = (y % 8 == 0 || brick_x == 0) ? r3_rgb565(200, 195, 185) : r3_rgb565(150 + grain, 60 + grain / 2, 45);
        }
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            float wx = -8.0f + (x + 0.5f) * 0.5f - 4.0f, wz = -8.0f + (y + 0.5f) * 0.5f - 4.0f;
            float falloff = 1.0f - sqrtf(wx * wx + wz * wz) / 10.0f;
            float intensity = 0.2f + (falloff > 0.0f ? falloff * falloff * 0.6f : 0.0f);
            floor_lumels[y * 32 + x] = r3_rgb565((int)(intensity * 200), (int)(intensity * 220), (int)(intensity * 255));
        }
}

static void build_floor(void)
{
    for (int z = 0; z <= FLOOR_CELLS; z++)
        for (int x = 0; x <= FLOOR_CELLS; x++) {
            r3_vertex *v = &floor_vertices[z * (FLOOR_CELLS + 1) + x];
            v->position = r3_vec3_make(-8.0f + 16.0f * x / FLOOR_CELLS, 0.0f, -8.0f + 16.0f * z / FLOOR_CELLS);
            v->normal = r3_vec3_make(0.0f, 1.0f, 0.0f);
            v->u = 4.0f * x / FLOOR_CELLS;
            v->v = 4.0f * z / FLOOR_CELLS;
            v->lightmap_u = (0.5f + 31.0f * x / FLOOR_CELLS) / 32.0f;
            v->lightmap_v = (0.5f + 31.0f * z / FLOOR_CELLS) / 32.0f;
        }
    uint16_t *out = floor_indices;
    for (int z = 0; z < FLOOR_CELLS; z++)
        for (int x = 0; x < FLOOR_CELLS; x++) {
            uint16_t i0 = (uint16_t)(z * (FLOOR_CELLS + 1) + x), i1 = i0 + 1;
            uint16_t i3 = (uint16_t)(i0 + FLOOR_CELLS + 1), i2 = i3 + 1;
            *out++ = i0; *out++ = i2; *out++ = i1;
            *out++ = i0; *out++ = i3; *out++ = i2;
        }
}

static void build_cube(void)
{
    static const float normals[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const float tangents[6][3] = { { 0, 1, 0 }, { 0, 1, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 } };
    static const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int f = 0; f < 6; f++) {
        r3_vec3 n = r3_vec3_make(normals[f][0], normals[f][1], normals[f][2]);
        r3_vec3 t = r3_vec3_make(tangents[f][0], tangents[f][1], tangents[f][2]);
        r3_vec3 b = r3_vec3_make(n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x);
        for (int c = 0; c < 4; c++) {
            r3_vertex *v = &cube_vertices[f * 4 + c];
            float cu = corners[c][0], cv = corners[c][1];
            v->position = r3_vec3_make((n.x + t.x * cu + b.x * cv) * 0.5f, (n.y + t.y * cu + b.y * cv) * 0.5f, (n.z + t.z * cu + b.z * cv) * 0.5f);
            v->normal = n;
            v->u = (cu + 1.0f) * 0.5f;
            v->v = (cv + 1.0f) * 0.5f;
        }
        uint16_t base = (uint16_t)(f * 4);
        uint16_t *out = &cube_indices[f * 6];
        out[0] = base; out[1] = base + 1; out[2] = base + 2;
        out[3] = base; out[4] = base + 2; out[5] = base + 3;
    }
}

static void save_ppm(const char *path)
{
    FILE *file = fopen(path, "wb");
    if (!file) return;
    fprintf(file, "P6\n%d %d\n255\n", WIDTH, HEIGHT);
    for (int i = 0; i < WIDTH * HEIGHT; i++) {
        uint16_t c = color_buffer[i];
        unsigned char rgb[3] = { (unsigned char)((c >> 11) << 3), (unsigned char)(((c >> 5) & 63) << 2), (unsigned char)((c & 31) << 3) };
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
}

int main(void)
{
    build_textures();
    build_floor();
    build_cube();

    r3_texture checker = { checker_texels, 6, 6 }, brick = { brick_texels, 5, 5 }, floor_lightmap = { floor_lumels, 5, 5 };
    r3_mesh floor_mesh = { floor_vertices, floor_indices, NULL, FLOOR_VERTEX_COUNT, FLOOR_TRIANGLE_COUNT, &checker, &floor_lightmap };
    r3_mesh cube_mesh = { cube_vertices, cube_indices, NULL, 24, 12, &brick, NULL };
    r3_mesh_build_adjacency(&cube_mesh, cube_adjacency);

    r3_context ctx;
    r3_init(&ctx, WIDTH, HEIGHT, color_buffer, depth_buffer, stencil_buffer, scratch, FLOOR_VERTEX_COUNT);
    ctx.ambient = r3_vec3_make(0.12f, 0.12f, 0.16f);
    ctx.light_count = 1;
    r3_light *lamp = &ctx.lights[0];
    lamp->type = R3_LIGHT_POINT;
    lamp->color = r3_vec3_make(1.0f, 0.85f, 0.6f);
    lamp->range = 12.0f;

    r3_mat4 floor_model = r3_mat4_identity();
    r3_mat4 pillar_translation = r3_mat4_translation(-2.5f, 1.0f, 1.5f), pillar_scale = r3_mat4_scale(0.7f, 2.0f, 0.7f);
    r3_mat4 pillar_model = r3_mat4_multiply(&pillar_translation, &pillar_scale);

    clock_t start = clock();
    for (int frame = 0; frame < FRAME_COUNT; frame++) {
        float time = frame / 60.0f;
        lamp->position = r3_vec3_make(cosf(time * 0.9f) * 3.5f, 3.2f, sinf(time * 0.9f) * 3.5f);

        r3_vec3 eye = r3_vec3_make(sinf(time * 0.3f) * 9.0f, 5.0f, cosf(time * 0.3f) * 9.0f);
        r3_mat4 view = r3_mat4_look_at(eye, r3_vec3_make(0.0f, 0.6f, 0.0f), r3_vec3_make(0.0f, 1.0f, 0.0f));
        r3_set_camera(&ctx, &view, 1.0f, 0.1f);

        r3_mat4 cube_translation = r3_mat4_translation(0.5f, 1.4f, 0.0f);
        r3_mat4 cube_spin_y = r3_mat4_rotation_y(time), cube_spin_x = r3_mat4_rotation_x(time * 0.7f);
        r3_mat4 cube_scale = r3_mat4_scale(1.3f, 1.3f, 1.3f);
        r3_mat4 cube_rotation = r3_mat4_multiply(&cube_spin_y, &cube_spin_x);
        r3_mat4 cube_local = r3_mat4_multiply(&cube_rotation, &cube_scale);
        r3_mat4 cube_model = r3_mat4_multiply(&cube_translation, &cube_local);

        r3_clear(&ctx, r3_rgb565(20, 24, 34));
        r3_draw_mesh(&ctx, &floor_mesh, &floor_model);
        r3_draw_mesh(&ctx, &cube_mesh, &cube_model);
        r3_draw_mesh(&ctx, &cube_mesh, &pillar_model);
        r3_draw_shadow_volume(&ctx, &cube_mesh, &cube_model, lamp, 40.0f);
        r3_draw_shadow_volume(&ctx, &cube_mesh, &pillar_model, lamp, 40.0f);
        r3_apply_shadows(&ctx);

        if (frame % 80 == 0) {
            char path[32];
            snprintf(path, sizeof path, "frame_%03d.ppm", frame);
            save_ppm(path);
        }
    }
    double milliseconds = 1000.0 * (double)(clock() - start) / CLOCKS_PER_SEC / FRAME_COUNT;
    printf("%dx%d: %.3f ms/frame (%.0f FPS)\n", WIDTH, HEIGHT, milliseconds, 1000.0 / milliseconds);
    return 0;
}
