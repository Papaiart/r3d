/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for the OBJ, Quake .map and IQM loaders and the skinning.
 *
 *   built by CMake as r3d_test_models and run by ctest; by hand:
 *   cl /O2 /I.. test_models.c ../r3d.c ../r3d_model.c ../r3d_obj.c ../r3d_map.c ../r3d_iqm.c
 *   gcc -O2 -I.. test_models.c ../r3d*.c -lm
 *
 *   test_models <assets folder> <output folder> [fuzz iterations] [real .iqm file]
 *
 * The assets folder (tests/assets) holds real exporter files (Blender OBJ, TrenchBroom brush); the output
 * folder receives BMP renders for eyeballing. The optional .iqm (mrfixit.iqm from the IQM repository's
 * demo folder) checks the IQM conventions against a file the real exporter wrote.
 * Exit code 0 means every check passed.
 */
#include "r3d.h"
#include "r3d_model.h"
#include "test_util.h"
#include <locale.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* ---- procedural textures: a checker tinted per material, with a marked first row/column ---- */

#define MAX_TEXTURES 96
static uint16_t texel_pool[MAX_TEXTURES][64 * 64];
static r3_texture textures[MAX_TEXTURES];
static int texture_count, resolver_calls;

static const r3_normal_map *normal_map_for_resolver; /* given to every material while set */

static const r3_texture *resolve(void *user, r3_material *material)
{
    (void)user;
    resolver_calls++;
    if (texture_count >= MAX_TEXTURES) return NULL;
    uint32_t h = 2166136261u;
    for (const char *p = material->name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    int r = 110 + (int)(h & 127), g = 110 + (int)((h >> 8) & 127), b = 110 + (int)((h >> 16) & 127);
    if (material->diffuse.x != 1.0f || material->diffuse.y != 1.0f || material->diffuse.z != 1.0f) {
        r = (int)(material->diffuse.x * 255); g = (int)(material->diffuse.y * 255); b = (int)(material->diffuse.z * 255);
    }
    uint16_t *texels = texel_pool[texture_count];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int light = ((x >> 3) ^ (y >> 3)) & 1;
            int k = light ? 255 : 170;
            if (y < 4) { texels[y * 64 + x] = r3_rgb565(255, 255, 255); continue; }  /* top rows: white */
            if (x < 4) { texels[y * 64 + x] = r3_rgb565(20, 20, 20); continue; }     /* left columns: black */
            texels[y * 64 + x] = r3_rgb565(r * k / 255, g * k / 255, b * k / 255);
        }
    material->normal_map = normal_map_for_resolver;
    r3_texture *t = &textures[texture_count++];
    t->texels = texels;
    t->width_bits = 6;
    t->height_bits = 6;
    return t;
}

static r3_load_params params_with_resolver(void)
{
    r3_load_params p;
    memset(&p, 0, sizeof p);
    p.resolve_texture = resolve;
    return p;
}

/* ---- rendering to BMP ---- */

#define VIEW_W 400
#define VIEW_H 300
static uint16_t color_buffer[VIEW_W * VIEW_H], depth_buffer[VIEW_W * VIEW_H];
static uint8_t stencil_buffer[VIEW_W * VIEW_H];
static r3_clip_vertex *scratch;
static int scratch_capacity;

static void ensure_scratch(int vertex_count)
{
    if (vertex_count * 2 <= scratch_capacity) return;
    scratch_capacity = vertex_count * 2;
    scratch = (r3_clip_vertex *)realloc(scratch, (size_t)scratch_capacity * sizeof *scratch);
}

typedef struct { uint8_t *rgb; int width, height; } image;

static image image_make(int views) { image im = { (uint8_t *)calloc((size_t)VIEW_W * views * VIEW_H * 3, 1), VIEW_W * views, VIEW_H }; return im; }

static void image_put_view(image *im, int view)
{
    for (int y = 0; y < VIEW_H; y++)
        for (int x = 0; x < VIEW_W; x++)
            rgb_from_565(color_buffer[y * VIEW_W + x], im->rgb + ((size_t)y * im->width + (size_t)view * VIEW_W + x) * 3);
}

static void image_save(image *im, const char *folder, const char *name)
{
    char path[512];
    snprintf(path, sizeof path, "%s/%s", folder, name);
    save_bmp(path, im->rgb, im->width, im->height);
    free(im->rgb);
}

static void setup_view(r3_context *ctx, r3_vec3 low, r3_vec3 high, float yaw, float pitch, float distance_factor)
{
    r3_vec3 center = r3_vec3_make((low.x + high.x) * 0.5f, (low.y + high.y) * 0.5f, (low.z + high.z) * 0.5f);
    float dx = high.x - low.x, dy = high.y - low.y, dz = high.z - low.z;
    float radius = 0.5f * sqrtf(dx * dx + dy * dy + dz * dz);
    if (radius <= 0.0f) radius = 1.0f;
    float distance = radius * distance_factor;
    r3_vec3 eye = r3_vec3_make(center.x + sinf(yaw) * cosf(pitch) * distance, center.y + sinf(pitch) * distance,
                               center.z + cosf(yaw) * cosf(pitch) * distance);
    r3_init(ctx, VIEW_W, VIEW_H, color_buffer, depth_buffer, stencil_buffer, scratch, scratch_capacity);
    r3_mat4 view = r3_mat4_look_at(eye, center, r3_vec3_make(0.0f, 1.0f, 0.0f));
    r3_set_camera(ctx, &view, 0.9f, radius * 0.02f);
    ctx->ambient = r3_vec3_make(0.35f, 0.35f, 0.38f);
    ctx->light_count = 1;
    ctx->lights[0].type = R3_LIGHT_DIRECTIONAL;
    ctx->lights[0].direction = r3_vec3_normalize(r3_vec3_make(-0.4f, -1.0f, -0.6f));
    ctx->lights[0].color = r3_vec3_make(0.75f, 0.72f, 0.65f);
    r3_clear(ctx, r3_rgb565(24, 28, 40));
}

static void draw_meshes(r3_context *ctx, const r3_mesh *meshes, int count)
{
    r3_mat4 identity = r3_mat4_identity();
    for (int i = 0; i < count; i++) r3_draw_mesh(ctx, &meshes[i], &identity);
}

/* ---- shared geometric checks ---- */

/* Triangles whose winding disagrees with their vertex normals (counter-clockwise front = right-hand normal). */
static int count_inverted(const r3_model *model, int *total)
{
    int inverted = 0;
    *total = 0;
    for (int m = 0; m < model->mesh_count; m++) {
        const r3_mesh *mesh = &model->meshes[m];
        for (int t = 0; t < mesh->triangle_count; t++) {
            const r3_vertex *a = &mesh->vertices[mesh->indices[t * 3]], *b = &mesh->vertices[mesh->indices[t * 3 + 1]],
                            *c = &mesh->vertices[mesh->indices[t * 3 + 2]];
            r3_vec3 e1 = r3_vec3_make(b->position.x - a->position.x, b->position.y - a->position.y, b->position.z - a->position.z);
            r3_vec3 e2 = r3_vec3_make(c->position.x - a->position.x, c->position.y - a->position.y, c->position.z - a->position.z);
            r3_vec3 n = r3_vec3_make(e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x);
            r3_vec3 s = r3_vec3_make(a->normal.x + b->normal.x + c->normal.x, a->normal.y + b->normal.y + c->normal.y,
                                     a->normal.z + b->normal.z + c->normal.z);
            float d = n.x * s.x + n.y * s.y + n.z * s.z;
            if (n.x * n.x + n.y * n.y + n.z * n.z < 1e-14f) continue; /* degenerate in the file */
            (*total)++;
            inverted += d < 0.0f;
        }
    }
    return inverted;
}

