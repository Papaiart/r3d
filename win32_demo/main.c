/*
 * R3D Windows demo - a real-time, interactive tour of what the R3D software renderer does, in a plain Win32
 * window. Not part of the engine: it only uses the public headers and links r3d::model.
 *
 *   - a level loaded from a Quake .map (Valve 220) with normal-mapped brick, tile and stone
 *   - Blender's Suzanne from an OBJ, turning on its pedestal, lit per vertex
 *   - stencil shadow volumes from a crate and a floating cube, cast by the flickering fire
 *   - fire, sparks and smoke particles (additive and alpha-blended sprites)
 *   - alpha-cut grate and alpha-blended glass
 *   - mipmaps on every texture, normal map and the particles, so distant surfaces do not shimmer
 *   - distance fog, per pixel, that the fire and sparks fade out of instead of lighting it up
 *   - every core drawing: the threads share the vertex work of the frame, then each draws a band of rows, with
 *     the same pixels as one thread
 *   - up to 8 dynamic lights: the fire, an orbiting blue lamp, a moonlight and your own lantern
 *   - the immediate-mode UI with mouse and keyboard
 *   - the internal resolution can be switched live from 320x180 up to 1920x1080
 *
 * The RGB565 colour buffer goes to the window as it is: GDI takes 565 directly with BI_BITFIELDS.
 *
 * Controls: F1 panel on/off, right mouse + WASD/QE to fly (Shift = faster), 1-6 resolution, N normal maps,
 * M mipmaps, F fog, J threads, V vsync, H shadows, P particles, L lantern, T camera tour, F12 screenshot,
 * Esc quit.
 */
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>

#include "r3d.h"
#include "r3d_model.h"
#include "r3d_particles.h"
#include "r3d_ui.h"
#include "r3d_bmp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PI 3.14159265f

/* ------------------------------------------------------------------------------------------------------------ */
/* procedural surfaces: colour + height map -> normal map                                                       */
/* ------------------------------------------------------------------------------------------------------------ */

static uint32_t noise_state = 1;
static int noise(void) { noise_state = noise_state * 1103515245u + 12345u; return (int)((noise_state >> 16) & 255); }

/* 64 x 64 with room for the mip levels after the base: texels, alpha and normals */
typedef struct {
    uint16_t texels[R3_MIP_TEXELS(6, 6)];
    uint8_t height[64 * 64], alpha[R3_MIP_TEXELS(6, 6)];
    int8_t xyz[R3_MIP_TEXELS(6, 6) * 3];
    r3_texture texture;
    r3_normal_map normals;
    uint8_t texture_levels, normal_levels; /* what the build made, for switching mipmaps off and on */
} surface;

static surface bricks, tiles, stone, grate, wood, metal;

/* alpha_cut: the cut the level draws the texture with (the .map loader cuts "{" textures at 128), so its mip
   levels keep the grate's bars */
static void finish_surface(surface *s, float strength, int with_alpha, uint8_t alpha_cut)
{
    r3_texture_build_mips(&s->texture, s->texels, with_alpha ? s->alpha : NULL, 6, 6, alpha_cut);
    r3_normal_map_from_height(&s->normals, s->xyz, s->height, 6, 6, strength);
    r3_normal_map_build_mips(&s->normals, s->xyz);
    s->texture_levels = s->texture.mip_levels;
    s->normal_levels = s->normals.mip_levels;
}

static void make_surfaces(void)
{
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int i = y * 64 + x, grain = noise() & 31;
            int row = y / 16, bx = (x + (row & 1) * 16) % 32, by = y % 16;
            int mortar = by < 2 || bx < 2, bevel = by < 4 || bx < 4 || by > 13 || bx > 29;
            bricks.height[i] = (uint8_t)(mortar ? 10 : bevel ? 150 + grain / 2 : 200 + grain / 2);
            bricks.texels[i] = mortar ? r3_rgb565(170, 165, 150) : r3_rgb565(150 + grain, 70 + grain / 2, 52 + (row * 7 % 20));

            int tx = x % 32, ty = y % 32, grout = tx < 2 || ty < 2, shade = ((x / 32 + y / 32) & 1) ? 20 : 0;
            tiles.height[i] = (uint8_t)(grout ? 0 : 180 + grain / 4);
            tiles.texels[i] = grout ? r3_rgb565(60, 58, 55) : r3_rgb565(150 + shade + grain / 2, 145 + shade + grain / 2, 135 + shade + grain / 2);

            int course = y / 21, sx = (x + course * 24) % 64, sy = y % 21, joint = sy < 2 || sx < 2;
            stone.height[i] = (uint8_t)(joint ? 20 : 170 + (noise() & 63));
            stone.texels[i] = joint ? r3_rgb565(70, 70, 72) : r3_rgb565(120 + grain, 118 + grain, 112 + grain);

            int plank = (y / 16) & 1, edge = x < 3 || x > 60 || y < 3 || y > 60, seam = y % 16 == 0;
            wood.height[i] = (uint8_t)(edge ? 255 : seam ? 40 : 150 + (noise() & 31));
            wood.texels[i] = edge ? r3_rgb565(90, 62, 36) : r3_rgb565(150 + grain + plank * 15, 104 + grain / 2, 58);

            int bar = (x % 16) < 3 || (y % 16) < 3;
            grate.texels[i] = r3_rgb565(95 + grain, 100 + grain, 110 + grain);
            grate.alpha[i] = bar ? 255 : 0;
            grate.height[i] = bar ? 255 : 0;

            /* riveted metal panels for the floating cube */
            int px = x % 32, py = y % 32, rivet = (px - 4) * (px - 4) + (py - 4) * (py - 4) < 5 ||
                                                  (px - 27) * (px - 27) + (py - 27) * (py - 27) < 5;
            int seam_m = px < 1 || py < 1;
            metal.height[i] = (uint8_t)(rivet ? 255 : seam_m ? 0 : 120 + grain / 4);
            metal.texels[i] = seam_m ? r3_rgb565(60, 65, 70) : r3_rgb565(150 + grain, 175 + grain, 190 + grain);
        }
    finish_surface(&bricks, 3.0f, 0, 0);
    finish_surface(&tiles, 2.0f, 0, 0);
    finish_surface(&stone, 2.0f, 0, 0);
    finish_surface(&wood, 2.5f, 0, 0);
    finish_surface(&grate, 3.0f, 1, 128);
    finish_surface(&metal, 3.0f, 0, 0);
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
    if (strcmp(n, "{grate") == 0) { m->normal_map = &grate.normals; return &grate.texture; }
    if (strcmp(n, "glass/pane") == 0) { m->blend = R3_BLEND_ALPHA; m->transparency = 130; return &glass; }
    return &copper;
}

