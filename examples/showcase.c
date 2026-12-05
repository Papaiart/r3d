/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * The README pictures: a level loaded from a Quake .map (examples/assets/showcase.map) with normal-mapped
 * walls and floor, an alpha-cut grate, glass, Blender's Suzanne from an OBJ, a crate casting a stencil shadow,
 * fire, smoke and sparks, and the UI on top.
 *
 *   showcase <repository root> <output folder>
 *
 * Writes hero.bmp, normal_maps.bmp and ui.bmp, and prints how long a frame takes.
 */
#include "r3d.h"
#include "r3d_model.h"
#include "r3d_particles.h"
#include "r3d_ui.h"
#include "../support/r3d_bmp.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define WIDTH 480
#define HEIGHT 270

static uint16_t color[WIDTH * HEIGHT], depth[WIDTH * HEIGHT];
static uint8_t stencil[WIDTH * HEIGHT];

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
    if (data) { data[length] = '\0'; *size = (size_t)length; }
    return data;
}

/* ---- procedural textures with height maps for the normal maps ---- */

static uint32_t noise_state = 1;
static int noise(void) { noise_state = noise_state * 1103515245u + 12345u; return (int)((noise_state >> 16) & 255); }

typedef struct {
    uint16_t texels[64 * 64];
    uint8_t height[64 * 64], alpha[64 * 64];
    int8_t xyz[64 * 64 * 3];
    r3_texture texture;
    r3_normal_map normals;
} surface;

static surface bricks, tiles, stone, grate, wood;

static void finish(surface *s, int bits, float strength, int with_alpha)
{
    s->texture.texels = s->texels;
    s->texture.width_bits = s->texture.height_bits = (uint8_t)bits;
    s->texture.alpha = with_alpha ? s->alpha : NULL;
    if (strength > 0.0f) r3_normal_map_from_height(&s->normals, s->xyz, s->height, bits, bits, strength);
}

static void make_surfaces(void)
{
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int i = y * 64 + x, grain = noise() & 31;
            /* bricks: 32 x 16 with half-brick offsets, bevelled */
            int row = y / 16, bx = (x + (row & 1) * 16) % 32, by = y % 16;
            int mortar = by < 2 || bx < 2, bevel = by < 4 || bx < 4 || by > 13 || bx > 29;
            bricks.height[i] = (uint8_t)(mortar ? 10 : bevel ? 150 + grain / 2 : 200 + grain / 2);
            bricks.texels[i] = mortar ? r3_rgb565(170, 165, 150) : r3_rgb565(150 + grain, 70 + grain / 2, 52 + (row * 7 % 20));
            /* floor tiles: 32 x 32, grout lines */
            int tx = x % 32, ty = y % 32, grout = tx < 2 || ty < 2;
            int shade = ((x / 32 + y / 32) & 1) ? 20 : 0;
            tiles.height[i] = (uint8_t)(grout ? 0 : 180 + grain / 4);
            tiles.texels[i] = grout ? r3_rgb565(60, 58, 55) : r3_rgb565(150 + shade + grain / 2, 145 + shade + grain / 2, 135 + shade + grain / 2);
            /* stone blocks: 64 x 21-ish courses */
            int course = y / 21, sx = (x + course * 24) % 64, sy = y % 21;
            int joint = sy < 2 || sx < 2;
            stone.height[i] = (uint8_t)(joint ? 20 : 170 + (noise() & 63));
            stone.texels[i] = joint ? r3_rgb565(70, 70, 72) : r3_rgb565(120 + grain, 118 + grain, 112 + grain);
            /* crate planks */
            int plank = (y / 16) & 1, edge = x < 3 || x > 60 || y < 3 || y > 60, seam = y % 16 == 0;
            wood.height[i] = (uint8_t)(edge ? 255 : seam ? 40 : 150 + (noise() & 31));
            wood.texels[i] = edge ? r3_rgb565(90, 62, 36) : r3_rgb565(150 + grain + plank * 15, 104 + grain / 2, 58);
            /* grate: bars every 8 texels, the rest see-through */
            int bar = (x % 16) < 3 || (y % 16) < 3;
            grate.texels[i] = r3_rgb565(95 + grain, 100 + grain, 110 + grain);
            grate.alpha[i] = bar ? 255 : 0;
            grate.height[i] = bar ? 255 : 0;
        }
    finish(&bricks, 6, 3.0f, 0);
    finish(&tiles, 6, 2.0f, 0);
    finish(&stone, 6, 2.0f, 0);
    finish(&wood, 6, 2.5f, 0);
    finish(&grate, 6, 3.0f, 1);
}