static const r3_vertex *find_vertex_facing(const r3_mesh *mesh, r3_vec3 position, const r3_vec3 *normal)
{
    for (int i = 0; i < mesh->vertex_count; i++)
        if (vec_close(mesh->vertices[i].position, position, 1e-4f) &&
            (!normal || vec_close(mesh->vertices[i].normal, *normal, 1e-4f)))
            return &mesh->vertices[i];
    return NULL;
}

static const r3_vertex *find_vertex(const r3_mesh *mesh, r3_vec3 position) { return find_vertex_facing(mesh, position, NULL); }

static int material_mesh(const r3_model *model, const char *name)
{
    for (int i = 0; i < model->mesh_count; i++)
        if (strcmp(model->materials[model->mesh_material[i]].name, name) == 0) return i;
    return -1;
}

/* ---- OBJ ---- */

static const char cube_mtl[] =
    "# materials\n"
    "newmtl red\r\n"
    "Kd 1 0 0\r\n"
    "map_Kd -s 1 1 1 bricks.png\r\n"
    "newmtl blue\n"
    "Kd 0 0 1\n"
    "map_Kd textures/blue tiles.png\n";

static const char cube_obj[] =
    "# a cube without normals: two materials, quads, negative indices, two broken faces\n"
    "mtllib cube.mtl\n"
    "v -1 -1 -1\nv 1 -1 -1\nv 1 1 -1\nv -1 1 -1\nv -1 -1 1\nv 1 -1 1\nv 1 1 1\nv -1 1 1\n"
    "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
    "usemtl red\n"
    "f 5/1 6/2 7/3 8/4\n"
    "f 2/1 1/2 4/3 3/4\n"
    "f 6/1 2/2 3/3 7/4\n"
    "usemtl blue\n"
    "f -8/1 -4/2 -1/3 -5/4\n"
    "f 4/1 8/2 7/3 3/4\n"
    "f 1/1 2/2 6/3 5/4\n"
    "f 1 2 999\n"
    "f 1/1/1 2 3\n";

static void test_obj_cube(const char *out)
{
    r3_load_params p = params_with_resolver();
    r3_model model;
    int calls_before = resolver_calls;
    int ok = r3_load_obj(&model, cube_obj, sizeof cube_obj - 1, cube_mtl, sizeof cube_mtl - 1, &p);
    CHECK(ok, "cube OBJ loads: %s", p.error);
    if (!ok) return;
    CHECK(resolver_calls - calls_before == 2, "resolver called once per used material (%d)", resolver_calls - calls_before);
    CHECK(model.mesh_count == 2, "one mesh per material (%d)", model.mesh_count);
    CHECK(model.triangle_count == 12, "six quads -> 12 triangles, broken faces dropped (%d)", model.triangle_count);
    /* red: 12 distinct position/texcoord pairs; blue: 11, because "1/1" appears on the -x and the bottom face */
    CHECK(model.vertex_count == 23, "corners shared per material (%d)", model.vertex_count);
    CHECK(vec_close(model.bounds_min, r3_vec3_make(-1, -1, -1), 0) && vec_close(model.bounds_max, r3_vec3_make(1, 1, 1), 0), "bounds");
    int red = material_mesh(&model, "red"), blue = material_mesh(&model, "blue");
    CHECK(red >= 0 && blue >= 0, "materials found by name");
    if (red >= 0 && blue >= 0) {
        const r3_material *r = &model.materials[model.mesh_material[red]], *b = &model.materials[model.mesh_material[blue]];
        CHECK(r->texture_file && strcmp(r->texture_file, "bricks.png") == 0, "map_Kd after options: '%s'", r->texture_file ? r->texture_file : "(null)");
        CHECK(b->texture_file && strcmp(b->texture_file, "textures/blue tiles.png") == 0, "map_Kd with a space: '%s'", b->texture_file ? b->texture_file : "(null)");
        CHECK(r->diffuse.x == 1 && r->diffuse.y == 0 && b->diffuse.z == 1, "Kd");
        CHECK(model.meshes[red].texture == r->texture && r->texture, "mesh carries the resolved texture");
        /* v is flipped: OBJ (0,0) is the bottom-left, R3D row 0 is the top */
        const r3_vertex *corner = find_vertex(&model.meshes[red], r3_vec3_make(-1, -1, 1));
        CHECK(corner && corner->u == 0.0f && corner->v == 1.0f, "texture v flipped");
        /* generated smooth normal at a cube corner is the diagonal */
        float k = 1.0f / sqrtf(3.0f);
        CHECK(corner && vec_close(corner->normal, r3_vec3_make(-k, -k, k), 1e-5f), "smooth generated normal");
    }
    int total, inverted = count_inverted(&model, &total);
    CHECK(inverted == 0 && total == 12, "cube winding is counter-clockwise (%d of %d inverted)", inverted, total);

    ensure_scratch(model.max_vertex_count);
    r3_context ctx;
    image im = image_make(2);
    for (int v = 0; v < 2; v++) {
        setup_view(&ctx, model.bounds_min, model.bounds_max, 0.6f + v * 3.14159f, 0.45f - v * 0.9f, 2.6f);
        draw_meshes(&ctx, model.meshes, model.mesh_count);
        image_put_view(&im, v);
    }
    image_save(&im, out, "obj_cube.bmp");
    r3_model_free(&model);
}

static void test_obj_file(const char *assets, const char *out, const char *obj_path, const char *mtl_path, const char *image_name)
{
    char path[512];
    size_t obj_size = 0, mtl_size = 0;
    snprintf(path, sizeof path, "%s/%s", assets, obj_path);
    char *obj = read_file(path, &obj_size);
    CHECK(obj != NULL, "read %s", path);
    if (!obj) return;
    char *mtl = NULL;
    if (mtl_path) {
        snprintf(path, sizeof path, "%s/%s", assets, mtl_path);
        mtl = read_file(path, &mtl_size);
    }

    r3_load_params p = params_with_resolver();
    r3_model model;
    clock_t start = clock();
    int ok = r3_load_obj(&model, obj, obj_size, mtl, mtl_size, &p);
    double ms = 1000.0 * (double)(clock() - start) / CLOCKS_PER_SEC;
    CHECK(ok, "%s loads: %s", obj_path, p.error);
    if (ok) {
        int total, inverted = count_inverted(&model, &total);
        printf("  %s: %d meshes, %d vertices, %d triangles, %.1f ms, %d/%d triangles against their normals\n", obj_path,
               model.mesh_count, model.vertex_count, model.triangle_count, ms, inverted, total);
        /* Blender writes smooth normals; a sliver can disagree, a flipped convention would disagree everywhere */
        CHECK(inverted * 100 < total, "%s: winding agrees with the exporter's normals (%d of %d inverted)", obj_path, inverted, total);
        ensure_scratch(model.max_vertex_count);
        r3_context ctx;
        image im = image_make(2);
        for (int v = 0; v < 2; v++) {
            setup_view(&ctx, model.bounds_min, model.bounds_max, 0.5f + v * 2.6f, 0.15f, 1.7f);
            clock_t t0 = clock();
            draw_meshes(&ctx, model.meshes, model.mesh_count);
            if (v == 0) printf("  %s: drawn in %.2f ms at %dx%d\n", obj_path, 1000.0 * (double)(clock() - t0) / CLOCKS_PER_SEC, VIEW_W, VIEW_H);
            image_put_view(&im, v);
        }
        image_save(&im, out, image_name);
        r3_model_free(&model);
    }
    free(obj);
    free(mtl);
}

/* ---- MAP ---- */

typedef struct { char *text; size_t size, capacity; } text_buffer;

static void put(text_buffer *t, const char *format, ...)
{
    va_list args;
    for (;;) {
        va_start(args, format);
        int n = vsnprintf(t->text + t->size, t->capacity - t->size, format, args);
        va_end(args);
        if (n >= 0 && (size_t)n < t->capacity - t->size) { t->size += (size_t)n; return; }
        t->capacity = t->capacity * 2 + 4096;
        t->text = (char *)realloc(t->text, t->capacity);
    }
}