/* ------------------------------------------------------------------------------------------------------------ */
/* a closed cube with adjacency (for shadow volumes) and tangents (for normal maps)                            */
/* ------------------------------------------------------------------------------------------------------------ */

typedef struct {
    r3_vertex vertices[24];
    uint16_t indices[36];
    int32_t adjacency[36];
    float tangents[24 * 4];
    r3_mesh mesh;
} cube;

static void make_cube(cube *c, surface *s)
{
    static const float normals[6][3] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };
    static const float tangents[6][3] = { { 0, 0, -1 }, { 0, 0, 1 }, { 1, 0, 0 }, { 1, 0, 0 }, { 1, 0, 0 }, { -1, 0, 0 } };
    static const float corners[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    for (int f = 0; f < 6; f++) {
        r3_vec3 n = r3_vec3_make(normals[f][0], normals[f][1], normals[f][2]);
        r3_vec3 t = r3_vec3_make(tangents[f][0], tangents[f][1], tangents[f][2]);
        r3_vec3 b = r3_vec3_make(n.y * t.z - n.z * t.y, n.z * t.x - n.x * t.z, n.x * t.y - n.y * t.x);
        for (int k = 0; k < 4; k++) {
            r3_vertex *v = &c->vertices[f * 4 + k];
            memset(v, 0, sizeof *v);
            float cu = corners[k][0], cv = corners[k][1];
            v->position = r3_vec3_make((n.x + t.x * cu + b.x * cv) * 0.5f, (n.y + t.y * cu + b.y * cv) * 0.5f,
                                       (n.z + t.z * cu + b.z * cv) * 0.5f);
            v->normal = n;
            v->u = (cu + 1.0f) * 0.5f;
            v->v = (1.0f - cv) * 0.5f;
        }
        uint16_t base = (uint16_t)(f * 4), *o = &c->indices[f * 6];
        o[0] = base; o[1] = (uint16_t)(base + 1); o[2] = (uint16_t)(base + 2);
        o[3] = base; o[4] = (uint16_t)(base + 2); o[5] = (uint16_t)(base + 3);
    }
    memset(&c->mesh, 0, sizeof c->mesh);
    c->mesh.vertices = c->vertices;
    c->mesh.indices = c->indices;
    c->mesh.vertex_count = 24;
    c->mesh.triangle_count = 12;
    c->mesh.texture = &s->texture;
    r3_mesh_build_adjacency(&c->mesh, c->adjacency);
    r3_mesh_build_tangents(&c->mesh, c->tangents);
    r3_mesh_build_bounds(&c->mesh); /* out of view, the crate and the floating cube are skipped whole */
    c->mesh.normal_map = &s->normals;
    c->mesh.tangents = c->tangents;
}

static cube crate, floater;

/* ------------------------------------------------------------------------------------------------------------ */
/* the scene                                                                                                    */
/* ------------------------------------------------------------------------------------------------------------ */

static r3_map level;
static r3_model suzanne;
static r3_vec3 suzanne_at, fire_at, start_eye, blue_home;
static float suzanne_scale = 1.0f;
static r3_mat4 crate_matrix;
static r3_light fire_light, blue_light;
static int have_fire_light, have_blue_light;
static r3_emitter fire, smoke, sparks;
static r3_particle fire_p[600], smoke_p[300], spark_p[300];
static r3_sprite fire_s[600], smoke_s[300], spark_s[300];
static uint16_t disc_texels[R3_MIP_TEXELS(5, 5)];
static uint8_t disc_alpha[R3_MIP_TEXELS(5, 5)];
static r3_texture disc;
static uint8_t disc_levels;
static int scratch_capacity;
static r3_clip_vertex *scratch;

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

static float value_float(const r3_map_entity *e, const char *key, float fallback)
{
    const char *v = r3_map_value(e, key);
    return v ? (float)atof(v) : fallback;
}

static char error_text[600];

static int load_scene(const char *assets)
{
    char path[MAX_PATH * 2];
    size_t size;
    snprintf(path, sizeof path, "%s\\showcase.map", assets);
    char *text = read_file(path, &size);
    if (!text) { snprintf(error_text, sizeof error_text, "Cannot read %s", path); return 0; }
    r3_load_params p;
    memset(&p, 0, sizeof p);
    p.resolve_texture = resolve;
    p.subdivide = 32.0f; /* one engine unit per cell, so the per-vertex lights have vertices to work with */
    int ok = r3_load_map(&level, text, size, &p);
    free(text);
    if (!ok) { snprintf(error_text, sizeof error_text, "showcase.map: %s", p.error); return 0; }

    const char *model_name = "suzanne.obj";
    for (int i = 0; i < level.entity_count; i++) {
        const r3_map_entity *e = &level.entities[i];
        r3_vec3 at;
        if (!r3_map_point(&level, e, "origin", &at)) continue;
        if (strcmp(e->classname, "info_player_start") == 0) {
            start_eye = r3_vec3_make(at.x, at.y + 0.5f, at.z);
        } else if (strcmp(e->classname, "light") == 0) {
            r3_light l;
            memset(&l, 0, sizeof l);
            float rgb[3] = { 1, 1, 1 };
            const char *c = r3_map_value(e, "_color");
            for (int k = 0; c && k < 3; k++) {
                char *end;
                double value = strtod(c, &end);
                if (end == c) break;
                rgb[k] = (float)value;
                c = end;
            }
            l.type = R3_LIGHT_POINT;
            l.position = at;
            l.color = r3_vec3_make(rgb[0] * 1.4f, rgb[1] * 1.4f, rgb[2] * 1.4f);
            l.range = value_float(e, "range", 300.0f) * level.scale;
            if (!have_fire_light && rgb[0] > rgb[2]) { fire_light = l; have_fire_light = 1; }
            else if (!have_blue_light) { blue_light = l; blue_home = at; have_blue_light = 1; }
        } else if (strcmp(e->classname, "misc_fire") == 0) {
            fire_at = at;
        } else if (strcmp(e->classname, "misc_model") == 0) {
            suzanne_scale = value_float(e, "scale", 1.0f);
            suzanne_at = r3_vec3_make(at.x, at.y + 1.05f * suzanne_scale, at.z);
            const char *m = r3_map_value(e, "model");
            if (m) model_name = m;
        } else if (strcmp(e->classname, "misc_crate") == 0) {
            float side = value_float(e, "size", 32.0f) * level.scale;
            r3_mat4 t = r3_mat4_translation(at.x, at.y + side * 0.5f, at.z), sc = r3_mat4_scale(side, side, side);
            r3_mat4 turn = r3_mat4_rotation_y(0.5f), local = r3_mat4_multiply(&turn, &sc);
            crate_matrix = r3_mat4_multiply(&t, &local);
        }
    }

    snprintf(path, sizeof path, "%s\\%s", assets, model_name);
    char *obj = read_file(path, &size);
    if (!obj) { snprintf(error_text, sizeof error_text, "Cannot read %s", path); return 0; }
    memset(&p, 0, sizeof p);
    p.resolve_texture = resolve;
    ok = r3_load_obj(&suzanne, obj, size, NULL, 0, &p);
    free(obj);
    if (!ok) { snprintf(error_text, sizeof error_text, "%s: %s", model_name, p.error); return 0; }

    int need = level.model.max_vertex_count;
    if (suzanne.max_vertex_count > need) need = suzanne.max_vertex_count;
    if (need < 24) need = 24;
    scratch_capacity = need * 2; /* shadow volumes need twice the vertices */
    scratch = (r3_clip_vertex *)malloc((size_t)scratch_capacity * sizeof *scratch);

    /* particles */
    r3_particle_disc(&disc, disc_texels, disc_alpha, 5, 0.0f);
    r3_texture_build_mips(&disc, disc_texels, disc_alpha, 5, 5, 0);
    disc_levels = disc.mip_levels;
    r3_emitter_desc d;
    memset(&d, 0, sizeof d);
    d.rate = 240.0f;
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
    r3_emitter_init(&fire, &d, fire_p, fire_s, 600, 21);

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
    r3_emitter_init(&smoke, &d, smoke_p, smoke_s, 300, 22);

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
    d.texture = &disc; d.blend = R3_BLEND_ADD;
    r3_emitter_init(&sparks, &d, spark_p, spark_s, 300, 23);
    return 1;
}