static uint16_t glass_texels[4] = { 0x7DDF, 0x7DDF, 0x7DDF, 0x7DDF }, copper_texels[4] = { 0xD48A, 0xD48A, 0xD48A, 0xD48A };
static r3_texture glass = { glass_texels, 1, 1, NULL, 0 }, copper = { copper_texels, 1, 1, NULL, 0 };

static const r3_texture *resolve(void *user, r3_material *m)
{
    (void)user;
    const char *n = m->name;
    if (strcmp(n, "wall/brick") == 0) { m->normal_map = &bricks.normals; return &bricks.texture; }
    if (strcmp(n, "floor/tiles") == 0) { m->normal_map = &tiles.normals; return &tiles.texture; }
    if (strcmp(n, "pillar/stone") == 0) { m->normal_map = &stone.normals; return &stone.texture; }
    if (strcmp(n, "{grate") == 0) { m->normal_map = &grate.normals; return &grate.texture; } /* alpha cut by its name */
    if (strcmp(n, "glass/pane") == 0) { m->blend = R3_BLEND_ALPHA; m->transparency = 130; return &glass; }
    return &copper;
}

/* ---- the crate: a closed cube with adjacency, so it can cast a stencil shadow ---- */

static r3_vertex crate_vertices[24];
static uint16_t crate_indices[36];
static int32_t crate_adjacency[36];
static float crate_tangents[24 * 4];
static r3_mesh crate;