/* Box planes in exactly the point order TrenchBroom writes (see tests/assets/trenchbroom_box.map). */
static void box_brush(text_buffer *t, int valve, double x0, double y0, double z0, double x1, double y1, double z1, const char *texture)
{
    const char *wall_x = valve ? "[ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1" : "0 0 0 1 1";
    const char *wall_y = valve ? "[ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1" : "0 0 0 1 1";
    const char *flat = valve ? "[ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1" : "0 0 0 1 1";
    put(t, "{\n");
    put(t, "( %g %g %g ) ( %g %g %g ) ( %g %g %g ) %s %s\n", x0, y1, z1, x0, y0, z1, x0, y0, z0, texture, wall_x);
    put(t, "( %g %g %g ) ( %g %g %g ) ( %g %g %g ) %s %s\n", x0, y0, z0, x0, y0, z1, x1, y0, z1, texture, wall_y);
    put(t, "( %g %g %g ) ( %g %g %g ) ( %g %g %g ) %s %s\n", x1, y1, z0, x0, y1, z0, x0, y0, z0, texture, flat);
    put(t, "( %g %g %g ) ( %g %g %g ) ( %g %g %g ) %s %s\n", x1, y0, z1, x0, y0, z1, x0, y1, z1, texture, flat);
    put(t, "( %g %g %g ) ( %g %g %g ) ( %g %g %g ) %s %s\n", x1, y1, z1, x0, y1, z1, x0, y1, z0, texture, wall_y);
    put(t, "( %g %g %g ) ( %g %g %g ) ( %g %g %g ) %s %s\n", x1, y1, z0, x1, y0, z0, x1, y0, z1, texture, wall_x);
    put(t, "}\n");
}

/* Upright prism over a counter-clockwise polygon; each side is (B,z0) (A,z0) (A,z1) for the edge A->B. */
static void prism_brush(text_buffer *t, double cx, double cy, double radius, int sides, double turn, double z0, double z1, const char *texture)
{
    put(t, "{\n");
    for (int i = 0; i < sides; i++) {
        double a0 = turn + 2.0 * 3.14159265358979 * i / sides, a1 = turn + 2.0 * 3.14159265358979 * (i + 1) / sides;
        double ax = cx + radius * cos(a0), ay = cy + radius * sin(a0), bx = cx + radius * cos(a1), by = cy + radius * sin(a1);
        double ux = bx - ax, uy = by - ay, length = sqrt(ux * ux + uy * uy);
        put(t, "( %.4f %.4f %g ) ( %.4f %.4f %g ) ( %.4f %.4f %g ) %s [ %.6f %.6f 0 0 ] [ 0 0 -1 0 ] 0 1 1\n",
            bx, by, z0, ax, ay, z0, ax, ay, z1, texture, ux / length, uy / length);
    }
    put(t, "( 1 1 %g ) ( 0 1 %g ) ( 0 0 %g ) %s [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1\n", z0, z0, z0, texture);
    put(t, "( 1 0 %g ) ( 0 0 %g ) ( 0 1 %g ) %s [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1\n", z1, z1, z1, texture);
    put(t, "}\n");
}

static char *room_map(size_t *size)
{
    /* the test runs under a comma-decimal locale to prove the loaders ignore it; printf does not */
    char saved[64] = "C";
    const char *current = setlocale(LC_NUMERIC, NULL);
    if (current) snprintf(saved, sizeof saved, "%s", current);
    setlocale(LC_NUMERIC, "C");
    text_buffer t = { NULL, 0, 0 };
    put(&t, "// Game: Test\n// Format: Valve\n// entity 0\n{\n\"classname\" \"worldspawn\"\n\"mapversion\" \"220\"\n");
    box_brush(&t, 1, -256, -256, -16, 256, 256, 0, "floor/stone");
    box_brush(&t, 1, -256, -256, 0, -240, 256, 128, "wall/brick");
    box_brush(&t, 1, 240, -256, 0, 256, 256, 128, "wall/brick");
    box_brush(&t, 1, -240, 240, 0, 240, 256, 128, "wall/brick");
    box_brush(&t, 1, -240, -256, 0, 240, -240, 64, "wall/brick");
    prism_brush(&t, -96, 96, 40, 4, 0.0, 0, 128, "pillar/marble");   /* diamond: 45 degree planes */
    prism_brush(&t, 96, 96, 36, 8, 0.39269908, 0, 128, "pillar/marble");
    /* a ramp rising towards +x: the top plane is not axial */
    put(&t, "{\n");
    /* the box point patterns with the x = -64 face left out and z1 = 0 at x = -64, 64 at x = 64 */
    put(&t, "( -64 -224 0 ) ( -64 -224 64 ) ( 64 -224 64 ) ramp [ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1\n");
    put(&t, "( 64 -160 0 ) ( -64 -160 0 ) ( -64 -224 0 ) ramp [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1\n");
    put(&t, "( 64 -224 64 ) ( -64 -224 0 ) ( -64 -160 0 ) ramp [ 1 0 0 0 ] [ 0 -1 0 0 ] 0 1 1\n");
    put(&t, "( 64 -160 64 ) ( -64 -160 64 ) ( -64 -160 0 ) ramp [ 1 0 0 0 ] [ 0 0 -1 0 ] 0 1 1\n");
    put(&t, "( 64 -160 0 ) ( 64 -224 0 ) ( 64 -224 64 ) ramp [ 0 1 0 0 ] [ 0 0 -1 0 ] 0 1 1\n");
    put(&t, "}\n");
    box_brush(&t, 1, -32, -32, 0, 32, 32, 96, "common/clip"); /* tool texture: no geometry */
    put(&t, "}\n");
    put(&t, "// entity 1\n{\n\"classname\" \"info_player_start\"\n\"origin\" \"64 128 24\"\n\"angle\" \"90\"\n}\n");
    put(&t, "// entity 2\n{\n\"classname\" \"func_door\"\n\"speed\" \"100\"\n");
    box_brush(&t, 1, 160, -248, 0, 224, -240, 112, "door/metal");
    put(&t, "}\n");
    setlocale(LC_NUMERIC, saved);
    *size = t.size;
    return t.text;
}

