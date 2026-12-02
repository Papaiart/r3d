/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_H
#define R3D_H

#include <stdint.h>

#define R3_MAX_LIGHTS 8
#define R3_SPAN_LENGTH 16

typedef struct { float x, y, z; } r3_vec3;
typedef struct { float m[16]; } r3_mat4;

typedef struct {
    const uint16_t *texels;
    uint8_t width_bits, height_bits;
    const uint8_t *alpha; /* optional coverage per texel, same layout as texels (255 = solid); NULL = solid */
} r3_texture;

typedef struct {
    r3_vec3 position, normal;
    float u, v, lightmap_u, lightmap_v;
} r3_vertex;

/*
 * A tangent-space normal map: three signed bytes per texel (x, y, z; 127 = 1.0), rows top-down like r3_texture.
 * x points along +u, y towards the top of the image (OpenGL / Blender convention), z out of the surface.
 * Make one with r3_normal_map_from_rgb (from an ordinary normal map image) or r3_normal_map_from_height.
 */
typedef struct {
    const int8_t *xyz;
    uint8_t width_bits, height_bits;
} r3_normal_map;

/*
 * How a mesh or sprite reaches the colour buffer. Translucent ones (ALPHA, ADD) are depth tested but write no
 * depth: draw them after everything opaque and after r3_apply_shadows, ALPHA ones from far to near.
 */
typedef enum {
    R3_BLEND_OPAQUE, /* replaces the pixel and writes depth */
    R3_BLEND_ALPHA,  /* colour * a + pixel * (1 - a) */
    R3_BLEND_ADD     /* pixel + colour * a, saturating: fire, sparks, glows */
} r3_blend;

typedef struct {
    const r3_vertex *vertices;
    const uint16_t *indices;
    int32_t *adjacency;
    int vertex_count, triangle_count;
    const r3_texture *texture, *lightmap;
    /* Zero means opaque, so meshes written before these fields existed draw as they did. */
    r3_blend blend;
    uint8_t alpha_cut;    /* texels whose alpha is below this are not drawn at all, nor written to depth (0 = off) */
    uint8_t transparency; /* ALPHA and ADD: 0 = the texture's own alpha, 255 = invisible */
    /* Normal mapping on top of the per-vertex lighting: each vertex splits its light into ambient and diffuse
       and works out where the diffuse light comes from in the surface's own frame; each pixel then tilts the
       diffuse part by its normal (n . L / L.z). A flat normal map changes nothing; one light is exact Lambert.
       Needs both fields: tangents from r3_mesh_build_tangents, 4 floats per vertex (xyz, w = handedness). */
    const r3_normal_map *normal_map;
    const float *tangents;
} r3_mesh;

/* A camera-facing square, drawn by r3_draw_sprites: particles, glows, distant foliage. */
typedef struct {
    r3_vec3 position;  /* centre, world space */
    float size;        /* full width in world units */
    uint8_t r, g, b;   /* tint: multiplies the texture (255 = as it is) */
    uint8_t a;         /* opacity: multiplies the texture's alpha */
} r3_sprite;

typedef enum { R3_LIGHT_DIRECTIONAL, R3_LIGHT_POINT } r3_light_type;

typedef struct {
    r3_light_type type;
    r3_vec3 position, direction, color;
    float range;
} r3_light;

typedef struct {
    float x, y, w, u, v, lightmap_u, lightmap_v, r, g, b;
    float diffuse_r, diffuse_g, diffuse_b, slope_u, slope_v; /* normal-mapped meshes only */
    uint8_t outcode;
} r3_clip_vertex;

typedef struct {
    int width, height;
    float half_width, half_height;
    uint16_t *color;
    uint16_t *depth;
    uint8_t *stencil;
    r3_clip_vertex *scratch;
    int scratch_capacity;
    r3_mat4 view;
    float projection_x, projection_y, near_plane, depth_scale;
    r3_vec3 ambient;
    r3_light lights[R3_MAX_LIGHTS];
    int light_count;
    int shadow_brightness;
    uint32_t blend_phase; /* advances with every translucent draw, so stacked layers round differently */
} r3_context;

r3_vec3 r3_vec3_make(float x, float y, float z);
r3_vec3 r3_vec3_normalize(r3_vec3 v);

r3_mat4 r3_mat4_identity(void);
r3_mat4 r3_mat4_multiply(const r3_mat4 *a, const r3_mat4 *b);
r3_mat4 r3_mat4_translation(float x, float y, float z);
r3_mat4 r3_mat4_scale(float x, float y, float z);
r3_mat4 r3_mat4_rotation_x(float radians);
r3_mat4 r3_mat4_rotation_y(float radians);
r3_mat4 r3_mat4_rotation_z(float radians);
r3_mat4 r3_mat4_look_at(r3_vec3 eye, r3_vec3 target, r3_vec3 up);
r3_mat4 r3_mat4_inverse_affine(const r3_mat4 *m);

uint16_t r3_rgb565(int r, int g, int b);

void r3_init(r3_context *ctx, int width, int height, uint16_t *color, uint16_t *depth, uint8_t *stencil,
             r3_clip_vertex *scratch, int scratch_capacity);
void r3_set_camera(r3_context *ctx, const r3_mat4 *view, float vertical_fov_radians, float near_plane);
void r3_clear(r3_context *ctx, uint16_t clear_color);

void r3_mesh_build_adjacency(r3_mesh *mesh, int32_t *adjacency);
/* Per-vertex tangents for normal mapping, 4 floats per vertex, from the positions, normals and texture
   coordinates (mirrored UVs get w = -1). Set mesh->tangents to the result. */
void r3_mesh_build_tangents(const r3_mesh *mesh, float *tangents);
/* rgb: 3 bytes per texel, 128 = 0. green_down = 1 for DirectX-style maps whose green points down the image. */
void r3_normal_map_from_rgb(r3_normal_map *map, int8_t *xyz, const uint8_t *rgb, int width_bits, int height_bits,
                            int green_down);
/* height: 1 byte per texel, brighter = higher; strength scales the slopes (1 = a step of 255 across one texel is
   45 degrees). Wraps at the edges, like the texture lookup. */
void r3_normal_map_from_height(r3_normal_map *map, int8_t *xyz, const uint8_t *height, int width_bits,
                               int height_bits, float strength);
void r3_draw_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model);
void r3_draw_shadow_volume(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, const r3_light *light, float extrusion);
void r3_apply_shadows(r3_context *ctx);

/* 2D: a rectangle in pixels, clipped to the buffer, over whatever is there (no depth). alpha 255 = solid. */
void r3_fill_rect(r3_context *ctx, int x, int y, int width, int height, uint16_t color, uint8_t alpha);

/* Draws the sprites in the order given (sort far to near for R3_BLEND_ALPHA). They are unlit: the tint is their
   colour. alpha_cut compares the texture's alpha, as for meshes. texture NULL draws solid squares. */
void r3_draw_sprites(r3_context *ctx, const r3_sprite *sprites, int count, const r3_texture *texture, r3_blend blend,
                     uint8_t alpha_cut);

#endif