/* ------------------------------------------------------------------------------------------------------------ */
/* settings, camera and frame buffers                                                                           */
/* ------------------------------------------------------------------------------------------------------------ */

static const int resolutions[][2] = { { 320, 180 }, { 480, 270 }, { 640, 360 }, { 960, 540 }, { 1280, 720 }, { 1920, 1080 } };
#define RESOLUTION_COUNT ((int)(sizeof resolutions / sizeof resolutions[0]))

static struct {
    int resolution;
    int show_panel, tour, normal_maps, shadows, particles, translucency, animate, lantern, moonlight, mipmaps, fog;
    int threads, vsync;
    float ambient, shadow_darkness, fov_degrees, time_scale, fog_distance;
    int wireframe;
} settings = { 2, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 1, 1, 0.13f, 0.5f, 65.0f, 1.0f, 26.0f, 0 };

static struct { r3_vec3 eye; float yaw, pitch; } camera;

static int width, height;
static uint16_t *color_buffer, *depth_buffer;
static uint8_t *stencil_buffer;
static r3_context ctx;
static r3_ui ui;

static void set_resolution(int index)
{
    if (index < 0) index = 0;
    if (index >= RESOLUTION_COUNT) index = RESOLUTION_COUNT - 1;
    settings.resolution = index;
    width = resolutions[index][0];
    height = resolutions[index][1];
    free(color_buffer); free(depth_buffer); free(stencil_buffer);
    color_buffer = (uint16_t *)malloc((size_t)width * height * sizeof *color_buffer);
    depth_buffer = (uint16_t *)malloc((size_t)width * height * sizeof *depth_buffer);
    stencil_buffer = (uint8_t *)malloc((size_t)width * height);
    r3_init(&ctx, width, height, color_buffer, depth_buffer, stencil_buffer, scratch, scratch_capacity);
    int scale = height / 270;
    r3_ui_init(&ui, &ctx, scale < 1 ? 1 : scale);
}

static r3_vec3 camera_forward(void)
{
    float cp = cosf(camera.pitch);
    return r3_vec3_make(sinf(camera.yaw) * cp, sinf(camera.pitch), -cosf(camera.yaw) * cp);
}

static void camera_look_at(r3_vec3 eye, r3_vec3 target)
{
    r3_vec3 d = r3_vec3_normalize(r3_vec3_make(target.x - eye.x, target.y - eye.y, target.z - eye.z));
    camera.eye = eye;
    camera.yaw = atan2f(d.x, -d.z);
    camera.pitch = asinf(d.y);
}

/* The automatic tour: a slow sweep in front of the room, swinging in and out and up and down, always looking
   at the middle of the room with a little drift so the parallax shows. */
static void tour_camera(float t)
{
    float sweep = sinf(t * 0.11f) * 0.95f;                   /* left-right, radians around the room centre */
    float radius = 9.0f + 2.5f * sinf(t * 0.07f + 1.0f);
    float y = 2.6f + 1.4f * sinf(t * 0.13f);
    r3_vec3 centre = r3_vec3_make(0.0f, 1.6f, -3.0f);
    r3_vec3 eye = r3_vec3_make(centre.x + sinf(sweep) * radius, y, centre.z + cosf(sweep) * radius);
    r3_vec3 target = r3_vec3_make(centre.x + 2.2f * sinf(t * 0.17f), 1.4f + 0.4f * sinf(t * 0.21f), centre.z);
    camera_look_at(eye, target);
}

/* ------------------------------------------------------------------------------------------------------------ */
/* rendering                                                                                                    */
/* ------------------------------------------------------------------------------------------------------------ */

static int triangles_drawn;


/* Mipmaps off means 0 levels: the renderer then reads the base level everywhere, as without mipmaps. */
static void apply_mipmaps(int on)
{
    surface *all[] = { &bricks, &tiles, &stone, &grate, &wood, &metal };
    for (int i = 0; i < (int)(sizeof all / sizeof all[0]); i++) {
        all[i]->texture.mip_levels = on ? all[i]->texture_levels : 0;
        all[i]->normals.mip_levels = on ? all[i]->normal_levels : 0;
    }
    disc.mip_levels = on ? disc_levels : 0;
}

/* What prepare_frame works out for draw_frame: the same for every band. */
static struct {
    r3_mat4 suzanne_matrix, floater_matrix;
    int fire_index;
    uint16_t clear_color;
} frame;

/* The meshes of a frame in drawing order (opaque first), each with room for its prepared vertices: the threads
   prepare them (r3_prepare_mesh) between them, then every band draws them from there. */
#define MAX_ITEMS 64
static struct item {
    r3_mesh mesh; /* normal map taken off when they are switched off */
    r3_mat4 matrix;
    r3_clip_vertex *vertices;
} items[MAX_ITEMS];
static int item_count, opaque_count, item_order[MAX_ITEMS]; /* order: biggest first, for the geometry phase */
static r3_clip_vertex *item_vertices; /* room for every mesh of the scene at once */