static void test_map_room(const char *out)
{
    size_t size;
    char *text = room_map(&size);
    char path[512];
    snprintf(path, sizeof path, "%s/room.map", out); /* open it in TrenchBroom to compare */
    FILE *file = fopen(path, "wb");
    if (file) { fwrite(text, 1, size, file); fclose(file); }
    r3_load_params p = params_with_resolver();
    r3_map map;
    int ok = r3_load_map(&map, text, size, &p);
    CHECK(ok, "room map loads: %s", p.error);
    if (!ok) { free(text); return; }
    const r3_model *model = &map.model;

    CHECK(map.entity_count == 3, "three entities (%d)", map.entity_count);
    CHECK(strcmp(map.entities[0].classname, "worldspawn") == 0, "worldspawn first");
    CHECK(strcmp(map.entities[2].classname, "func_door") == 0 && map.entities[2].mesh_count == 1, "door brush is its own mesh range");
    CHECK(strcmp(r3_map_value(&map.entities[2], "speed"), "100") == 0, "key/value");
    r3_vec3 origin;
    CHECK(r3_map_point(&map, &map.entities[1], "origin", &origin) && vec_close(origin, r3_vec3_make(2.0f, 0.75f, -4.0f), 1e-6f),
          "origin (64 128 24) -> engine (2, 0.75, -4)");
    CHECK(map.entities[1].mesh_count == 0, "point entity has no geometry");
    CHECK(material_mesh(model, "common/clip") < 0, "clip brush hidden");

    /* world bounds: x -256..256, y -256..256, z -16..128, scale 1/32, (x, y, z) -> (x, z, -y) */
    CHECK(vec_close(model->bounds_min, r3_vec3_make(-8.0f, -0.5f, -8.0f), 1e-5f) && vec_close(model->bounds_max, r3_vec3_make(8.0f, 4.0f, 8.0f), 1e-5f),
          "world bounds (%g %g %g)-(%g %g %g)", model->bounds_min.x, model->bounds_min.y, model->bounds_min.z,
          model->bounds_max.x, model->bounds_max.y, model->bounds_max.z);

    int total, inverted = count_inverted(model, &total);
    CHECK(inverted == 0, "every brush face is counter-clockwise from outside (%d of %d inverted)", inverted, total);

    /* Valve 220 floor: [1 0 0 0] [0 -1 0 0] on 64x64 -> map (256, -256, 0) has u = 4, v = 4 */
    int floor = material_mesh(model, "floor/stone");
    r3_vec3 up = r3_vec3_make(0, 1, 0);
    const r3_vertex *corner = floor >= 0 ? find_vertex_facing(&model->meshes[floor], r3_vec3_make(8.0f, 0.0f, 8.0f), &up) : NULL;
    CHECK(corner && close_to(corner->u, 4.0f, 1e-5f) && close_to(corner->v, 4.0f, 1e-5f), "Valve 220 texture axes (u %g v %g)",
          corner ? corner->u : -1, corner ? corner->v : -1);
    CHECK(corner && vec_close(corner->normal, r3_vec3_make(0, 1, 0), 1e-6f), "floor normal points up");

    /* the diamond pillar: four sides at 45 degrees, all present */
    int pillar = material_mesh(model, "pillar/marble");
    CHECK(pillar >= 0 && model->meshes[pillar].triangle_count == (4 + 2) * 2 + (8 + 6) * 2, "pillars: 6 + 10 faces (%d triangles)",
          pillar >= 0 ? model->meshes[pillar].triangle_count : -1);
    /* the ramp: its top reaches z = 64 at x = 64 */
    int ramp = material_mesh(model, "ramp");
    CHECK(ramp >= 0 && find_vertex(&model->meshes[ramp], r3_vec3_make(2.0f, 2.0f, 5.0f)) != NULL, "ramp top corner");
    printf("  room map: %d entities, %d meshes, %d vertices, %d triangles\n", map.entity_count, model->mesh_count,
           model->vertex_count, model->triangle_count);

    ensure_scratch(model->max_vertex_count);
    r3_context ctx;
    image im = image_make(2);
    setup_view(&ctx, model->bounds_min, model->bounds_max, 0.7f, 0.75f, 1.25f);
    draw_meshes(&ctx, model->meshes, model->mesh_count);
    image_put_view(&im, 0);
    /* inside, at eye height, from the player start */
    r3_init(&ctx, VIEW_W, VIEW_H, color_buffer, depth_buffer, stencil_buffer, scratch, scratch_capacity);
    r3_mat4 view = r3_mat4_look_at(r3_vec3_make(origin.x, 1.6f, origin.z + 7.0f), r3_vec3_make(-1.0f, 1.0f, -4.0f), r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, 1.1f, 0.05f);
    ctx.ambient = r3_vec3_make(0.35f, 0.35f, 0.38f);
    ctx.light_count = 1;
    ctx.lights[0].type = R3_LIGHT_DIRECTIONAL;
    ctx.lights[0].direction = r3_vec3_normalize(r3_vec3_make(-0.4f, -1.0f, -0.6f));
    ctx.lights[0].color = r3_vec3_make(0.75f, 0.72f, 0.65f);
    r3_clear(&ctx, r3_rgb565(24, 28, 40));
    draw_meshes(&ctx, model->meshes, model->mesh_count);
    image_put_view(&im, 1);
    image_save(&im, out, "map_room.bmp");
    r3_map_free(&map);
    free(text);
}

static double mesh_area(const r3_mesh *mesh)
{
    double total = 0.0;
    for (int t = 0; t < mesh->triangle_count; t++) {
        r3_vec3 a = mesh->vertices[mesh->indices[t * 3]].position, b = mesh->vertices[mesh->indices[t * 3 + 1]].position,
                c = mesh->vertices[mesh->indices[t * 3 + 2]].position;
        double e1[3] = { b.x - a.x, b.y - a.y, b.z - a.z }, e2[3] = { c.x - a.x, c.y - a.y, c.z - a.z };
        double n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
        total += 0.5 * sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
    }
    return total;
}

/* Subdivided faces cover exactly the same surface, the same way round, with the same texture mapping. */
static void test_map_subdivide(void)
{
    size_t size;
    char *text = room_map(&size);
    r3_load_params p = params_with_resolver();
    r3_map whole, cut;
    int ok = r3_load_map(&whole, text, size, &p);
    p = params_with_resolver();
    p.subdivide = 64.0f;
    ok = ok && r3_load_map(&cut, text, size, &p);
    CHECK(ok, "room map loads subdivided: %s", p.error);
    if (ok) {
        CHECK(cut.model.vertex_count > whole.model.vertex_count * 4, "more vertices (%d from %d)", cut.model.vertex_count,
              whole.model.vertex_count);
        int same_area = whole.model.mesh_count == cut.model.mesh_count;
        for (int i = 0; same_area && i < cut.model.mesh_count; i++) {
            double a = mesh_area(&whole.model.meshes[i]), b = mesh_area(&cut.model.meshes[i]);
            same_area = fabs(a - b) <= 1e-4 * a;
            if (!same_area) printf("  mesh %d: area %g whole, %g cut\n", i, a, b);
        }
        CHECK(same_area, "every material covers the same area");
        int total, inverted = count_inverted(&cut.model, &total);
        CHECK(inverted == 0, "cells keep the winding (%d of %d inverted)", inverted, total);
        CHECK(vec_close(cut.model.bounds_min, whole.model.bounds_min, 1e-5f) && vec_close(cut.model.bounds_max, whole.model.bounds_max, 1e-5f),
              "same bounds");
        /* texture coordinates follow the same formula: the floor corner inside a cell grid still has u = v = 4 */
        int floor = material_mesh(&cut.model, "floor/stone");
        r3_vec3 up = r3_vec3_make(0, 1, 0);
        const r3_vertex *corner = floor >= 0 ? find_vertex_facing(&cut.model.meshes[floor], r3_vec3_make(8.0f, 0.0f, 8.0f), &up) : NULL;
        CHECK(corner && close_to(corner->u, 4.0f, 1e-5f) && close_to(corner->v, 4.0f, 1e-5f), "UVs unchanged by the cut");
        const r3_vertex *inner = floor >= 0 ? find_vertex_facing(&cut.model.meshes[floor], r3_vec3_make(2.0f, 0.0f, -4.0f), &up) : NULL;
        CHECK(inner && close_to(inner->u, 1.0f, 1e-5f) && close_to(inner->v, -2.0f, 1e-5f), "a grid point inside the floor (u %g v %g)",
              inner ? inner->u : 0, inner ? inner->v : 0);
        r3_map_free(&cut);
    }
    if (whole.model.memory) r3_map_free(&whole);
    free(text);
}

