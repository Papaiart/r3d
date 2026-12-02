/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for normal mapping on top of the per-vertex lighting.
 *
 *   test_lighting <output folder>
 *
 * The expected values are plain Lambert, n . l with the normal map's normal turned into the world: with one light
 * (or several of one colour) the per-vertex scheme must reproduce it to the rounding of 565.
 */
#include "r3d.h"
#include "r3d_model.h"
#include "test_util.h"
#include <time.h>

#define PI 3.14159265358979f
#define W 64

static uint16_t color[W * W], depth[W * W];
static uint8_t stencil[W * W];
static r3_clip_vertex scratch[64];
static r3_context ctx;
static uint16_t white_texels[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
static r3_texture white = { white_texels, 1, 1, NULL, 0 };

static int R(uint16_t c) { return c >> 11; }
static int G(uint16_t c) { return (c >> 5) & 63; }

static void reset(void)
{
    r3_init(&ctx, W, W, color, depth, stencil, scratch, 64);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&ctx, &view, PI / 2.0f, 0.1f);
    ctx.ambient = r3_vec3_make(0.0f, 0.0f, 0.0f);
    r3_clear(&ctx, 0x0000);
}

static void add_light(r3_vec3 to_light, float strength)
{
    r3_light *light = &ctx.lights[ctx.light_count++];
    light->type = R3_LIGHT_DIRECTIONAL;
    light->direction = r3_vec3_normalize(r3_vec3_make(-to_light.x, -to_light.y, -to_light.z));
    light->color = r3_vec3_make(strength, strength, strength);
}

/* A square facing the camera that fills the view; mirrored = u runs right to left. */
static void make_quad(r3_vertex *v, int mirrored)
{
    float corners[4][4] = { { -1, -1, 0, 1 }, { 1, -1, 1, 1 }, { 1, 1, 1, 0 }, { -1, 1, 0, 0 } };
    memset(v, 0, 4 * sizeof *v);
    for (int i = 0; i < 4; i++) {
        v[i].position = r3_vec3_make(corners[i][0] * 2.0f, corners[i][1] * 2.0f, -2.0f);
        v[i].normal = r3_vec3_make(0, 0, 1);
        v[i].u = mirrored ? 1.0f - corners[i][2] : corners[i][2];
        v[i].v = corners[i][3];
    }
}

static const uint16_t quad_indices[6] = { 0, 1, 2, 0, 2, 3 };

static void draw_quad(const r3_normal_map *normal_map, int mirrored)
{
    r3_vertex v[4];
    float tangents[16];
    make_quad(v, mirrored);
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = quad_indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    mesh.texture = &white;
    if (normal_map) {
        r3_mesh_build_tangents(&mesh, tangents);
        mesh.normal_map = normal_map;
        mesh.tangents = tangents;
    }
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(&ctx, &mesh, &identity);
}

/* a 2x2 normal map that is the same everywhere */
static int8_t constant_xyz[12];
static r3_normal_map constant_map(float x, float y, float z)
{
    float length = sqrtf(x * x + y * y + z * z);
    for (int i = 0; i < 4; i++) {
        constant_xyz[i * 3] = (int8_t)lrintf(x / length * 127.0f);
        constant_xyz[i * 3 + 1] = (int8_t)lrintf(y / length * 127.0f);
        constant_xyz[i * 3 + 2] = (int8_t)lrintf(z / length * 127.0f);
    }
    r3_normal_map map = { constant_xyz, 1, 1, 0 };
    return map;
}

/* what plain Lambert gives a white texel: light = 255 * sum(strength * max(0, n . l)), red = 31 * light / 256 */
static int expected_red(r3_vec3 world_normal, const r3_vec3 *to_lights, const float *strengths, int count)
{
    float sum = 0.0f;
    world_normal = r3_vec3_normalize(world_normal);
    for (int i = 0; i < count; i++) {
        r3_vec3 l = r3_vec3_normalize(to_lights[i]);
        float d = world_normal.x * l.x + world_normal.y * l.y + world_normal.z * l.z;
        if (d > 0.0f) sum += strengths[i] * d;
    }
    int light = (int)(sum * 255.0f);
    if (light > 255) light = 255;
    return (31 * light) >> 8;
}