static void add_item(const r3_mesh *m, const r3_mat4 *matrix, int *used)
{
    if (item_count == MAX_ITEMS) return;
    struct item *it = &items[item_count++];
    it->mesh = *m;
    if (!settings.normal_maps) it->mesh.normal_map = NULL;
    it->matrix = *matrix;
    it->vertices = item_vertices + *used;
    *used += m->vertex_count;
}

static void allocate_items(void)
{
    int total = crate.mesh.vertex_count + floater.mesh.vertex_count;
    for (int i = 0; i < level.model.mesh_count; i++) total += level.model.meshes[i].vertex_count;
    for (int i = 0; i < suzanne.mesh_count; i++) total += suzanne.meshes[i].vertex_count;
    item_vertices = (r3_clip_vertex *)malloc((size_t)total * sizeof *item_vertices);
}

/* Once per frame, on the main thread: the camera, the lights and the fog into ctx, the moving objects' matrices,
   and the particles sorted and turned into sprites. */
static void prepare_frame(float t)
{
    apply_mipmaps(settings.mipmaps);
    r3_vec3 f = camera_forward();
    r3_vec3 target = r3_vec3_make(camera.eye.x + f.x, camera.eye.y + f.y, camera.eye.z + f.z);
    r3_mat4 view = r3_mat4_look_at(camera.eye, target, r3_vec3_make(0, 1, 0));
    r3_set_camera(&ctx, &view, settings.fov_degrees * PI / 180.0f, 0.05f);

    /* lights: the fire flickers, the blue lamp circles, the moon comes in from above, the lantern follows you */
    float a = settings.ambient;
    ctx.ambient = r3_vec3_make(a, a, a * 1.3f);
    ctx.light_count = 0;
    if (settings.moonlight) {
        r3_light *l = &ctx.lights[ctx.light_count++];
        memset(l, 0, sizeof *l);
        l->type = R3_LIGHT_DIRECTIONAL;
        l->direction = r3_vec3_normalize(r3_vec3_make(0.4f, -1.0f, -0.5f));
        l->color = r3_vec3_make(0.22f, 0.24f, 0.32f);
    }
    frame.fire_index = -1;
    if (have_fire_light) {
        float flicker = settings.animate ? 0.85f + 0.09f * sinf(t * 23.0f) + 0.06f * sinf(t * 37.0f + 1.3f) : 1.0f;
        frame.fire_index = ctx.light_count;
        r3_light *l = &ctx.lights[ctx.light_count++];
        *l = fire_light;
        l->color = r3_vec3_make(fire_light.color.x * flicker, fire_light.color.y * flicker, fire_light.color.z * flicker);
    }
    if (have_blue_light) {
        r3_light *l = &ctx.lights[ctx.light_count++];
        *l = blue_light;
        if (settings.animate)
            l->position = r3_vec3_make(blue_home.x - 3.0f + 3.0f * cosf(t * 0.6f), blue_home.y - 1.5f + 1.0f * sinf(t * 0.9f),
                                       blue_home.z + 3.0f * sinf(t * 0.6f));
    }
    if (settings.lantern) {
        r3_light *l = &ctx.lights[ctx.light_count++];
        memset(l, 0, sizeof *l);
        l->type = R3_LIGHT_POINT;
        l->position = r3_vec3_make(camera.eye.x + f.x * 0.5f, camera.eye.y + 0.2f, camera.eye.z + f.z * 0.5f);
        l->color = r3_vec3_make(1.3f, 1.15f, 0.9f);
        l->range = 7.0f;
    }
    ctx.shadow_brightness = (int)(256.0f * (1.0f - settings.shadow_darkness));

    /* fog: a night haze from a quarter of the fog distance on; the sky behind is the same colour */
    const uint16_t haze = r3_rgb565(26, 30, 44);
    if (settings.fog) r3_set_fog(&ctx, haze, settings.fog_distance * 0.25f, settings.fog_distance);
    else r3_set_fog(&ctx, 0, 0.0f, 0.0f);
    /* past the fog's end everything is haze, the colour the sky is cleared to: a far plane there leaves out only
       what would be drawn in fog colour (and the shadows on it). Without fog there is no far plane. */
    r3_set_far_plane(&ctx, settings.fog ? settings.fog_distance : 0.0f);
    frame.clear_color = settings.fog ? haze : r3_rgb565(10, 12, 20);

    float spin = settings.animate ? t * 0.5f : 0.0f;
    r3_mat4 st = r3_mat4_translation(suzanne_at.x, suzanne_at.y, suzanne_at.z);
    r3_mat4 ss = r3_mat4_scale(suzanne_scale, suzanne_scale, suzanne_scale);
    r3_mat4 sr = r3_mat4_rotation_y(sinf(spin) * 0.9f);
    r3_mat4 srs = r3_mat4_multiply(&sr, &ss);
    frame.suzanne_matrix = r3_mat4_multiply(&st, &srs);

    /* the floating cube: bobs and tumbles next to the fire, just below the flame's light, so its long shadow
       sweeps over the floor */
    float bob = settings.animate ? t : 0.0f;
    r3_mat4 ft = r3_mat4_translation(fire_at.x + 2.3f + 0.4f * sinf(bob * 0.4f), 0.85f + 0.2f * sinf(bob * 1.1f),
                                     fire_at.z - 0.4f + 0.5f * cosf(bob * 0.4f));
    r3_mat4 fry = r3_mat4_rotation_y(bob * 0.7f), frx = r3_mat4_rotation_x(bob * 0.45f), fs = r3_mat4_scale(0.7f, 0.7f, 0.7f);
    r3_mat4 fr = r3_mat4_multiply(&fry, &frx), frs = r3_mat4_multiply(&fr, &fs);
    frame.floater_matrix = r3_mat4_multiply(&ft, &frs);

    /* particles: sorted once here, only read by the bands */
    if (settings.particles) {
        r3_emitter_prepare(&ctx, &fire);
        r3_emitter_prepare(&ctx, &sparks);
        r3_emitter_prepare(&ctx, &smoke);
    }

    /* the draw list: the level's opaque meshes, Suzanne, the crate, the floating cube, then the see-through ones */
    const r3_model *world = &level.model;
    r3_mat4 identity = r3_mat4_identity();
    int used = 0;
    item_count = 0;
    for (int i = 0; i < world->mesh_count; i++)
        if (world->meshes[i].blend == R3_BLEND_OPAQUE) add_item(&world->meshes[i], &identity, &used);
    for (int i = 0; i < suzanne.mesh_count; i++) add_item(&suzanne.meshes[i], &frame.suzanne_matrix, &used);
    add_item(&crate.mesh, &crate_matrix, &used);
    add_item(&floater.mesh, &frame.floater_matrix, &used);
    opaque_count = item_count;
    if (settings.translucency)
        for (int i = 0; i < world->mesh_count; i++)
            if (world->meshes[i].blend != R3_BLEND_OPAQUE) {
                add_item(&world->meshes[i], &identity, &used);
                items[item_count - 1].mesh.normal_map = world->meshes[i].normal_map; /* drawn as they are */
            }
    triangles_drawn = 0;
    for (int i = 0; i < item_count; i++) {
        triangles_drawn += items[i].mesh.triangle_count;
        int j = i; /* insertion by size, biggest first */
        while (j > 0 && items[item_order[j - 1]].mesh.vertex_count < items[i].mesh.vertex_count) {
            item_order[j] = item_order[j - 1];
            j--;
        }
        item_order[j] = i;
    }
    if (settings.particles) triangles_drawn += 2 * (fire.count + sparks.count + smoke.count);
}

