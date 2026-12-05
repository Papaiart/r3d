/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_H
#define R3D_H

#include <stdint.h>

#define R3_MAX_LIGHTS 8
#define R3_SPAN_LENGTH 16
#define R3_MAX_MIP_LEVELS 15 /* levels after the base: enough for 32768 texels a side */

typedef struct { float x, y, z; } r3_vec3;
typedef struct { float m[16]; } r3_mat4;

/*
 * Mipmaps: mip_levels smaller copies follow the base level in texels (and in alpha), each half the size of the one
 * before in both directions, down to 1 (a side already at 1 stays 1). Every span of R3_SPAN_LENGTH pixels picks the
 * level whose texels come closest to one per pixel (the geometric mean of the steps across and down the screen),
 * so distant surfaces stop shimmering and read the texture in order. Sampling stays nearest-texel, so the switch
 * from one level to the next shows as a line. r3_texture_build_mips fills them in; 0 levels draws the base
 * everywhere, as before.
 */
typedef struct {
    const uint16_t *texels;
    uint8_t width_bits, height_bits;
    const uint8_t *alpha; /* optional coverage per texel, same layout as texels (255 = solid); NULL = solid */
    uint8_t mip_levels;   /* smaller levels after the base (0 = none) */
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
    uint8_t mip_levels; /* as in r3_texture; r3_normal_map_build_mips fills them in */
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

/* A vertex's light, as r3_mesh_bake_lighting works it out (see r3_mesh.lighting). */
typedef struct {
    float r, g, b;
    float diffuse_r, diffuse_g, diffuse_b, slope_u, slope_v; /* normal-mapped meshes only */
} r3_vertex_light;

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
    /* A sphere around every vertex, in the mesh's own space, from r3_mesh_build_bounds (the loaders fill it in).
       A mesh whose sphere is wholly outside the view - beside it, behind the near plane, past the far plane - is
       skipped before any vertex is transformed. Radius 0 (as meshes written before these fields existed have)
       means no bounds: every vertex is transformed, as before. */
    r3_vec3 bounds_center;
    float bounds_radius;
    /* Light baked by r3_mesh_bake_lighting, one per vertex: drawing reads it instead of lighting the vertices
       again, the same pixels for less work, while the ambient light, the lights, the model matrix and the normal
       map (on or off) stay what they were at the bake. Bake again when one of them changes, or set NULL to light
       every frame, as meshes written before this field existed do. Static scenery under static lights. */
    const r3_vertex_light *lighting;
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
    uint8_t lit; /* r3_draw_mesh lights a vertex when the first triangle that is drawn needs it */
    float screen_x, screen_y, inv_w; /* projected once per vertex, when it is in front of the near plane */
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
    float far_plane; /* set by r3_set_far_plane; INFINITY while there is none (as r3_init leaves it) */
    r3_vec3 ambient;
    r3_light lights[R3_MAX_LIGHTS];
    int light_count;
    int shadow_brightness;
    uint32_t blend_phase; /* advances with every translucent draw, so stacked layers round differently */
    /* distance fog, set by r3_set_fog; off while fog_end <= fog_start (as r3_init leaves it) */
    uint16_t fog_color;
    float fog_start, fog_end;
    int band_begin, band_end; /* the rows drawn, set by r3_set_band; r3_init: all of them */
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
/*
 * Nothing further than far_plane (depth along the view direction, in world units, like the near plane) is drawn:
 * triangles and lines are cut at it, sprites whose centre is past it are left out, and meshes wholly past it are
 * skipped (see r3_mesh.bounds_radius). 0, a negative value or INFINITY: no far plane, as r3_init leaves it;
 * r3_set_camera keeps what was set. With fog, the fog's end is a good far plane: past it everything is fog colour
 * anyway, so with the background cleared to that colour and the frame drawn in order (opaque first, ALPHA from far
 * to near) the pixels stay the same, but for shadows: surfaces past the plane are not drawn, so r3_apply_shadows
 * no longer darkens them. Shadow volumes are not cut, so that the stencil counts stay closed.
 */
void r3_set_far_plane(r3_context *ctx, float far_plane);
void r3_clear(r3_context *ctx, uint16_t clear_color);
/*
 * Distance fog: from start to end (depth along the view direction, in world units) every mesh and sprite drawn
 * afterwards fades into color, linearly, per pixel; beyond end it is all fog. Opaque and ALPHA surfaces fade to
 * the colour, ADD ones fade out (they would otherwise add the fog colour on top). Clear with the same colour so
 * the background matches. end <= start turns it off. Shadows from r3_apply_shadows darken fogged pixels too.
 */
void r3_set_fog(r3_context *ctx, uint16_t color, float start, float end);
/*
 * Limits everything drawn through this context - meshes, shadows, sprites, r3_clear, r3_apply_shadows,
 * r3_fill_rect - to the rows y_begin .. y_end - 1. For drawing one frame on several threads: give each thread its
 * own context (r3_init with the same colour, depth and stencil buffers but its own scratch), set the same camera,
 * lights and fog, give each a band of its own, and let each draw the whole frame. Every pixel comes out exactly as
 * one context drawing alone would make it. With r3_draw_mesh each band transforms the vertices again (lighting
 * only those of triangles that reach it); r3_prepare_mesh does that once for all bands. Particles:
 * r3_emitter_prepare once, then r3_emitter_draw_prepared from every thread.
 */
void r3_set_band(r3_context *ctx, int y_begin, int y_end);

void r3_mesh_build_adjacency(r3_mesh *mesh, int32_t *adjacency);
/* Sets bounds_center and bounds_radius from the vertices. Again after moving them (r3_skin_apply does). */
void r3_mesh_build_bounds(r3_mesh *mesh);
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

/* Texels in a texture of this size with every mip level down to 1 x 1: about 4/3 of the base. The macro is a
   constant expression, for static arrays; the function gives the same at run time. */
#define R3_MIP_TEXELS(width_bits, height_bits)                                                                     \
    ((4 * (1 << ((width_bits) + (height_bits))) - R3_MIP_TAIL_(width_bits, height_bits)) / 3 +                    \
     R3_MIP_TAIL_(width_bits, height_bits) - 1)
#define R3_MIP_TAIL_(w, h) (1 << ((w) > (h) ? (w) - (h) : (h) - (w))) /* once the short side is 1: 1 x 2^k */
int r3_mip_chain_size(int width_bits, int height_bits);
/*
 * Builds the full mip chain after the base level, in place: texels (and alpha, if not NULL) hold the base level
 * at the start and have room for r3_mip_chain_size texels. Each level averages 2 x 2 texels of the one before,
 * colours weighted by alpha so that see-through texels do not bleed their colour into the edges.
 * alpha_cut: the cut the texture will be drawn with, or 0. Plain averages thin out an alpha-cut texture with
 * distance (a grate's bars fade below the cut); with the cut given, each level's alpha is rescaled so that the
 * same share of it passes the cut as of the base. Fills in texture, mip_levels included.
 */
void r3_texture_build_mips(r3_texture *texture, uint16_t *texels, uint8_t *alpha, int width_bits, int height_bits,
                           uint8_t alpha_cut);
/* The same for a normal map made by r3_normal_map_from_rgb or _from_height: xyz has room for 3 bytes times
   r3_mip_chain_size. Each level averages 2 x 2 normals and normalizes the result; sets map->mip_levels. */
void r3_normal_map_build_mips(r3_normal_map *map, int8_t *xyz);
void r3_draw_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model);
/*
 * r3_draw_mesh in two steps, so that bands on several threads (see r3_set_band) share the vertex work instead of
 * each doing all of it: prepare transforms and lights the vertices once into vertices (mesh->vertex_count of them,
 * the caller's), lighting those of every triangle that faces the camera anywhere on screen; draw_prepared only
 * reads them, so any number of bands can draw from them at once. Prepare after the camera and lights are set, as
 * the draw would; meshes can be prepared on different threads. The pixels are those of r3_draw_mesh.
 */