static void test_tangents(void)
{
    r3_vertex v[4];
    float t[16];
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = quad_indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    make_quad(v, 0);
    r3_mesh_build_tangents(&mesh, t);
    CHECK(close_to(t[0], 1, 1e-5f) && close_to(t[1], 0, 1e-5f) && close_to(t[2], 0, 1e-5f) && t[3] == 1.0f,
          "tangent along +u, right-handed (%g %g %g %g)", t[0], t[1], t[2], t[3]);
    make_quad(v, 1);
    r3_mesh_build_tangents(&mesh, t);
    CHECK(close_to(t[0], -1, 1e-5f) && t[3] == -1.0f, "mirrored u: tangent turns, w = -1 (%g, %g)", t[0], t[3]);
}

static void test_lambert(void)
{
    const float c30 = 0.8660254f, s30 = 0.5f;
    struct { const char *name; r3_vec3 map_normal; r3_vec3 world_normal; int mirrored; } cases[] = {
        { "flat", { 0, 0, 1 }, { 0, 0, 1 }, 0 },
        { "tilted to +u", { s30, 0, c30 }, { s30, 0, c30 }, 0 },
        { "tilted to -u", { -s30, 0, c30 }, { -s30, 0, c30 }, 0 },
        { "tilted to the image top", { 0, s30, c30 }, { 0, s30, c30 }, 0 },
        { "tilted to the image bottom", { 0, -s30, c30 }, { 0, -s30, c30 }, 0 },
        { "mirrored u, tilted to +u", { s30, 0, c30 }, { -s30, 0, c30 }, 1 },
        { "mirrored u, tilted to the image top", { 0, s30, c30 }, { 0, s30, c30 }, 1 }, /* the bitangent keeps pointing up */
    };
    r3_vec3 lights[3][2] = {
        { { 1, 0, 1 } },                 /* from the right */
        { { 0, 1, 1 } },                 /* from above */
        { { 1, 0, 1 }, { -1, 0.3f, 1 } } /* two lights of one colour */
    };
    float strengths[3][2] = { { 0.5f }, { 0.5f }, { 0.3f, 0.3f } };
    int counts[3] = { 1, 1, 2 };
    for (int l = 0; l < 3; l++)
        for (size_t c = 0; c < sizeof cases / sizeof *cases; c++) {
            reset();
            for (int i = 0; i < counts[l]; i++) add_light(lights[l][i], strengths[l][i]);
            r3_normal_map map = constant_map(cases[c].map_normal.x, cases[c].map_normal.y, cases[c].map_normal.z);
            draw_quad(&map, cases[c].mirrored);
            int want = expected_red(cases[c].world_normal, lights[l], strengths[l], counts[l]);
            int got = R(color[32 * W + 32]);
            CHECK(got >= want - 1 && got <= want + 1, "light %d, %s: red %d, Lambert says %d", l, cases[c].name, got, want);
        }
}

/* A flat normal map must give what no normal map gives, light for light (565 rounding aside). */
static void test_flat_changes_nothing(void)
{
    static uint16_t without[W * W];
    r3_normal_map flat = constant_map(0, 0, 1);
    for (int pass = 0; pass < 2; pass++) {
        reset();
        ctx.ambient = r3_vec3_make(0.2f, 0.15f, 0.1f);
        add_light(r3_vec3_make(0.4f, 0.7f, 1.0f), 0.6f);
        r3_light *point = &ctx.lights[ctx.light_count++];
        point->type = R3_LIGHT_POINT;
        point->position = r3_vec3_make(1.0f, -1.0f, -1.0f);
        point->color = r3_vec3_make(0.9f, 0.5f, 0.2f);
        point->range = 4.0f;
        draw_quad(pass ? &flat : NULL, 0);
        if (!pass) memcpy(without, color, sizeof without);
    }
    int worst = 0;
    for (int i = 0; i < W * W; i++) {
        int dr = abs(R(color[i]) - R(without[i])), dg = abs(G(color[i]) - G(without[i])), db = abs((color[i] & 31) - (without[i] & 31));
        int d = dr > dg ? dr : dg;
        if (db > d) d = db;
        if (d > worst) worst = d;
    }
    CHECK(worst <= 1, "flat normal map = no normal map (largest difference %d)", worst);
}