/* The vertex work of the frame, shared: every thread takes the next mesh until none is left. */
static volatile LONG next_item;

static void prepare_items(void)
{
    for (;;) {
        LONG k = InterlockedIncrement(&next_item) - 1;
        if (k >= item_count) return;
        struct item *it = &items[item_order[k]];
        r3_prepare_mesh(&ctx, &it->mesh, &it->matrix, it->vertices);
    }
}

/* The whole frame, through a context that may be limited to a band of rows; run by every thread once the meshes
   are prepared. */
static void draw_frame(r3_context *c)
{
    r3_clear(c, frame.clear_color);

    /* 1. everything opaque */
    for (int i = 0; i < opaque_count; i++) r3_draw_prepared_mesh(c, &items[i].mesh, items[i].vertices);

    /* 2. stencil shadows from the fire */
    if (settings.shadows && frame.fire_index >= 0) {
        r3_draw_shadow_volume(c, &crate.mesh, &crate_matrix, &c->lights[frame.fire_index], 40.0f);
        r3_draw_shadow_volume(c, &floater.mesh, &frame.floater_matrix, &c->lights[frame.fire_index], 40.0f);
        r3_apply_shadows(c);
    }

    /* 3. everything see-through */
    if (settings.particles) {
        r3_emitter_draw_prepared(c, &fire);
        r3_emitter_draw_prepared(c, &sparks);
        r3_emitter_draw_prepared(c, &smoke);
    }
    for (int i = opaque_count; i < item_count; i++) r3_draw_prepared_mesh(c, &items[i].mesh, items[i].vertices);

    /* 4. wireframe: the edges of every mesh over it, and the point lights as crosses seen through everything */
    if (settings.wireframe) {
        r3_line_style edges = { 0 };
        edges.color = r3_rgb565(90, 255, 160);
        for (int i = 0; i < item_count; i++) r3_draw_prepared_mesh_wireframe(c, &items[i].mesh, items[i].vertices, &edges);
        r3_line_style marker = { 0 };
        marker.color = r3_rgb565(255, 230, 90);
        marker.always_visible = 1;
        for (int i = 0; i < c->light_count; i++) {
            if (c->lights[i].type != R3_LIGHT_POINT) continue;
            r3_vec3 p = c->lights[i].position, cross[6];
            for (int axis = 0; axis < 3; axis++) {
                float d[3] = { 0.0f, 0.0f, 0.0f };
                d[axis] = 0.25f;
                cross[axis * 2] = r3_vec3_make(p.x - d[0], p.y - d[1], p.z - d[2]);
                cross[axis * 2 + 1] = r3_vec3_make(p.x + d[0], p.y + d[1], p.z + d[2]);
            }
            r3_draw_lines(c, cross, 3, &marker);
        }
    }
}

/* ------------------------------------------------------------------------------------------------------------ */
/* threads: the vertex work shared, then one band of rows each, the main thread drawing the first             */
/* ------------------------------------------------------------------------------------------------------------ */

#define MAX_WORKERS 31

static struct worker {
    HANDLE thread, start, done;
    r3_context ctx;
    r3_clip_vertex *scratch; /* r3_draw_mesh writes its vertices here: every thread needs its own */
} workers[MAX_WORKERS];
static int worker_count; /* threads besides the main one */
static char threads_label[32];
static volatile LONG preparing; /* threads still in the geometry phase */
static HANDLE prepared;         /* set when the last one is through */

/* the geometry phase, then wait for everyone's meshes before drawing from them */
static void prepare_items_together(void)
{
    prepare_items();
    if (InterlockedDecrement(&preparing) == 0) SetEvent(prepared);
    else WaitForSingleObject(prepared, INFINITE);
}

static DWORD WINAPI worker_main(LPVOID argument)
{
    struct worker *w = (struct worker *)argument;
    for (;;) {
        WaitForSingleObject(w->start, INFINITE);
        prepare_items_together();
        draw_frame(&w->ctx);
        SetEvent(w->done);
    }
}

/* one thread per core, the main thread included */
static void start_workers(void)
{
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    int cores = (int)info.dwNumberOfProcessors;
    allocate_items();
    prepared = CreateEventA(NULL, TRUE, FALSE, NULL);
    worker_count = cores - 1 < 0 ? 0 : cores - 1 > MAX_WORKERS ? MAX_WORKERS : cores - 1;
    for (int i = 0; i < worker_count; i++) {
        struct worker *w = &workers[i];
        w->scratch = (r3_clip_vertex *)malloc((size_t)scratch_capacity * sizeof *w->scratch);
        w->start = CreateEventA(NULL, FALSE, FALSE, NULL);
        w->done = CreateEventA(NULL, FALSE, FALSE, NULL);
        w->thread = CreateThread(NULL, 0, worker_main, w, 0, NULL);
        if (!w->scratch || !w->start || !w->done || !w->thread) { worker_count = i; break; }
    }
    snprintf(threads_label, sizeof threads_label, "Threads (%d)", worker_count + 1);
}

/* A frame: set up once, its vertices prepared by all threads together, then drawn by every thread in its band. Each band draws through a copy of ctx; they all
   end with the same blend phase, which goes back into ctx so the dithering moves on between frames. */