static void make_crate(void)
{
    static const float normals[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const float tangents[6][3] = { { 0, 0, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { -1, 0, 0 } };
    static const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int f = 0; f < 6; f++) {
        r3_vec3 n = r3_vec3_make(normals[f][0], normals[f][1], normals[f][2]);
        r3_vec3 t = r3_vec3_make(tangents[f][0], tangents[f][1], tangents[f][2]);
        r3_vec3 b = r3_vec3_make(n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x);
        for (int c = 0; c < 4; c++) {
            r3_vertex *v = &crate_vertices[f * 4 + c];
            memset(v, 0, sizeof *v);
            float cu = corners[c][0], cv = corners[c][1];
            v->position = r3_vec3_make((n.x + t.x * cu + b.x * cv) * 0.5f, (n.y + t.y * cu + b.y * cv) * 0.5f, (n.z + t.z * cu + b.z * cv) * 0.5f);
            v->normal = n;
            v->u = (cu + 1.0f) * 0.5f;
            v->v = (1.0f - cv) * 0.5f;
        }
        uint16_t base = (uint16_t)(f * 4);
        uint16_t *o = &crate_indices[f * 6];
        o[0] = base; o[1] = (uint16_t)(base + 1); o[2] = (uint16_t)(base + 2);
        o[3] = base; o[4] = (uint16_t)(base + 2); o[5] = (uint16_t)(base + 3);
    }
    memset(&crate, 0, sizeof crate);
    crate.vertices = crate_vertices;
    crate.indices = crate_indices;
    crate.vertex_count = 24;
    crate.triangle_count = 12;
    crate.texture = &wood.texture;
    r3_mesh_build_adjacency(&crate, crate_adjacency);
    r3_mesh_build_tangents(&crate, crate_tangents);
    crate.normal_map = &wood.normals;
    crate.tangents = crate_tangents;
}

/* ---- the scene ---- */

typedef struct {
    r3_map map;
    r3_model suzanne;
    r3_mat4 suzanne_matrix, crate_matrix;
    r3_vec3 eye, target;
    r3_light lights[4];
    int light_count;
    r3_emitter fire, smoke, sparks;
    r3_clip_vertex *scratch;
    int scratch_capacity;
    r3_vertex_light *baked; /* the static meshes' light under the scene's own lights: see bake_lighting */
    r3_vertex_light crate_light[24];
} scene;

static r3_particle fire_p[500], smoke_p[300], spark_p[300];
static r3_sprite fire_s[500], smoke_s[300], spark_s[300];
static uint16_t disc_texels[32 * 32];
static uint8_t disc_alpha[32 * 32];
static r3_texture disc;

static float value_float(const r3_map_entity *e, const char *key, float fallback)
{
    const char *v = r3_map_value(e, key);
    return v ? (float)atof(v) : fallback;
}

static void bake_lighting(scene *s);

static int load_scene(scene *s, const char *root)
{
    char path[512];
    size_t size;
    memset(s, 0, sizeof *s);
    snprintf(path, sizeof path, "%s/examples/assets/showcase.map", root);
    char *text = read_file(path, &size);
    if (!text) { printf("cannot read %s\n", path); return 0; }
    r3_load_params p;
    memset(&p, 0, sizeof p);
    p.resolve_texture = resolve;
    p.subdivide = 32.0f; /* cells of one engine unit: room for the per-vertex lights */
    int ok = r3_load_map(&s->map, text, size, &p);
    free(text);
    if (!ok) { printf("map: %s\n", p.error); return 0; }

    r3_vec3 fire_at = r3_vec3_make(0, 0, 0);
    for (int i = 0; i < s->map.entity_count; i++) {
        const r3_map_entity *e = &s->map.entities[i];
        r3_vec3 at;
        if (!r3_map_point(&s->map, e, "origin", &at)) continue;
        if (strcmp(e->classname, "info_player_start") == 0) {
            s->eye = r3_vec3_make(at.x, at.y + 0.5f, at.z); /* eye height; it looks at the model below */
        } else if (strcmp(e->classname, "light") == 0 && s->light_count < 4) {
            r3_light *l = &s->lights[s->light_count++];
            float rgb[3] = { 1, 1, 1 };
            const char *c = r3_map_value(e, "_color");
            for (int k = 0; c && k < 3; k++) { /* "r g b" */
                char *end;
                double value = strtod(c, &end);
                if (end == c) break;
                rgb[k] = (float)value;
                c = end;
            }
            l->type = R3_LIGHT_POINT;
            l->position = at;
            l->color = r3_vec3_make(rgb[0] * 1.4f, rgb[1] * 1.4f, rgb[2] * 1.4f);
            l->range = value_float(e, "range", 300.0f) * s->map.scale;
        } else if (strcmp(e->classname, "misc_fire") == 0) {
            fire_at = at;
        } else if (strcmp(e->classname, "misc_model") == 0) {
            float k = value_float(e, "scale", 1.0f);
            r3_mat4 t = r3_mat4_translation(at.x, at.y + 1.05f * k, at.z), sc = r3_mat4_scale(k, k, k);
            s->suzanne_matrix = r3_mat4_multiply(&t, &sc);
            s->target = r3_vec3_make(at.x - 1.2f, at.y + 1.0f * k, at.z);
            snprintf(path, sizeof path, "%s/tests/assets/%s", root, r3_map_value(e, "model"));
            char *obj = read_file(path, &size);
            if (!obj) { printf("cannot read %s\n", path); return 0; }
            memset(&p, 0, sizeof p);
            p.resolve_texture = resolve;
            ok = r3_load_obj(&s->suzanne, obj, size, NULL, 0, &p);
            free(obj);
            if (!ok) { printf("obj: %s\n", p.error); return 0; }
        } else if (strcmp(e->classname, "misc_crate") == 0) {
            float side = value_float(e, "size", 32.0f) * s->map.scale;
            r3_mat4 t = r3_mat4_translation(at.x, at.y + side * 0.5f, at.z), sc = r3_mat4_scale(side, side, side);
            r3_mat4 turn = r3_mat4_rotation_y(0.5f), local = r3_mat4_multiply(&turn, &sc);
            s->crate_matrix = r3_mat4_multiply(&t, &local);
        }
    }

    int need = s->map.model.max_vertex_count;
    if (s->suzanne.max_vertex_count > need) need = s->suzanne.max_vertex_count;
    s->scratch_capacity = need * 2;
    s->scratch = (r3_clip_vertex *)malloc((size_t)s->scratch_capacity * sizeof *s->scratch);

    r3_particle_disc(&disc, disc_texels, disc_alpha, 5, 0.0f);
    r3_emitter_desc d;
    memset(&d, 0, sizeof d);
    d.rate = 220.0f;
    d.position = r3_vec3_make(fire_at.x, fire_at.y + 0.1f, fire_at.z);
    d.position_spread = r3_vec3_make(0.25f, 0.0f, 0.25f);
    d.direction = r3_vec3_make(0, 1, 0);
    d.spread = 0.3f; d.speed_min = 1.0f; d.speed_max = 2.0f;
    d.life_min = 0.5f; d.life_max = 1.0f;
    d.gravity = r3_vec3_make(0, 0.8f, 0); d.drag = 0.8f;
    d.size_start = 0.7f; d.size_end = 0.1f;
    d.color_start = r3_vec3_make(1.0f, 0.85f, 0.35f); d.color_end = r3_vec3_make(1.0f, 0.18f, 0.0f);
    d.alpha_start = 1.0f; d.alpha_end = 0.0f;
    d.texture = &disc; d.blend = R3_BLEND_ADD;
    r3_emitter_init(&s->fire, &d, fire_p, fire_s, 500, 21);

    d.rate = 45.0f;
    d.position = r3_vec3_make(fire_at.x, fire_at.y + 1.6f, fire_at.z);
    d.position_spread = r3_vec3_make(0.15f, 0.05f, 0.15f);
    d.spread = 0.35f; d.speed_min = 0.5f; d.speed_max = 0.9f;
    d.life_min = 2.5f; d.life_max = 3.5f;
    d.gravity = r3_vec3_make(0.25f, 0.15f, 0); d.drag = 0.3f;
    d.size_start = 0.5f; d.size_end = 2.0f;
    d.color_start = r3_vec3_make(0.22f, 0.2f, 0.19f); d.color_end = r3_vec3_make(0.38f, 0.38f, 0.4f);
    d.alpha_start = 0.4f; d.alpha_end = 0.0f;
    d.blend = R3_BLEND_ALPHA;
    r3_emitter_init(&s->smoke, &d, smoke_p, smoke_s, 300, 22);

    memset(&d, 0, sizeof d);
    d.position = r3_vec3_make(fire_at.x, fire_at.y + 0.3f, fire_at.z);
    d.position_spread = r3_vec3_make(0.2f, 0.1f, 0.2f);
    d.direction = r3_vec3_make(0.2f, 1, 0.3f);
    d.spread = 0.7f; d.speed_min = 2.5f; d.speed_max = 5.0f;
    d.life_min = 0.6f; d.life_max = 1.4f;
    d.gravity = r3_vec3_make(0, -6.0f, 0);
    d.size_start = 0.09f; d.size_end = 0.04f;
    d.color_start = r3_vec3_make(1.0f, 0.95f, 0.6f); d.color_end = r3_vec3_make(1.0f, 0.45f, 0.1f);
    d.alpha_start = 1.0f; d.alpha_end = 0.4f;
    d.blend = R3_BLEND_ADD;
    r3_emitter_init(&s->sparks, &d, spark_p, spark_s, 300, 23);
    bake_lighting(s);
    return 1;
}

static void simulate(scene *s, float seconds)
{
    for (float t = 0.0f; t < seconds; t += 1.0f / 60.0f) {
        if (fmodf(t, 0.7f) < 1.0f / 60.0f) r3_emitter_burst(&s->sparks, 40);
        r3_emitter_update(&s->fire, 1.0f / 60.0f);
        r3_emitter_update(&s->smoke, 1.0f / 60.0f);
        r3_emitter_update(&s->sparks, 1.0f / 60.0f);
    }
}

/* the scene's lights: a dim moonlight from above, the map's lights, and an extra one if given */
static void set_lights(const scene *s, r3_context *ctx, const r3_light *extra)
{
    ctx->ambient = r3_vec3_make(0.13f, 0.13f, 0.17f);
    ctx->lights[0].type = R3_LIGHT_DIRECTIONAL;
    ctx->lights[0].direction = r3_vec3_normalize(r3_vec3_make(0.4f, -1.0f, -0.5f));
    ctx->lights[0].color = r3_vec3_make(0.22f, 0.24f, 0.32f);
    ctx->light_count = 1;
    for (int i = 0; i < s->light_count; i++) ctx->lights[ctx->light_count++] = s->lights[i];
    if (extra) ctx->lights[ctx->light_count++] = *extra;
}

/* Nothing in the scene moves but the particles, and the lights stay put: the level, the model and the crate are
   lit once here, and every frame after reads that instead of lighting the vertices again. */
static void bake_lighting(scene *s)
{
    r3_context ctx;
    r3_init(&ctx, WIDTH, HEIGHT, color, depth, stencil, s->scratch, s->scratch_capacity);
    set_lights(s, &ctx, NULL);
    r3_mat4 identity = r3_mat4_identity();
    int total = 0;
    for (int i = 0; i < s->map.model.mesh_count; i++) total += s->map.model.meshes[i].vertex_count;
    for (int i = 0; i < s->suzanne.mesh_count; i++) total += s->suzanne.meshes[i].vertex_count;
    s->baked = (r3_vertex_light *)malloc((size_t)total * sizeof *s->baked);
    r3_vertex_light *next = s->baked;
    for (int i = 0; i < s->map.model.mesh_count; i++) {
        r3_mesh *mesh = &s->map.model.meshes[i];
        r3_mesh_bake_lighting(&ctx, mesh, &identity, next);
        mesh->lighting = next;
        next += mesh->vertex_count;
    }
    for (int i = 0; i < s->suzanne.mesh_count; i++) {
        r3_mesh *mesh = &s->suzanne.meshes[i];
        r3_mesh_bake_lighting(&ctx, mesh, &s->suzanne_matrix, next);
        mesh->lighting = next;
        next += mesh->vertex_count;
    }
    r3_mesh_bake_lighting(&ctx, &crate, &s->crate_matrix, s->crate_light);
}

/* opaque scene, shadows, then everything see-through: the order the README describes */
static void render_from(scene *s, r3_context *ctx, int normal_maps, r3_vec3 eye, r3_vec3 target, const r3_light *extra)
{
    r3_init(ctx, WIDTH, HEIGHT, color, depth, stencil, s->scratch, s->scratch_capacity);
    r3_mat4 view = r3_mat4_look_at(eye, target, r3_vec3_make(0, 1, 0));
    r3_set_camera(ctx, &view, 1.05f, 0.05f);
    set_lights(s, ctx, extra);
    r3_clear(ctx, r3_rgb565(10, 12, 20));
    /* the baked light holds for the scene's own lights with normal maps on; any other look lights as it draws */
    const int baked = normal_maps && !extra;

    r3_mat4 identity = r3_mat4_identity();
    const r3_model *world = &s->map.model;
    for (int i = 0; i < world->mesh_count; i++) {
        r3_mesh mesh = world->meshes[i];
        if (mesh.blend != R3_BLEND_OPAQUE) continue;
        if (!normal_maps) mesh.normal_map = NULL;
        if (!baked) mesh.lighting = NULL;
        r3_draw_mesh(ctx, &mesh, &identity);
    }
    for (int i = 0; i < s->suzanne.mesh_count; i++) {
        r3_mesh mesh = s->suzanne.meshes[i];
        if (!baked) mesh.lighting = NULL;
        r3_draw_mesh(ctx, &mesh, &s->suzanne_matrix);
    }
    r3_mesh box = crate;
    if (!normal_maps) box.normal_map = NULL;
    if (baked) box.lighting = s->crate_light;
    r3_draw_mesh(ctx, &box, &s->crate_matrix);

    r3_draw_shadow_volume(ctx, &crate, &s->crate_matrix, &ctx->lights[1], 40.0f); /* the fire's light */
    r3_apply_shadows(ctx);

    r3_emitter_draw(ctx, &s->fire);
    r3_emitter_draw(ctx, &s->sparks);
    /* the smoke is soft and stacks up many layers: half resolution, a quarter of the pixels */
    static uint16_t smoke_buffer[R3_LOWRES_SPRITE_BUFFER(WIDTH, HEIGHT)];
    r3_emitter_draw_lowres(ctx, &s->smoke, smoke_buffer);
    for (int i = 0; i < world->mesh_count; i++) {
        r3_mesh mesh = world->meshes[i];
        if (mesh.blend == R3_BLEND_OPAQUE) continue;
        if (!baked) mesh.lighting = NULL;
        r3_draw_mesh(ctx, &mesh, &identity);
    }
}

static void render(scene *s, r3_context *ctx, int normal_maps) { render_from(s, ctx, normal_maps, s->eye, s->target, NULL); }

int main(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: showcase <repository root> <output folder>\n");
        return 2;
    }
    const char *root = argv[1], *out = argv[2];
    char path[512];
    make_surfaces();
    make_crate();
    scene s;
    if (!load_scene(&s, root)) return 1;
    simulate(&s, 2.5f);

    r3_context ctx;
    clock_t start = clock();
    for (int i = 0; i < 20; i++) render(&s, &ctx, 1);
    double ms = 1000.0 * (double)(clock() - start) / CLOCKS_PER_SEC / 20.0;
    printf("hero frame: %dx%d, %d triangles in the level, %.2f ms\n", WIDTH, HEIGHT, s.map.model.triangle_count, ms);

    r3_ui ui;
    r3_ui_init(&ui, &ctx, 1);
    r3_ui_input none;
    memset(&none, 0, sizeof none);
    none.mouse_x = none.mouse_y = -1;
    r3_ui_begin(&ui, &none);
    r3_ui_text(&ui, 6, 6, r3_rgb565(255, 225, 120), "R3D software renderer");
    r3_ui_text(&ui, 6, 17, r3_rgb565(170, 180, 200), "%dx%d RGB565, %.1f ms", WIDTH, HEIGHT, ms);
    r3_ui_end(&ui);
    snprintf(path, sizeof path, "%s/hero.bmp", out);
    save_bmp_565(path, color, WIDTH, HEIGHT);

    /* a close look at the back wall under a grazing lamp: the middle of the view without normal maps on the
       left, the same middle with them on the right */
    static uint16_t flat[WIDTH * HEIGHT];
    float wall = -384.0f * s.map.scale; /* the back wall's face, map y = 384 */
    r3_vec3 eye = r3_vec3_make(1.2f, 3.4f, wall + 4.2f), target = r3_vec3_make(1.2f, 3.0f, wall);
    r3_light lamp;
    memset(&lamp, 0, sizeof lamp);
    lamp.type = R3_LIGHT_POINT;
    lamp.position = r3_vec3_make(-0.6f, 4.8f, wall + 0.7f);
    lamp.color = r3_vec3_make(1.5f, 1.25f, 0.95f);
    lamp.range = 9.0f;
    render_from(&s, &ctx, 0, eye, target, &lamp);
    memcpy(flat, color, sizeof flat);
    render_from(&s, &ctx, 1, eye, target, &lamp);
    static uint16_t mapped[WIDTH * HEIGHT];
    memcpy(mapped, color, sizeof mapped);
    for (int y = 0; y < HEIGHT; y++) {
        memcpy(color + y * WIDTH, flat + y * WIDTH + WIDTH / 4, WIDTH / 2 * sizeof *color);
        memcpy(color + y * WIDTH + WIDTH / 2, mapped + y * WIDTH + WIDTH / 4, WIDTH / 2 * sizeof *color);
    }
    r3_fill_rect(&ctx, WIDTH / 2, 0, 1, HEIGHT, r3_rgb565(255, 255, 255), 255);
    r3_ui_begin(&ui, &none);
    r3_ui_text(&ui, 6, HEIGHT - 14, r3_rgb565(255, 255, 255), "vertex lighting");
    r3_ui_text(&ui, WIDTH / 2 + 6, HEIGHT - 14, r3_rgb565(255, 255, 255), "+ normal maps");
    r3_ui_end(&ui);
    snprintf(path, sizeof path, "%s/normal_maps.bmp", out);
    save_bmp_565(path, color, WIDTH, HEIGHT);

    /* a pause menu over the scene, focus moved with the pad */
    static int shadows = 1, particles = 1;
    static float volume = 0.7f, brightness = 0.55f;
    r3_ui_init(&ui, &ctx, 1);
    int pad[] = { -1, 1, 1, 1 };
    for (int f = 0; f < 4; f++) {
        render(&s, &ctx, 1);
        r3_fill_rect(&ctx, 0, 0, WIDTH, HEIGHT, 0, 110);
        r3_ui_input in = none;
        in.down = pad[f] == 1;
        r3_ui_begin(&ui, &in);
        r3_ui_panel_begin(&ui, "Paused", WIDTH / 2 - 90, 50, 180, 0);
        r3_ui_button(&ui, "Resume");
        r3_ui_checkbox(&ui, "Shadows", &shadows);
        r3_ui_checkbox(&ui, "Particles", &particles);
        r3_ui_slider(&ui, "Volume", &volume, 0.0f, 1.0f);
        r3_ui_slider(&ui, "Brightness", &brightness, 0.0f, 1.0f);
        r3_ui_separator(&ui);
        r3_ui_label(&ui, "Autosave");
        r3_ui_progress(&ui, 0.72f);
        r3_ui_button(&ui, "Quit to menu");
        r3_ui_panel_end(&ui);
        r3_ui_text(&ui, 6, HEIGHT - 14, r3_rgb565(170, 180, 200), "up/down: choose   left/right: change   A: press");
        r3_ui_end(&ui);
    }
    snprintf(path, sizeof path, "%s/ui.bmp", out);
    save_bmp_565(path, color, WIDTH, HEIGHT);

    r3_map_free(&s.map);
    r3_model_free(&s.suzanne);
    free(s.scratch);
    printf("wrote hero.bmp, normal_maps.bmp, ui.bmp to %s\n", out);
    return 0;
}