void r3_prepare_mesh(const r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, r3_clip_vertex *vertices);
/* Lights every vertex of the mesh, placed by model, under the context's ambient light and lights, into lighting
   (mesh->vertex_count of them, the caller's), exactly as r3_draw_mesh would: set mesh->lighting to it. The camera
   does not matter. mesh->lighting itself is ignored here, so baking again is always fresh. */
void r3_mesh_bake_lighting(const r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, r3_vertex_light *lighting);
void r3_draw_prepared_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_clip_vertex *vertices);
void r3_draw_shadow_volume(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, const r3_light *light, float extrusion);
void r3_apply_shadows(r3_context *ctx);

/* 2D: a rectangle in pixels, clipped to the buffer, over whatever is there (no depth). alpha 255 = solid. */
void r3_fill_rect(r3_context *ctx, int x, int y, int width, int height, uint16_t color, uint8_t alpha);

/* Draws the sprites in the order given (sort far to near for R3_BLEND_ALPHA). They are unlit: the tint is their
   colour. alpha_cut compares the texture's alpha, as for meshes. texture NULL draws solid squares. */
void r3_draw_sprites(r3_context *ctx, const r3_sprite *sprites, int count, const r3_texture *texture, r3_blend blend,
                     uint8_t alpha_cut);
/*
 * r3_draw_sprites at half resolution, for big soft particles such as smoke, dust and steam: a quarter of the
 * pixels to fill, where many layers of them stack up. The sprites are drawn into buffer, a pixel of it for each
 * 2 x 2 of the screen, with more precision than the screen has; then each screen pixel lays its buffer pixel over
 * what is there, dithered once. A screen pixel in front of every sprite drawn into its buffer pixel keeps its
 * colour, so solid edges in front of the smoke stay sharp; the smoke itself is a little blockier, and it can leak
 * a pixel past an edge behind which only some of its sprites are. ALPHA and ADD (OPAQUE draws as r3_draw_sprites
 * does); fog, alpha_cut and blend_phase as there. Only the rectangle the sprites cover is set up and written back.
 * buffer: R3_LOWRES_SPRITE_BUFFER(width, height) uint16_t, the caller's, one per thread drawing bands. Bands give
 * the pixels of one context when every band_begin and band_end is even (or the height).
 */