static void test_map_quake_format(void)
{
    /* original Quake face format: floor with offset 16 8, rotation 90, 64x64 texture */
    static const char text[] =
        "{\n\"classname\" \"worldspawn\"\n"
        "{\n"
        "( -128 128 16 ) ( -128 -128 16 ) ( -128 -128 0 ) base 0 0 0 1 1\n"
        "( -128 -128 0 ) ( -128 -128 16 ) ( 128 -128 16 ) base 0 0 0 1 1\n"
        "( 128 128 0 ) ( -128 128 0 ) ( -128 -128 0 ) base 0 0 0 1 1\n"
        "( 128 -128 16 ) ( -128 -128 16 ) ( -128 128 16 ) top 16 8 90 1 1\n"
        "( 128 128 16 ) ( -128 128 16 ) ( -128 128 0 ) base 0 0 0 1 1\n"
        "( 128 128 0 ) ( 128 -128 0 ) ( 128 -128 16 ) base 0 0 0 1 1\n"
        "}\n}\n";
    r3_load_params p = params_with_resolver();
    p.scale = 1.0f;
    r3_map map;
    int ok = r3_load_map(&map, text, sizeof text - 1, &p);
    CHECK(ok, "Quake-format map loads: %s", p.error);
    if (!ok) return;
    /* qbsp: floor axes (1,0,0)/(0,-1,0) rotated 90 -> s = y + 16, t = x + 8; map (128, -128, 16) -> u -1.75, v 2.125 */
    int top = material_mesh(&map.model, "top");
    const r3_vertex *v = top >= 0 ? find_vertex(&map.model.meshes[top], r3_vec3_make(128.0f, 16.0f, 128.0f)) : NULL;
    CHECK(v && close_to(v->u, -1.75f, 1e-5f) && close_to(v->v, 2.125f, 1e-5f), "Quake texture rotation (u %g v %g)", v ? v->u : 0, v ? v->v : 0);
    r3_map_free(&map);
}

static void test_map_trenchbroom(const char *assets)
{
    char path[512];
    size_t size;
    snprintf(path, sizeof path, "%s/trenchbroom_box.map", assets);
    char *brush = read_file(path, &size);
    CHECK(brush != NULL, "read %s", path);
    if (!brush) return;
    /* the file is one bare brush (Quake 3 face lines with trailing flags); wrap it in a worldspawn */
    text_buffer t = { NULL, 0, 0 };
    put(&t, "{\n\"classname\" \"worldspawn\"\n%s\n}\n", brush);
    r3_load_params p = params_with_resolver();
    r3_map map;
    int ok = r3_load_map(&map, t.text, t.size, &p);
    CHECK(ok, "TrenchBroom brush loads: %s", p.error);
    if (ok) {
        /* x -64..64, y -64..192, z 64..80 -> engine x -2..2, y 2..2.5, z -6..2 */
        CHECK(map.model.triangle_count == 12 && map.model.vertex_count == 24, "six quads (%d triangles)", map.model.triangle_count);
        CHECK(vec_close(map.model.bounds_min, r3_vec3_make(-2, 2, -6), 1e-6f) && vec_close(map.model.bounds_max, r3_vec3_make(2, 2.5f, 2), 1e-6f),
              "TrenchBroom box bounds");
        int total, inverted = count_inverted(&map.model, &total);
        CHECK(inverted == 0, "TrenchBroom box faces outward (%d of %d inverted)", inverted, total);
        int top = material_mesh(&map.model, "mtrl/turf-green-small");
        CHECK(top >= 0 && vec_close(map.model.meshes[top].vertices[0].normal, r3_vec3_make(0, 1, 0), 1e-6f), "top face normal is +Y");
        r3_map_free(&map);
    }
    free(t.text);
    free(brush);
}

/* ---- IQM ---- */

typedef struct { uint8_t *data; size_t size, capacity; } bytes;

static void put_bytes(bytes *b, const void *data, size_t n)
{
    if (b->size + n > b->capacity) { b->capacity = (b->size + n) * 2; b->data = (uint8_t *)realloc(b->data, b->capacity); }
    memcpy(b->data + b->size, data, n);
    b->size += n;
}
static void put_u32(bytes *b, uint32_t v) { uint8_t p[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) }; put_bytes(b, p, 4); }
static void put_f32(bytes *b, float f) { uint32_t v; memcpy(&v, &f, 4); put_u32(b, v); }
static void put_u16(bytes *b, uint16_t v) { uint8_t p[2] = { (uint8_t)v, (uint8_t)(v >> 8) }; put_bytes(b, p, 2); }
static void set_u32(bytes *b, size_t at, uint32_t v) { for (int i = 0; i < 4; i++) b->data[at + (size_t)i] = (uint8_t)(v >> (8 * i)); }

typedef struct { float t[3], q[4], s[3]; } joint_pose;

/*
 * A square bar along +Z (IQM is Z up) from 0 to 2, two joints: root at the origin, "upper" at z = 1.
 * Animations: "bend" (2 frames, 1 fps, no loop) turns "upper" 90 degrees about +X;
 *             "spin" (4 frames, 4 fps, loop) turns the root about +Z in 90 degree steps.
 * Written as the IQM exporter writes files: little-endian, triangles clockwise seen from outside.
 */