static void test_converters(void)
{
    /* height rising to the right: the surface faces left (-x); rising downwards: faces the top (+y) */
    static uint8_t height[16 * 16];
    static int8_t xyz[16 * 16 * 3];
    r3_normal_map map;
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) height[y * 16 + x] = (uint8_t)(x * 10);
    r3_normal_map_from_height(&map, xyz, height, 4, 4, 1.0f);
    const int8_t *n = xyz + (8 * 16 + 8) * 3;
    CHECK(n[0] < 0 && n[1] == 0 && n[2] > 0, "height rising to +u tilts to -u (%d %d %d)", n[0], n[1], n[2]);
    CHECK(abs(n[0] - lrintf(-127.0f * (10.0f / 255.0f) / sqrtf(1.0f + (10.0f / 255.0f) * (10.0f / 255.0f)))) <= 1, "slope size");
    for (int y = 0; y < 16; y++) for (int x = 0; x < 16; x++) height[y * 16 + x] = (uint8_t)(y * 10);
    r3_normal_map_from_height(&map, xyz, height, 4, 4, 1.0f);
    CHECK(n[0] == 0 && n[1] > 0, "height rising down the image tilts to the top (%d %d)", n[0], n[1]);

    /* an ordinary normal map pixel (light blue = straight out), and one leaning to +x and up */
    static uint8_t rgb[4 * 3] = { 128, 128, 255, 218, 128, 218, 128, 218, 218, 128, 38, 218 };
    static int8_t out[4 * 3];
    r3_normal_map_from_rgb(&map, out, rgb, 1, 1, 0);
    CHECK(out[0] == 0 && out[1] == 0 && out[2] == 127, "128,128,255 is straight out (%d %d %d)", out[0], out[1], out[2]);
    CHECK(out[3] > 80 && out[4] == 0, "red leans to +u");
    CHECK(out[7] > 80 && out[10] < -80, "green up (OpenGL) leans to the top, low green to the bottom");
    r3_normal_map_from_rgb(&map, out, rgb, 1, 1, 1);
    CHECK(out[7] < -80, "green_down flips it (DirectX maps)");
}

static const r3_normal_map *bumpy_resolver_map;
static const r3_texture *give_normal_map(void *user, r3_material *material)
{
    (void)user;
    if (material->normal_file) material->normal_map = bumpy_resolver_map;
    return NULL;
}

static void test_loader(void)
{
    static const char mtl[] = "newmtl bricks\nmap_Kd bricks.png\nmap_Bump -bm 0.5 bricks_n.png\nnewmtl plain\n";
    static const char obj[] = "v -1 -1 0\nv 1 -1 0\nv 1 1 0\nv -1 1 0\nvt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\nvn 0 0 1\n"
                              "usemtl bricks\nf 1/1/1 2/2/1 3/3/1 4/4/1\nusemtl plain\nf 1/1/1 2/2/1 3/3/1\n";
    r3_normal_map flat = constant_map(0, 0, 1);
    bumpy_resolver_map = &flat;
    r3_load_params p;
    memset(&p, 0, sizeof p);
    p.resolve_texture = give_normal_map;
    r3_model m;
    int ok = r3_load_obj(&m, obj, sizeof obj - 1, mtl, sizeof mtl - 1, &p);
    CHECK(ok, "loads: %s", p.error);
    if (!ok) return;
    for (int i = 0; i < m.mesh_count; i++) {
        const r3_material *mat = &m.materials[m.mesh_material[i]];
        if (strcmp(mat->name, "bricks") == 0) {
            CHECK(mat->normal_file && strcmp(mat->normal_file, "bricks_n.png") == 0, "map_Bump file after its options");
            CHECK(m.meshes[i].normal_map == &flat && m.meshes[i].tangents, "normal map and tangents on the mesh");
            CHECK(m.meshes[i].tangents && close_to(m.meshes[i].tangents[0], 1, 1e-5f) && m.meshes[i].tangents[3] == 1.0f,
                  "tangent along +u");
        } else {
            CHECK(!m.meshes[i].normal_map && !m.meshes[i].tangents, "no normal map, no tangents");
        }
    }
    r3_model_free(&m);
}

/* ---- pictures: a brick wall from a height map under a moving light, flat beside normal mapped ---- */

#define SW 256
#define SH 192