static void render_scene(float t)
{
    prepare_frame(t);
    int bands = settings.threads ? worker_count + 1 : 1;
    next_item = 0;
    preparing = bands;
    ResetEvent(prepared);
    HANDLE done[MAX_WORKERS];
    for (int i = 0; i < bands - 1; i++) {
        struct worker *w = &workers[i];
        w->ctx = ctx;
        w->ctx.scratch = w->scratch;
        r3_set_band(&w->ctx, height * (i + 1) / bands, height * (i + 2) / bands);
        done[i] = w->done;
        SetEvent(w->start);
    }
    r3_context mine = ctx;
    r3_set_band(&mine, 0, height / bands);
    prepare_items_together();
    draw_frame(&mine);
    if (bands > 1) WaitForMultipleObjects((DWORD)(bands - 1), done, TRUE, INFINITE);
    ctx.blend_phase = mine.blend_phase;
}

/* ------------------------------------------------------------------------------------------------------------ */
/* Win32                                                                                                        */
/* ------------------------------------------------------------------------------------------------------------ */

static HWND window;
static int running = 1;
static int key_held[256];
static r3_ui_input ui_input;       /* presses collected between frames */
static int mouse_x = -1, mouse_y = -1, mouse_down, looking;
static POINT look_last;
static float look_dx, look_dy, wheel;
static int screenshot_requested, pending_resolution = -1;
static char exe_folder[MAX_PATH];

static RECT view_rect(void)
{
    RECT client;
    GetClientRect(window, &client);
    int cw = client.right, ch = client.bottom;
    RECT r;
    /* the largest rectangle with the buffer's aspect ratio, centred */
    if ((long long)cw * height > (long long)ch * width) {
        int w = (int)((long long)ch * width / height);
        r.left = (cw - w) / 2; r.right = r.left + w; r.top = 0; r.bottom = ch;
    } else {
        int h = (int)((long long)cw * height / width);
        r.left = 0; r.right = cw; r.top = (ch - h) / 2; r.bottom = r.top + h;
    }
    return r;
}

static void to_buffer(int x, int y)
{
    RECT r = view_rect();
    if (r.right <= r.left || r.bottom <= r.top) { mouse_x = mouse_y = -1; return; }
    mouse_x = (int)((long long)(x - r.left) * width / (r.right - r.left));
    mouse_y = (int)((long long)(y - r.top) * height / (r.bottom - r.top));
}

static void present(HDC dc)
{
    struct { BITMAPINFOHEADER header; DWORD masks[3]; } info;
    memset(&info, 0, sizeof info);
    info.header.biSize = sizeof info.header;
    info.header.biWidth = width;
    info.header.biHeight = -height; /* top-down rows, like the colour buffer */
    info.header.biPlanes = 1;
    info.header.biBitCount = 16;
    info.header.biCompression = BI_BITFIELDS;
    info.masks[0] = 0xF800; info.masks[1] = 0x07E0; info.masks[2] = 0x001F; /* RGB565 as it is */

    RECT client, r = view_rect();
    GetClientRect(window, &client);
    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RECT bar;
    if (r.left > 0) { SetRect(&bar, 0, 0, r.left, client.bottom); FillRect(dc, &bar, black);
                      SetRect(&bar, r.right, 0, client.right, client.bottom); FillRect(dc, &bar, black); }
    if (r.top > 0) { SetRect(&bar, 0, 0, client.right, r.top); FillRect(dc, &bar, black);
                     SetRect(&bar, 0, r.bottom, client.right, client.bottom); FillRect(dc, &bar, black); }
    SetStretchBltMode(dc, COLORONCOLOR); /* nearest neighbour: crisp pixels */
    StretchDIBits(dc, r.left, r.top, r.right - r.left, r.bottom - r.top, 0, 0, width, height, color_buffer,
                  (BITMAPINFO *)&info, DIB_RGB_COLORS, SRCCOPY);
}