static bytes make_bar_iqm(const joint_pose *bind0, const joint_pose *bind1, int animated)
{
    bytes b = { NULL, 0, 0 };
    const float h = 0.1f;
    const char text[] = "\0bar\0metal\0root\0upper\0bend\0spin\0";
    enum { T_BAR = 1, T_METAL = 5, T_ROOT = 11, T_UPPER = 16, T_BEND = 22, T_SPIN = 27 };
    const int rings = 5, vertex_count = rings * 4;
    float positions[20][3], normals[20][3], uvs[20][2];
    uint8_t indexes[20][4], weights[20][4];
    for (int r = 0; r < rings; r++)
        for (int k = 0; k < 4; k++) {
            int v = r * 4 + k;
            float sx = (k == 0 || k == 3) ? h : -h, sy = (k < 2) ? h : -h; /* (+,+) (-,+) (-,-) (+,-): counter-clockwise from +Z */
            positions[v][0] = sx; positions[v][1] = sy; positions[v][2] = r * 0.5f;
            normals[v][0] = sx / (h * 1.41421356f); normals[v][1] = sy / (h * 1.41421356f); normals[v][2] = 0.0f;
            uvs[v][0] = k * 0.25f; uvs[v][1] = r * 0.25f;
            memset(indexes[v], 0, 4); memset(weights[v], 0, 4);
            if (r <= 1) weights[v][0] = 255;
            else if (r == 2) { indexes[v][1] = 1; weights[v][0] = 128; weights[v][1] = 127; }
            else { indexes[v][0] = 1; weights[v][0] = 255; }
        }
    uint32_t triangles[40][3];
    int triangle_count = 0;
    for (int r = 0; r + 1 < rings; r++)
        for (int k = 0; k < 4; k++) {
            uint32_t a = (uint32_t)(r * 4 + k), c = (uint32_t)(r * 4 + (k + 1) % 4), d = a + 4, e = c + 4;
            /* counter-clockwise from outside would be a c e, a e d: write them reversed */
            triangles[triangle_count][0] = e; triangles[triangle_count][1] = c; triangles[triangle_count][2] = a; triangle_count++;
            triangles[triangle_count][0] = d; triangles[triangle_count][1] = e; triangles[triangle_count][2] = a; triangle_count++;
        }
    /* caps: counter-clockwise from outside is 0 3 2 / 0 2 1 (bottom, seen from -Z) and 16 17 18 / 16 18 19; reversed */
    triangles[triangle_count][0] = 2; triangles[triangle_count][1] = 3; triangles[triangle_count][2] = 0; triangle_count++;
    triangles[triangle_count][0] = 1; triangles[triangle_count][1] = 2; triangles[triangle_count][2] = 0; triangle_count++;
    triangles[triangle_count][0] = 18; triangles[triangle_count][1] = 17; triangles[triangle_count][2] = 16; triangle_count++;
    triangles[triangle_count][0] = 19; triangles[triangle_count][1] = 18; triangles[triangle_count][2] = 16; triangle_count++;

    /* frames: root (qz, qw), upper (qx, qw) */
    const float c45 = 0.70710678f;
    float frame_values[6][4] = {
        { 0, 1, 0, 1 }, { 0, 1, c45, c45 },                                     /* bend */
        { 0, 1, 0, 1 }, { c45, c45, 0, 1 }, { 1, 0, 0, 1 }, { c45, -c45, 0, 1 } /* spin */
    };
    int frame_count = animated ? 6 : 0;
    float offset[4] = { 0.0f, -c45, 0.0f, c45 }, step[4] = { 1.0f / 65535, (1.0f + c45) / 65535, c45 / 65535, (1.0f - c45) / 65535 };

    for (int i = 0; i < 124; i++) put_bytes(&b, "", 1);
    memcpy(b.data, "INTERQUAKEMODEL", 16);
    set_u32(&b, 16, 2);
    size_t at;
    at = b.size; put_bytes(&b, text, sizeof text); set_u32(&b, 28, sizeof text); set_u32(&b, 32, (uint32_t)at);
    at = b.size; set_u32(&b, 36, 1); set_u32(&b, 40, (uint32_t)at);
    put_u32(&b, T_BAR); put_u32(&b, T_METAL); put_u32(&b, 0); put_u32(&b, (uint32_t)vertex_count); put_u32(&b, 0); put_u32(&b, (uint32_t)triangle_count);
    size_t arrays_at = b.size;
    set_u32(&b, 44, 5); set_u32(&b, 48, (uint32_t)vertex_count); set_u32(&b, 52, (uint32_t)arrays_at);
    for (int i = 0; i < 5 * 5; i++) put_u32(&b, 0);
    struct { uint32_t type, format, size; const void *data; size_t bytes; } va[5] = {
        { 0, 7, 3, positions, sizeof positions }, { 1, 7, 2, uvs, sizeof uvs }, { 2, 7, 3, normals, sizeof normals },
        { 4, 1, 4, indexes, sizeof indexes }, { 5, 1, 4, weights, sizeof weights } };
    for (int i = 0; i < 5; i++) {
        at = b.size;
        if (va[i].format == 7) for (size_t k = 0; k < va[i].bytes / 4; k++) put_f32(&b, ((const float *)va[i].data)[k]);
        else put_bytes(&b, va[i].data, va[i].bytes);
        set_u32(&b, arrays_at + (size_t)i * 20, va[i].type);
        set_u32(&b, arrays_at + (size_t)i * 20 + 8, va[i].format);
        set_u32(&b, arrays_at + (size_t)i * 20 + 12, va[i].size);
        set_u32(&b, arrays_at + (size_t)i * 20 + 16, (uint32_t)at);
    }
    at = b.size; set_u32(&b, 56, (uint32_t)triangle_count); set_u32(&b, 60, (uint32_t)at);
    for (int i = 0; i < triangle_count; i++) for (int k = 0; k < 3; k++) put_u32(&b, triangles[i][k]);
    at = b.size; set_u32(&b, 68, 2); set_u32(&b, 72, (uint32_t)at);
    const joint_pose *binds[2] = { bind0, bind1 };
    for (int j = 0; j < 2; j++) {
        put_u32(&b, j == 0 ? T_ROOT : T_UPPER);
        put_u32(&b, j == 0 ? 0xFFFFFFFFu : 0u);
        for (int k = 0; k < 3; k++) put_f32(&b, binds[j]->t[k]);
        for (int k = 0; k < 4; k++) put_f32(&b, binds[j]->q[k]);
        for (int k = 0; k < 3; k++) put_f32(&b, binds[j]->s[k]);
    }
    if (animated) {
        at = b.size; set_u32(&b, 76, 2); set_u32(&b, 80, (uint32_t)at);
        for (int j = 0; j < 2; j++) {
            put_u32(&b, j == 0 ? 0xFFFFFFFFu : 0u);
            put_u32(&b, j == 0 ? (1u << 5 | 1u << 6) : (1u << 3 | 1u << 6));
            float base[10] = { 0, 0, j == 0 ? 0.0f : 1.0f, 0, 0, 0, 0, 1, 1, 1 };
            float scale[10] = { 0 };
            if (j == 0) { base[5] = offset[0]; base[6] = offset[1]; scale[5] = step[0]; scale[6] = step[1]; }
            else { base[3] = offset[2]; base[6] = offset[3]; scale[3] = step[2]; scale[6] = step[3]; }
            for (int k = 0; k < 10; k++) put_f32(&b, base[k]);
            for (int k = 0; k < 10; k++) put_f32(&b, scale[k]);
        }
        at = b.size; set_u32(&b, 84, 2); set_u32(&b, 88, (uint32_t)at);
        put_u32(&b, T_BEND); put_u32(&b, 0); put_u32(&b, 2); put_f32(&b, 1.0f); put_u32(&b, 0);
        put_u32(&b, T_SPIN); put_u32(&b, 2); put_u32(&b, 4); put_f32(&b, 4.0f); put_u32(&b, 1);
        at = b.size; set_u32(&b, 92, (uint32_t)frame_count); set_u32(&b, 96, 4); set_u32(&b, 100, (uint32_t)at);
        for (int f = 0; f < frame_count; f++)
            for (int c = 0; c < 4; c++) put_u16(&b, (uint16_t)lrintf((frame_values[f][c] - offset[c]) / step[c]));
    }
    set_u32(&b, 20, (uint32_t)b.size);
    return b;
}

static const r3_vertex *instance_vertex(const r3_skin_instance *instance, const r3_skin *skin, r3_vec3 bind_position)
{
    const r3_mesh *mesh = &skin->model.meshes[0];
    for (int i = 0; i < mesh->vertex_count; i++)
        if (vec_close(mesh->vertices[i].position, bind_position, 1e-5f)) return &instance->meshes[0].vertices[i];
    return NULL;
}