static void test_picture_and_speed(const char *out)
{
    static uint16_t scene_color[SW * SH], scene_depth[SW * SH];
    static r3_clip_vertex scene_scratch[64];
    static uint16_t brick_texels[64 * 64];
    static uint8_t brick_height[64 * 64];
    static int8_t brick_xyz[64 * 64 * 3];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int row = y / 16, bx = (x + (row & 1) * 16) % 32, by = y % 16;
            int mortar = by < 2 || bx < 2;
            int edge = by < 4 || bx < 4 || by > 13 || bx > 29;
            int grain = ((x * 37 + y * 91) ^ (x * y)) & 15;
            brick_height[y * 64 + x] = (uint8_t)(mortar ? 0 : edge ? 150 + grain : 200 + grain);
            brick_texels[y * 64 + x] = mortar ? r3_rgb565(190, 185, 175) : r3_rgb565(165 + grain, 80 + grain / 2, 60);
        }
    r3_texture bricks = { brick_texels, 6, 6, NULL, 0 };
    r3_normal_map normals;
    r3_normal_map_from_height(&normals, brick_xyz, brick_height, 6, 6, 3.0f);

    /* a wall of 8 x 6 quads, so the vertex lighting has vertices to work with */
    enum { COLS = 8, ROWS = 6 };
    static r3_vertex wall[(COLS + 1) * (ROWS + 1)];
    static uint16_t indices[COLS * ROWS * 6];
    static float tangents[(COLS + 1) * (ROWS + 1) * 4];
    for (int y = 0; y <= ROWS; y++)
        for (int x = 0; x <= COLS; x++) {
            r3_vertex *v = &wall[y * (COLS + 1) + x];
            memset(v, 0, sizeof *v);
            v->position = r3_vec3_make(-4.0f + 8.0f * x / COLS, 3.0f - 6.0f * y / ROWS, 0.0f);
            v->normal = r3_vec3_make(0, 0, 1);
            v->u = (float)x * 0.5f;
            v->v = (float)y * 0.5f;
        }
    uint16_t *o = indices;
    for (int y = 0; y < ROWS; y++)
        for (int x = 0; x < COLS; x++) {
            uint16_t a = (uint16_t)(y * (COLS + 1) + x), b = (uint16_t)(a + 1), c = (uint16_t)(a + COLS + 2), d = (uint16_t)(a + COLS + 1);
            *o++ = d; *o++ = c; *o++ = b; *o++ = d; *o++ = b; *o++ = a;
        }
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = wall;
    mesh.indices = indices;
    mesh.vertex_count = (COLS + 1) * (ROWS + 1);
    mesh.triangle_count = COLS * ROWS * 2;
    mesh.texture = &bricks;
    r3_mesh_build_tangents(&mesh, tangents);

    uint8_t *rgb = (uint8_t *)calloc((size_t)SW * 3 * SH * 2 * 3, 1);
    double ms[2] = { 0, 0 };
    for (int bumped = 0; bumped < 2; bumped++) {
        mesh.normal_map = bumped ? &normals : NULL;
        mesh.tangents = bumped ? tangents : NULL;
        for (int shot = 0; shot < 3; shot++) {
            r3_context c;
            r3_init(&c, SW, SH, scene_color, scene_depth, NULL, scene_scratch, 64);
            r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0.0f, 0.0f, 5.5f), r3_vec3_make(0, 0, 0), r3_vec3_make(0, 1, 0));
            r3_set_camera(&c, &view, 1.0f, 0.1f);
            c.ambient = r3_vec3_make(0.12f, 0.12f, 0.14f);
            c.light_count = 1;
            c.lights[0].type = R3_LIGHT_POINT;
            c.lights[0].position = r3_vec3_make(-3.0f + 3.0f * shot, 1.5f - 1.5f * shot, 1.2f);
            c.lights[0].color = r3_vec3_make(1.1f, 0.95f, 0.8f);
            c.lights[0].range = 7.0f;
            r3_mat4 identity = r3_mat4_identity();
            clock_t start = clock();
            for (int repeat = 0; repeat < 50; repeat++) {
                r3_clear(&c, r3_rgb565(16, 18, 26));
                r3_draw_mesh(&c, &mesh, &identity);
            }
            ms[bumped] += 1000.0 * (double)(clock() - start) / CLOCKS_PER_SEC / 150.0;
            for (int y = 0; y < SH; y++)
                for (int x = 0; x < SW; x++)
                    rgb_from_565(scene_color[y * SW + x], rgb + (((size_t)(bumped * SH + y) * SW * 3) + (size_t)shot * SW + x) * 3);
        }
    }
    printf("  brick wall at %dx%d: %.3f ms flat, %.3f ms normal mapped\n", SW, SH, ms[0], ms[1]);
    char path[512];
    snprintf(path, sizeof path, "%s/normal_map_wall.bmp", out);
    save_bmp(path, rgb, SW * 3, SH * 2);
    free(rgb);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_tangents();
    test_lambert();
    test_flat_changes_nothing();
    test_converters();
    test_loader();
    test_picture_and_speed(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