static void take_screenshot(void)
{
    char path[MAX_PATH + 64];
    SYSTEMTIME now;
    GetLocalTime(&now);
    snprintf(path, sizeof path, "%s\\r3d_%04d%02d%02d_%02d%02d%02d_%dx%d.bmp", exe_folder, now.wYear, now.wMonth, now.wDay,
             now.wHour, now.wMinute, now.wSecond, width, height);
    save_bmp_565(path, color_buffer, width, height);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    switch (message) {
    case WM_CLOSE: running = 0; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (color_buffer) present(dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_KEYDOWN: case WM_SYSKEYDOWN: {
        int repeat = (lp >> 30) & 1;
        if (wp < 256) key_held[wp] = 1;
        switch (wp) {
        case VK_UP: ui_input.up = 1; break;
        case VK_DOWN: ui_input.down = 1; break;
        case VK_LEFT: ui_input.left = 1; break;
        case VK_RIGHT: ui_input.right = 1; break;
        case VK_RETURN: case VK_SPACE: ui_input.activate = 1; break;
        case VK_BACK: ui_input.back = 1; break;
        }
        if (repeat) break;
        switch (wp) {
        case VK_ESCAPE: running = 0; break;
        case VK_F1: settings.show_panel = !settings.show_panel; break;
        case VK_F12: screenshot_requested = 1; break;
        case 'N': settings.normal_maps = !settings.normal_maps; break;
        case 'M': settings.mipmaps = !settings.mipmaps; break;
        case 'F': settings.fog = !settings.fog; break;
        case 'J': settings.threads = !settings.threads; break;
        case 'V': settings.vsync = !settings.vsync; break;
        case 'H': settings.shadows = !settings.shadows; break;
        case 'P': settings.particles = !settings.particles; break;
        case 'L': settings.lantern = !settings.lantern; break;
        case 'T': settings.tour = !settings.tour; break;
        case 'X': settings.wireframe = !settings.wireframe; break;
        default:
            if (wp >= '1' && wp < '1' + RESOLUTION_COUNT) pending_resolution = (int)(wp - '1');
        }
        if (message == WM_SYSKEYDOWN && wp != VK_F4) return 0;
        break;
    }
    case WM_KEYUP: case WM_SYSKEYUP:
        if (wp < 256) key_held[wp] = 0;
        break;
    case WM_KILLFOCUS:
        memset(key_held, 0, sizeof key_held);
        mouse_down = 0;
        if (looking) { looking = 0; ReleaseCapture(); ShowCursor(TRUE); }
        break;
    case WM_MOUSEMOVE:
        to_buffer((short)LOWORD(lp), (short)HIWORD(lp));
        if (looking) {
            POINT p;
            GetCursorPos(&p);
            look_dx += (float)(p.x - look_last.x);
            look_dy += (float)(p.y - look_last.y);
            SetCursorPos(look_last.x, look_last.y); /* keep the cursor still while looking around */
        }
        return 0;
    case WM_LBUTTONDOWN: SetCapture(hwnd); mouse_down = 1; to_buffer((short)LOWORD(lp), (short)HIWORD(lp)); return 0;
    case WM_LBUTTONUP: if (!looking) ReleaseCapture(); mouse_down = 0; return 0;
    case WM_RBUTTONDOWN:
        looking = 1;
        settings.tour = 0;
        SetCapture(hwnd);
        GetCursorPos(&look_last);
        ShowCursor(FALSE);
        return 0;
    case WM_RBUTTONUP:
        if (looking) { looking = 0; ReleaseCapture(); ShowCursor(TRUE); }
        return 0;
    case WM_MOUSEWHEEL: wheel += (float)GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA; return 0;
    }
    return DefWindowProcA(hwnd, message, wp, lp);
}

static double now_seconds(void)
{
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (!frequency.QuadPart) QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart / (double)frequency.QuadPart;
}

static void fly(float dt)
{
    if (looking) {
        camera.yaw += look_dx * 0.0025f;
        camera.pitch -= look_dy * 0.0025f;
        if (camera.pitch > 1.5f) camera.pitch = 1.5f;
        if (camera.pitch < -1.5f) camera.pitch = -1.5f;
    }
    look_dx = look_dy = 0.0f;
    float speed = (key_held[VK_SHIFT] ? 9.0f : 3.5f) * dt;
    r3_vec3 f = camera_forward(), right = r3_vec3_make(cosf(camera.yaw), 0.0f, sinf(camera.yaw));
    float move_f = (float)(key_held['W'] - key_held['S']) + wheel * 4.0f, move_r = (float)(key_held['D'] - key_held['A']);
    float move_u = (float)(key_held['E'] - key_held['Q']);
    wheel = 0.0f;
    if (move_f != 0.0f || move_r != 0.0f || move_u != 0.0f) settings.tour = 0;
    camera.eye.x += (f.x * move_f + right.x * move_r) * speed;
    camera.eye.y += (f.y * move_f + move_u) * speed;
    camera.eye.z += (f.z * move_f + right.z * move_r) * speed;
}

static void draw_ui(double frame_ms, double render_ms, double fps)
{
    r3_ui_input in = ui_input;
    in.mouse_x = looking ? -1 : mouse_x;
    in.mouse_y = looking ? -1 : mouse_y;
    in.mouse_down = mouse_down;
    memset(&ui_input, 0, sizeof ui_input);
    r3_ui_begin(&ui, &in);
    int s = ui.scale, line = r3_ui_line_height(&ui);
    uint16_t gold = r3_rgb565(255, 225, 120), dim = r3_rgb565(170, 180, 200);

    /* two narrow panels, left and right, so they fit even at 320x180 */
    if (settings.show_panel) {
        int panel_width = 150 * s, margin = 4 * s;
        r3_ui_panel_begin(&ui, "R3D renderer", margin, margin, panel_width, 0);
        r3_ui_label(&ui, "%dx%d RGB565", width, height);
        r3_ui_label(&ui, "%.0f fps, %.2f ms", fps, render_ms);
        r3_ui_label(&ui, "%d tris, %d lights", triangles_drawn, ctx.light_count);
        /* applied after the frame: the buffers and the UI must not change while the UI draws into them */
        if (r3_ui_button(&ui, "Resolution +")) pending_resolution = settings.resolution + 1;
        if (r3_ui_button(&ui, "Resolution -")) pending_resolution = settings.resolution - 1;
        r3_ui_checkbox(&ui, "Normal maps", &settings.normal_maps);
        r3_ui_checkbox(&ui, "Mipmaps", &settings.mipmaps);
        r3_ui_checkbox(&ui, "Fog", &settings.fog);
        r3_ui_checkbox(&ui, threads_label, &settings.threads);
        r3_ui_checkbox(&ui, "VSync", &settings.vsync);
        r3_ui_checkbox(&ui, "Stencil shadows", &settings.shadows);
        r3_ui_checkbox(&ui, "Particles", &settings.particles);
        r3_ui_checkbox(&ui, "Glass (alpha)", &settings.translucency);
        r3_ui_checkbox(&ui, "Wireframe", &settings.wireframe);
        r3_ui_panel_end(&ui);

        r3_ui_panel_begin(&ui, "Scene", width - margin - panel_width, margin, panel_width, 0);
        r3_ui_checkbox(&ui, "Camera tour", &settings.tour);
        r3_ui_checkbox(&ui, "Animated lights", &settings.animate);
        r3_ui_checkbox(&ui, "Moonlight", &settings.moonlight);
        r3_ui_checkbox(&ui, "Lantern", &settings.lantern);
        r3_ui_slider(&ui, "Ambient", &settings.ambient, 0.0f, 0.6f);
        r3_ui_slider(&ui, "Shadows", &settings.shadow_darkness, 0.0f, 1.0f);
        r3_ui_slider(&ui, "FOV", &settings.fov_degrees, 40.0f, 110.0f);
        r3_ui_slider(&ui, "Time", &settings.time_scale, 0.0f, 2.0f);
        r3_ui_slider(&ui, "Fog", &settings.fog_distance, 8.0f, 60.0f);
        if (r3_ui_button(&ui, "Screenshot")) screenshot_requested = 1;
        if (r3_ui_button(&ui, "Quit")) running = 0;
        r3_ui_panel_end(&ui);
    } else {
        r3_ui_text(&ui, 6 * s, 6 * s, gold, "R3D  %dx%d  %.0f fps  %.2f ms", width, height, fps, render_ms);
    }
    const char *help = "F1 panel  RMB+WASD/QE fly  1-6 resolution  N/M/F/J/V/H/P/L/T/X toggles  Esc quit";
    if (r3_ui_text_width(&ui, help) + 12 * s <= width) r3_ui_text(&ui, 6 * s, height - line - 4 * s, dim, "%s", help);
    (void)frame_ms;
    r3_ui_end(&ui);
}

/* ------------------------------------------------------------------------------------------------------------ */
/* vsync: no frame drawn that the screen would never show                                                      */
/* ------------------------------------------------------------------------------------------------------------ */

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

static HANDLE frame_timer;
static double next_frame;

/* Waits for the screen after a frame has gone to the window. The window is composed by DWM in step with the
   display, so waiting for its next composition is vsync: one frame per refresh, the rest of the time asleep (the
   worker threads sleep too, between frames). Where DWM does not run (some remote sessions), a timer keeps the
   frames to the display's refresh rate instead. */
static void wait_for_display(void)
{
    if (SUCCEEDED(DwmFlush())) return;
    if (!frame_timer) {
        frame_timer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (!frame_timer) frame_timer = CreateWaitableTimerW(NULL, TRUE, NULL); /* before Windows 10 1803 */
        if (!frame_timer) return;
    }
    HDC dc = GetDC(window);
    int hz = GetDeviceCaps(dc, VREFRESH);
    ReleaseDC(window, dc);
    double period = 1.0 / (hz > 1 ? hz : 60), now = now_seconds();
    next_frame = next_frame + period > now ? next_frame + period : now + period; /* late: start again from now */
    LARGE_INTEGER due;
    due.QuadPart = -(LONGLONG)((next_frame - now) * 1e7); /* relative, in 100 ns */
    if (SetWaitableTimer(frame_timer, &due, 0, NULL, NULL, FALSE)) WaitForSingleObject(frame_timer, INFINITE);
}

int WINAPI WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command_line, int show)
{
    (void)previous; (void)command_line;
    SetProcessDPIAware();

    GetModuleFileNameA(NULL, exe_folder, MAX_PATH);
    char *slash = strrchr(exe_folder, '\\');
    if (slash) *slash = '\0';
    char assets[MAX_PATH + 16];
    snprintf(assets, sizeof assets, "%s\\assets", exe_folder);

    make_surfaces();
    make_cube(&crate, &wood);
    make_cube(&floater, &metal);
    if (!load_scene(assets)) {
        MessageBoxA(NULL, error_text, "R3D demo", MB_ICONERROR);
        return 1;
    }
    camera_look_at(start_eye, suzanne_at);
    set_resolution(settings.resolution);
    start_workers();

    /* r3d_win32_demo --capture: no window; renders one tour frame at every resolution, writes
       capture_<w>x<h>.bmp and capture.txt (milliseconds per frame) next to the exe, and exits. */
    if (strstr(command_line, "--capture")) {
        for (int i = 0; i < 150; i++) {
            r3_emitter_update(&fire, 1.0f / 60.0f);
            r3_emitter_update(&smoke, 1.0f / 60.0f);
            if (i % 40 == 0) r3_emitter_burst(&sparks, 40);
            r3_emitter_update(&sparks, 1.0f / 60.0f);
        }
        char path[MAX_PATH + 64];
        snprintf(path, sizeof path, "%s\\capture.txt", exe_folder);
        FILE *log = fopen(path, "w");
        for (int res = 0; res < RESOLUTION_COUNT; res++) {
            set_resolution(res);
            tour_camera(14.0f);
            double ms[2];
            for (int threaded = 0; threaded < 2; threaded++) {
                settings.threads = threaded;
                double begin = now_seconds();
                for (int k = 0; k < 10; k++) render_scene(14.0f);
                ms[threaded] = (now_seconds() - begin) * 100.0;
            }
            /* the same frame on one thread and on all of them, from the same blend phase */
            uint32_t phase = ctx.blend_phase;
            uint16_t *single = (uint16_t *)malloc((size_t)width * height * sizeof *single);
            settings.threads = 0;
            render_scene(14.0f);
            if (single) memcpy(single, color_buffer, (size_t)width * height * sizeof *single);
            ctx.blend_phase = phase;
            settings.threads = 1;
            render_scene(14.0f);
            int same = single && memcmp(single, color_buffer, (size_t)width * height * sizeof *single) == 0;
            free(single);
            draw_ui(ms[1], ms[1], 1000.0 / ms[1]); /* panels size themselves from the previous frame */
            render_scene(14.0f);
            draw_ui(ms[1], ms[1], 1000.0 / ms[1]);
            snprintf(path, sizeof path, "%s\\capture_%dx%d.bmp", exe_folder, width, height);
            save_bmp_565(path, color_buffer, width, height);
            if (log)
                fprintf(log, "%dx%d: %.2f ms on 1 thread, %.2f ms on %d (%.1fx), %s, %d triangles\n", width, height, ms[0],
                        ms[1], worker_count + 1, ms[0] / ms[1], same ? "same pixels" : "PIXELS DIFFER", triangles_drawn);
        }
        if (log) fclose(log);
        return 0;
    }

    WNDCLASSA wc;
    memset(&wc, 0, sizeof wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.lpszClassName = "R3DDemo";
    RegisterClassA(&wc);

    RECT r = { 0, 0, 1280, 720 };
    DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&r, style, FALSE);
    window = CreateWindowA("R3DDemo", "R3D - Windows demo", style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                           r.bottom - r.top, NULL, NULL, instance, NULL);
    ShowWindow(window, show);

    /* warm up the particles so the fire is burning on the first frame */
    for (int i = 0; i < 150; i++) {
        r3_emitter_update(&fire, 1.0f / 60.0f);
        r3_emitter_update(&smoke, 1.0f / 60.0f);
        r3_emitter_update(&sparks, 1.0f / 60.0f);
    }

    double last = now_seconds(), fps_clock = last, render_ms = 0.0, fps = 0.0;
    float scene_time = 0.0f, spark_clock = 0.0f;
    int fps_frames = 0;
    char title[128];

    while (running) {
        MSG msg;
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) running = 0;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!running) break;
        if (IsIconic(window)) { Sleep(50); last = now_seconds(); continue; }

        double now = now_seconds();
        float dt = (float)(now - last);
        if (dt > 0.1f) dt = 0.1f;
        last = now;

        float sim = dt * settings.time_scale;
        scene_time += sim;
        spark_clock += sim;
        if (spark_clock > 0.7f) { spark_clock -= 0.7f; r3_emitter_burst(&sparks, 40); }
        r3_emitter_update(&fire, sim);
        r3_emitter_update(&smoke, sim);
        r3_emitter_update(&sparks, sim);

        if (settings.tour) tour_camera(scene_time);
        fly(dt);

        double begin = now_seconds();
        render_scene(scene_time);
        double end = now_seconds();
        render_ms = render_ms * 0.9 + (end - begin) * 1000.0 * 0.1;

        draw_ui(dt * 1000.0, render_ms, fps);
        if (screenshot_requested) { take_screenshot(); screenshot_requested = 0; }

        HDC dc = GetDC(window);
        present(dc);
        ReleaseDC(window, dc);
        if (settings.vsync) wait_for_display();
        if (pending_resolution >= 0) { set_resolution(pending_resolution); pending_resolution = -1; }

        fps_frames++;
        if (now - fps_clock >= 0.5) {
            fps = fps_frames / (now - fps_clock);
            fps_frames = 0;
            fps_clock = now;
            snprintf(title, sizeof title, "R3D - Windows demo  |  %dx%d  |  %.0f fps  |  %.2f ms render", width, height, fps, render_ms);
            SetWindowTextA(window, title);
        }
    }

    DestroyWindow(window);
    r3_map_free(&level);
    r3_model_free(&suzanne);
    free(scratch);
    free(color_buffer); free(depth_buffer); free(stencil_buffer);
    return 0;
}