static void test_iqm(const char *out)
{
    joint_pose root = { { 0, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1 } }, upper = { { 0, 0, 1 }, { 0, 0, 0, 1 }, { 1, 1, 1 } };
    bytes file = make_bar_iqm(&root, &upper, 1);
    r3_load_params p = params_with_resolver();
    r3_skin skin;
    int ok = r3_load_iqm(&skin, file.data, file.size, &p);
    CHECK(ok, "IQM loads: %s", p.error);
    if (!ok) { free(file.data); return; }
    CHECK(skin.joint_count == 2 && skin.joint_parents[0] == -1 && skin.joint_parents[1] == 0, "joints and parents");
    CHECK(strcmp(skin.joint_names[1], "upper") == 0, "joint name");
    CHECK(skin.animation_count == 2 && r3_skin_find_animation(&skin, "spin") == 1 && skin.animations[1].loop, "animations");
    CHECK(strcmp(skin.model.materials[0].texture_file, "metal") == 0, "material string");
    CHECK(skin.model.triangle_count == 36 && skin.model.vertex_count == 20, "geometry (%d triangles)", skin.model.triangle_count);
    /* Z up -> Y up: the bar stands from y 0 to 2 */
    CHECK(close_to(skin.model.bounds_min.y, 0, 1e-6f) && close_to(skin.model.bounds_max.y, 2, 1e-6f), "converted to Y up");
    int total, inverted = count_inverted(&skin.model, &total);
    CHECK(inverted == 0, "clockwise IQM triangles become counter-clockwise (%d of %d inverted)", inverted, total);
    int weight_sum_ok = 1;
    for (int v = 0; v < skin.model.vertex_count; v++) {
        const uint8_t *w = skin.blend_weights + v * 4;
        weight_sum_ok &= w[0] + w[1] + w[2] + w[3] == 255;
    }
    CHECK(weight_sum_ok, "weights sum to 255");

    r3_skin_instance instance;
    CHECK(r3_skin_instance_init(&instance, &skin), "instance");
    const r3_vec3 tip = r3_vec3_make(0.1f, 2.0f, -0.1f);   /* file (0.1, 0.1, 2) */
    const r3_vec3 foot = r3_vec3_make(0.1f, 0.0f, -0.1f);  /* file (0.1, 0.1, 0) */

    r3_skin_sample(&instance, -1, 0.0f);
    r3_skin_apply(&instance);
    const r3_vertex *v = instance_vertex(&instance, &skin, tip);
    CHECK(v && vec_close(v->position, tip, 1e-5f), "bind pose leaves the tip");

    /* bend, end: upper turns 90 degrees about file +X around (0,0,1): file (0.1, 0.1, 2) -> (0.1, -1, 1.1)
       -> engine (0.1, 1.1, 1) */
    r3_skin_sample(&instance, 0, 5.0f);
    r3_skin_apply(&instance);
    v = instance_vertex(&instance, &skin, tip);
    CHECK(v && vec_close(v->position, r3_vec3_make(0.1f, 1.1f, 1.0f), 2e-4f), "bend: tip at (%g %g %g)", v ? v->position.x : 0,
          v ? v->position.y : 0, v ? v->position.z : 0);
    CHECK(v && vec_close(v->normal, r3_vec3_make(0.70710678f, 0.70710678f, 0.0f), 2e-4f), "bend: normal rotated with the joint");
    const r3_vertex *f = instance_vertex(&instance, &skin, foot);
    CHECK(f && vec_close(f->position, foot, 1e-5f), "bend: root-weighted vertex stays");
    /* the bounds follow the pose, or the bent tip could be culled while on screen */
    for (int m = 0; m < instance.skin->model.mesh_count; m++) {
        const r3_mesh *mesh = &instance.meshes[m];
        int inside = mesh->bounds_radius > 0.0f;
        for (int i = 0; i < mesh->vertex_count; i++) {
            r3_vec3 d = r3_vec3_make(mesh->vertices[i].position.x - mesh->bounds_center.x,
                                     mesh->vertices[i].position.y - mesh->bounds_center.y,
                                     mesh->vertices[i].position.z - mesh->bounds_center.z);
            if (sqrtf(d.x * d.x + d.y * d.y + d.z * d.z) > mesh->bounds_radius) inside = 0;
        }
        CHECK(inside, "bend: mesh %d's bounds hold the posed vertices", m);
    }

    /* spin at 0.25 s = frame 1: root turned 90 degrees about file +Z: (0.1, 0.1, 0) -> (-0.1, 0.1, 0) -> engine (-0.1, 0, -0.1) */
    r3_skin_sample(&instance, 1, 0.25f);
    r3_skin_apply(&instance);
    f = instance_vertex(&instance, &skin, foot);
    CHECK(f && vec_close(f->position, r3_vec3_make(-0.1f, 0.0f, -0.1f), 2e-4f), "spin: 90 degrees");
    /* looping: 1.25 s is the same as 0.25 s */
    r3_skin_sample(&instance, 1, 1.25f);
    r3_skin_apply(&instance);
    CHECK(f && vec_close(f->position, r3_vec3_make(-0.1f, 0.0f, -0.1f), 2e-4f), "spin loops");
    /* half way between frames is a blend: the point moves off the bind position but stays near the circle */
    r3_skin_sample(&instance, 1, 0.125f);
    r3_skin_apply(&instance);
    CHECK(f && !vec_close(f->position, foot, 1e-3f) && !vec_close(f->position, r3_vec3_make(-0.1f, 0.0f, -0.1f), 1e-3f), "spin interpolates");

    /* render the bend at four moments */
    ensure_scratch(skin.model.max_vertex_count);
    r3_context ctx;
    image im = image_make(4);
    for (int i = 0; i < 4; i++) {
        r3_skin_sample(&instance, 0, i / 3.0f);
        r3_skin_apply(&instance);
        setup_view(&ctx, r3_vec3_make(-1, 0, -1), r3_vec3_make(1, 2, 1), 1.2f, 0.3f, 2.2f);
        draw_meshes(&ctx, instance.meshes, skin.model.mesh_count);
        image_put_view(&im, i);
    }
    image_save(&im, out, "iqm_bend.bmp");
    r3_skin_instance_free(&instance);
    r3_skin_free(&skin);
    free(file.data);

    /* with a normal map the instance carries tangents and turns them with the bones */
    {
        static const int8_t flat_xyz[12] = { 0, 0, 127, 0, 0, 127, 0, 0, 127, 0, 0, 127 };
        static const r3_normal_map flat = { flat_xyz, 1, 1, 0 };
        normal_map_for_resolver = &flat;
        r3_load_params bumped = params_with_resolver();
        bytes again = make_bar_iqm(&root, &upper, 1);
        r3_skin skin2;
        ok = r3_load_iqm(&skin2, again.data, again.size, &bumped);
        normal_map_for_resolver = NULL;
        CHECK(ok && skin2.model.meshes[0].tangents, "IQM mesh gets tangents with a normal map");
        if (ok) {
            r3_skin_instance turned;
            CHECK(r3_skin_instance_init(&turned, &skin2) && turned.tangents, "instance has its own tangents");
            r3_skin_sample(&turned, 0, 5.0f);
            r3_skin_apply(&turned);
            int perpendicular = 1, unit = 1, moved = 0;
            for (int i = 0; i < skin2.model.vertex_count; i++) {
                /* vertices on one bone turn rigidly; blended ones (ring 2) shrink, as their normals do, and
                   r3_draw_mesh renormalizes both - so check the rigid ones */
                if (skin2.blend_weights[i * 4] != 255) continue;
                const float *t = turned.tangents + i * 4, *bind_t = skin2.model.meshes[0].tangents + i * 4;
                r3_vec3 n = turned.vertices[i].normal;
                perpendicular &= fabsf(t[0] * n.x + t[1] * n.y + t[2] * n.z) < 1e-3f;
                unit &= fabsf(t[0] * t[0] + t[1] * t[1] + t[2] * t[2] - 1.0f) < 1e-3f;
                moved |= fabsf(t[1] - bind_t[1]) > 0.5f || fabsf(t[2] - bind_t[2]) > 0.5f;
            }
            CHECK(perpendicular && unit && moved, "skinned tangents turn with the bend and stay on the surface "
                  "(perpendicular %d, unit %d, moved %d)", perpendicular, unit, moved);
            r3_skin_instance_free(&turned);
            r3_skin_free(&skin2);
        }
        free(again.data);
    }

    /* a bind pose that is not identity: frame values equal to the bind must give back the bind mesh */
    const float s15 = 0.25881905f, c15 = 0.96592583f, s10 = 0.17364818f, c10 = 0.98480775f;
    joint_pose root2 = { { 0.5f, -0.25f, 0.1f }, { 0, 0, s15, c15 }, { 1, 1, 1 } };
    joint_pose upper2 = { { 0, 0, 1 }, { 0, s10, 0, c10 }, { 1.5f, 1.5f, 1.5f } };
    file = make_bar_iqm(&root2, &upper2, 0);
    ok = r3_load_iqm(&skin, file.data, file.size, &p);
    CHECK(ok, "IQM with posed bind loads: %s", p.error);
    if (ok) {
        r3_skin_instance_init(&instance, &skin);
        r3_skin_sample(&instance, -1, 0.0f);
        r3_skin_apply(&instance);
        int same = 1;
        for (int i = 0; i < skin.model.vertex_count; i++)
            same &= vec_close(instance.vertices[i].position, skin.model.meshes[0].vertices[i].position, 1e-6f);
        CHECK(same, "bind pose sample is the identity");
        r3_skin_instance_free(&instance);
        r3_skin_free(&skin);
    }
    free(file.data);
}

/* A real exporter file, e.g. mrfixit.iqm from https://github.com/lsalzman/iqm/tree/master/demo
   (75 joints, 101 frames). Its own normals are the measuring stick for the triangle order. */