#define R3_LOWRES_SPRITE_BUFFER(width, height) ((size_t)(((width) + 1) / 2) * (size_t)(((height) + 1) / 2) * 6)
void r3_draw_sprites_lowres(r3_context *ctx, const r3_sprite *sprites, int count, const r3_texture *texture,
                            r3_blend blend, uint8_t alpha_cut, uint16_t *buffer);

/*
 * How 3D lines and wireframes are drawn: one pixel wide, in one colour, unlit, fogged like meshes, clipped to the
 * view. With everything but the colour zero, a line is opaque, hidden behind what was drawn before it, and writes
 * depth. A line wins a near tie (1/128 of the depth), so lines drawn onto a surface stay visible, except where they
 * see it at a grazing angle: lift those a little. Wireframe edges stay on their own mesh at any angle.
 */
typedef struct {
    uint16_t color;
    r3_blend blend;         /* OPAQUE writes depth; ALPHA and ADD do not: draw them after the opaque scene */
    uint8_t transparency;   /* ALPHA and ADD: 0 = solid, 255 = invisible */
    uint8_t always_visible; /* 1: no depth test and no depth write: gizmos, selection outlines, a cursor */
    uint8_t back_faces;     /* wireframes: also the edges of triangles that face away from the camera */
} r3_line_style;

/* Lines in world space, two points each: points[0] to points[1], points[2] to points[3], ... The pixel at the end
   of a line is left out (it belongs to a line that goes on from there), so lines that join draw it once. */
void r3_draw_lines(r3_context *ctx, const r3_vec3 *points, int line_count, const r3_line_style *style);
/*
 * The edges of a mesh's triangles: over the mesh drawn with r3_draw_mesh (they stay on its surface, also at
 * grazing angles) or on their own. Only triangles facing the camera unless style->back_faces. With adjacency
 * (r3_mesh_build_adjacency), an edge two triangles share is drawn once, which ALPHA and ADD wireframes need to
 * look even; without it such edges are drawn twice. Needs scratch for mesh->vertex_count vertices, like
 * r3_draw_mesh; the prepared variant reads the vertices of r3_prepare_mesh instead, for drawing in bands.
 */
void r3_draw_mesh_wireframe(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, const r3_line_style *style);
void r3_draw_prepared_mesh_wireframe(r3_context *ctx, const r3_mesh *mesh, const r3_clip_vertex *vertices,
                                     const r3_line_style *style);
/* 2D: a line in pixels from x0, y0 to x1, y1, both ends included, clipped to the buffer, over whatever is there
   (no depth), like r3_fill_rect. alpha 255 = solid. */
void r3_draw_line_2d(r3_context *ctx, int x0, int y0, int x1, int y1, uint16_t color, uint8_t alpha);

#endif