static void test_iqm_file(const char *path, const char *out)
{
    size_t size;
    char *data = read_file(path, &size);
    CHECK(data != NULL, "read %s", path);
    if (!data) return;
    r3_load_params p = params_with_resolver();
    r3_skin skin;
    int ok = r3_load_iqm(&skin, data, size, &p);
    CHECK(ok, "%s loads: %s", path, p.error);
    if (ok) {
        int total, inverted = count_inverted(&skin.model, &total);
        printf("  %s: %d meshes, %d vertices, %d triangles, %d joints, %d animations, %d frames; %d/%d triangles against their normals\n",
               path, skin.model.mesh_count, skin.model.vertex_count, skin.model.triangle_count, skin.joint_count,
               skin.animation_count, skin.frame_count, inverted, total);
        CHECK(inverted * 100 < total, "IQM triangle order agrees with the exporter's normals (%d of %d inverted)", inverted, total);
        /* Z up -> Y up: a standing character is taller in Y than in X */
        CHECK(skin.model.bounds_max.y - skin.model.bounds_min.y > skin.model.bounds_max.x - skin.model.bounds_min.x, "stands up in Y");

        r3_skin_instance instance;
        CHECK(r3_skin_instance_init(&instance, &skin), "instance");
        ensure_scratch(skin.model.max_vertex_count);
        r3_context ctx;
        image im = image_make(4);
        float length = skin.animation_count ? skin.animations[0].frame_count / skin.animations[0].framerate : 0.0f;
        for (int i = 0; i < 4; i++) {
            r3_skin_sample(&instance, i == 0 ? -1 : 0, length * (float)(i - 1) / 3.0f);
            r3_skin_apply(&instance);
            setup_view(&ctx, skin.model.bounds_min, skin.model.bounds_max, 0.7f, 0.15f, 1.5f);
            draw_meshes(&ctx, instance.meshes, skin.model.mesh_count);
            image_put_view(&im, i);
        }
        image_save(&im, out, "iqm_file.bmp");
        r3_skin_instance_free(&instance);
        r3_skin_free(&skin);
    }
    free(data);
}

/* ---- robustness ---- */

static uint32_t rng_state = 12345u;
static uint32_t rng(void) { rng_state ^= rng_state << 13; rng_state ^= rng_state >> 17; rng_state ^= rng_state << 5; return rng_state; }

static void draw_small(const r3_mesh *meshes, int count, int max_vertices, r3_vec3 low, r3_vec3 high)
{
    if (max_vertices > 70000) return;
    ensure_scratch(max_vertices);
    r3_context ctx;
    setup_view(&ctx, low, high, 0.5f, 0.3f, 2.0f);
    draw_meshes(&ctx, meshes, count);
}

static int load_any(int kind, const uint8_t *data, size_t size)
{
    r3_load_params p = params_with_resolver();
    int ok = 0;
    texture_count = 0;
    if (kind == 0) {
        r3_model m;
        ok = r3_load_obj(&m, (const char *)data, size, cube_mtl, sizeof cube_mtl - 1, &p);
        if (ok) { draw_small(m.meshes, m.mesh_count, m.max_vertex_count, m.bounds_min, m.bounds_max); r3_model_free(&m); }
    } else if (kind == 1) {
        r3_model m;
        ok = r3_load_obj(&m, cube_obj, sizeof cube_obj - 1, (const char *)data, size, &p);
        if (ok) r3_model_free(&m);
    } else if (kind == 2) {
        r3_map m;
        ok = r3_load_map(&m, (const char *)data, size, &p);
        if (ok) {
            r3_vec3 point;
            for (int e = 0; e < m.entity_count; e++) r3_map_point(&m, &m.entities[e], "origin", &point);
            draw_small(m.model.meshes, m.model.mesh_count, m.model.max_vertex_count, m.model.bounds_min, m.model.bounds_max);
            r3_map_free(&m);
        }
    } else {
        r3_skin s;
        ok = r3_load_iqm(&s, data, size, &p);
        if (ok) {
            r3_skin_instance instance;
            if (r3_skin_instance_init(&instance, &s)) {
                for (int a = -1; a < s.animation_count; a++) {
                    r3_skin_sample(&instance, a, 0.37f);
                    r3_skin_apply(&instance);
                }
                draw_small(instance.meshes, s.model.mesh_count, s.model.max_vertex_count, s.model.bounds_min, s.model.bounds_max);
                r3_skin_instance_free(&instance);
            }
            r3_skin_free(&s);
        }
    }
    if (!ok) CHECK(p.error[0] != '\0', "a failed load explains itself (kind %d)", kind);
    return ok;
}

static void fuzz(const char *name, int kind, const uint8_t *data, size_t size, int iterations)
{
    static const char interesting[] = "(){}[]\"/ -+0123456789.eE\n\r\t/fvtnusemtl";
    int loaded = 0, attempts = 0;
    /* every prefix: truncated files */
    for (size_t n = 0; n <= size; n += 1 + size / 2000) {
        uint8_t *copy = (uint8_t *)malloc(n ? n : 1);
        memcpy(copy, data, n);
        loaded += load_any(kind, copy, n);
        attempts++;
        free(copy);
    }
    /* random corruption: bytes, interesting characters, and (binary) extreme 32-bit fields */
    for (int i = 0; i < iterations; i++) {
        uint8_t *copy = (uint8_t *)malloc(size);
        memcpy(copy, data, size);
        int edits = 1 + (int)(rng() % 8);
        for (int e = 0; e < edits; e++) {
            size_t at = rng() % size;
            uint32_t mode = rng() % 4;
            if (mode == 0) copy[at] = (uint8_t)rng();
            else if (mode == 1) copy[at] = (uint8_t)interesting[rng() % (sizeof interesting - 1)];
            else if (mode == 2 && at + 4 <= size) {
                static const uint32_t extremes[] = { 0, 1, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0xFFFF, 0x10000 };
                uint32_t v = extremes[rng() % 7];
                if (rng() & 1) v = (uint32_t)size - (rng() % 64);
                at &= ~(size_t)3;
                if (at + 4 <= size) for (int k = 0; k < 4; k++) copy[at + (size_t)k] = (uint8_t)(v >> (8 * k));
            } else copy[at] ^= (uint8_t)(1u << (rng() % 8));
        }
        loaded += load_any(kind, copy, size);
        attempts++;
        free(copy);
    }
    printf("  fuzz %-10s %6d inputs, %6d still loaded, none crashed\n", name, attempts, loaded);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: test_models <assets folder> <output folder> [fuzz iterations] [real .iqm file]\n");
        return 2;
    }
    const char *assets = argv[1], *out = argv[2];
    int iterations = argc > 3 ? atoi(argv[3]) : 3000;

    /* a comma-decimal locale must not change number parsing */
    const char *locale = setlocale(LC_NUMERIC, "hu-HU");
    if (!locale) locale = setlocale(LC_NUMERIC, "hu_HU.UTF-8");
    printf("locale: %s, decimal point '%s'\n", locale ? locale : "(none)", localeconv()->decimal_point);

    printf("OBJ\n");
    test_obj_cube(out);
    test_obj_file(assets, out, "suzanne.obj", NULL, "obj_suzanne.bmp");
    printf("MAP\n");
    test_map_trenchbroom(assets);
    test_map_quake_format();
    test_map_room(out);
    test_map_subdivide();
    printf("IQM\n");
    test_iqm(out);
    if (argc > 4) test_iqm_file(argv[4], out);
    else printf("  (no real IQM file given: pass one as the fourth argument, e.g. mrfixit.iqm)\n");

    if (iterations > 0) {
        printf("robustness\n");
        size_t room_size;
        char *room = room_map(&room_size);
        joint_pose root_joint = { { 0, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1 } }, upper = { { 0, 0, 1 }, { 0, 0, 0, 1 }, { 1, 1, 1 } };
        bytes iqm = make_bar_iqm(&root_joint, &upper, 1);
        fuzz("obj", 0, (const uint8_t *)cube_obj, sizeof cube_obj - 1, iterations);
        fuzz("mtl", 1, (const uint8_t *)cube_mtl, sizeof cube_mtl - 1, iterations);
        fuzz("map", 2, (const uint8_t *)room, room_size, iterations);
        fuzz("iqm", 3, iqm.data, iqm.size, iterations * 3);
        free(room);
        free(iqm.data);
    }
    free(scratch);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
