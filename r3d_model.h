/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_MODEL_H
#define R3D_MODEL_H

/*
 * Model loaders for R3D: Wavefront OBJ (+MTL), Quake .map brushes and IQM
 * (Inter-Quake Model) with skeletal animation.
 *
 * - Every loader parses a memory buffer: no file I/O, no NUL terminator needed,
 *   so data can come straight from flash, a pak file or fread().
 * - Binary input (IQM) is read byte by byte: endian- and alignment-safe, so the
 *   same file loads on little- and big-endian CPUs and on ones that fault on
 *   unaligned access (ARM7, MIPS, SH).
 * - Malformed input fails with a message in r3_load_params.error; it never reads
 *   outside the buffer.
 * - Loaders allocate through R3D_REALLOC / R3D_FREE (realloc/free by default;
 *   define both when compiling the r3d_*.c loader files to use your own heap).
 *   The r3d.c core itself stays allocation-free.
 * - Output is in engine space: Y up, right-handed, front faces counter-clockwise,
 *   texture rows top-down (row 0 is the first row of r3_texture.texels).
 *
 * Files: r3d_model.c (shared), r3d_obj.c, r3d_map.c, r3d_iqm.c. Link the ones you use.
 */

#include "r3d.h"
#include <stddef.h>
#include <stdint.h>

typedef enum {
    R3_AXIS_DEFAULT, /* the format's own convention: OBJ Y up, MAP and IQM Z up */
    R3_AXIS_Y_UP,
    R3_AXIS_Z_UP     /* converted with (x, y, z) -> (x, z, -y) */
} r3_axis;

typedef struct {
    const char *name;          /* OBJ: usemtl name; MAP: texture name; IQM: material string */
    const char *texture_file;  /* OBJ: map_Kd path from the MTL; IQM: material string; MAP: NULL */
    r3_vec3 diffuse;           /* OBJ: Kd from the MTL; otherwise (1, 1, 1) */
    const r3_texture *texture; /* what the resolver returned; NULL draws white */
    int hidden;                /* hidden materials produce no geometry. MAP tool textures
                                  (clip, trigger, skip, nodraw...) start hidden. */
    /* How the meshes of this material blend; copied to every r3_mesh made with it. The loaders fill them in
       (OBJ: d / Tr below 1 make it R3_BLEND_ALPHA; MAP: a texture named {... is alpha cut at 128, the
       Half-Life convention), and the resolver may change them. */
    const char *alpha_file;    /* OBJ: map_d path from the MTL (the alpha the texture should carry); else NULL */
    r3_blend blend;
    uint8_t alpha_cut;
    uint8_t transparency;
    /* Normal mapping: the resolver sets normal_map (it may use normal_file, OBJ's map_Bump / bump / norm), and
       the loader then builds tangents for every mesh of the material. */
    const char *normal_file;
    const r3_normal_map *normal_map;
} r3_material;

/* Called once per material while loading. Return the texture to draw it with (or NULL),
   and set material->hidden to drop or keep its geometry. The material's strings are
   valid during the call only. MAP texture coordinates are computed from the size of the
   texture returned here (64x64 when NULL), so return one with the original size. */
typedef const r3_texture *(*r3_texture_resolver)(void *user, r3_material *material);

typedef struct {
    r3_texture_resolver resolve_texture; /* optional */
    void *user;
    float scale;      /* engine units per file unit; 0 = 1 (OBJ, IQM) or 1/32 (MAP) */
    float subdivide;  /* MAP: cut faces into cells this many map units wide, so per-vertex lighting has
                         vertices to work with (64 is a good start); 0 = whole faces */
    r3_axis up_axis;
    char error[128];  /* out: why loading failed */
} r3_load_params;

typedef struct {
    r3_mesh *meshes;      /* one per material (more when a material passes 65535 vertices) */
    int *mesh_material;   /* index into materials, per mesh */
    int mesh_count;
    r3_material *materials;
    int material_count;
    int vertex_count, triangle_count;
    int max_vertex_count; /* r3_init's scratch must hold this many; twice as many for shadow volumes */
    r3_vec3 bounds_min, bounds_max;
    void *memory;
} r3_model;

void r3_model_free(r3_model *model);

/* ---- OBJ ------------------------------------------------------------------------------
   Polygons are fan-triangulated, negative (relative) indices work, vertices are shared
   per material, and corners without a normal get a smooth one. mtl may be NULL. */
int r3_load_obj(r3_model *model, const char *obj, size_t obj_size, const char *mtl, size_t mtl_size,
                r3_load_params *params);

/* ---- Quake .map -----------------------------------------------------------------------
   Quake, Quake 2/3 and Valve 220 face lines. Brushes are turned into polygons by plane
   clipping; brushDef / patchDef blocks are skipped. Geometry is grouped per entity and
   material, so a door (func_door) is its own range of meshes. */
typedef struct { const char *key, *value; } r3_map_pair;

typedef struct {
    const char *classname;  /* "" when the entity has none */
    const r3_map_pair *pairs;
    int pair_count;
    int first_mesh, mesh_count;  /* this entity's brushes within map.model.meshes */
} r3_map_entity;

typedef struct {
    r3_model model;
    r3_map_entity *entities;
    int entity_count;
    float scale;
    r3_axis up_axis;
    void *memory;
} r3_map;

int r3_load_map(r3_map *map, const char *text, size_t size, r3_load_params *params);
void r3_map_free(r3_map *map);
const char *r3_map_value(const r3_map_entity *entity, const char *key); /* NULL when missing */
/* Reads an "x y z" value (such as "origin") and converts it to engine space. */
int r3_map_point(const r3_map *map, const r3_map_entity *entity, const char *key, r3_vec3 *out);

/* ---- IQM (skeletal animation) ---------------------------------------------------------
   Version 2 files as written by the IQM Blender exporter and iqm tool: float positions,
   normals and texture coordinates, up to four bone influences per vertex. */
typedef struct {
    const char *name;
    int first_frame, frame_count;
    float framerate;
    int loop;
} r3_animation;

typedef struct {
    r3_model model;           /* the bind pose */
    int joint_count;
    const char **joint_names;
    const int *joint_parents; /* -1 for a root; a parent always comes before its children */
    r3_animation *animations;
    int animation_count;
    int frame_count;
    const float *frames;      /* frame_count * joint_count matrices, 3x4 column-major (12 floats) */
    const uint8_t *blend_indices, *blend_weights; /* 4 per model vertex; weights sum to 255 */
    void *memory;
} r3_skin;

int r3_load_iqm(r3_skin *skin, const void *data, size_t size, r3_load_params *params);
void r3_skin_free(r3_skin *skin);
int r3_skin_find_animation(const r3_skin *skin, const char *name); /* -1 when missing */

/* One animated copy of a skin. Draw instance.meshes with r3_draw_mesh. */
typedef struct {
    const r3_skin *skin;
    r3_mesh *meshes;     /* same layout as skin->model.meshes, pointing at the skinned vertices */
    r3_vertex *vertices;
    float *tangents;     /* skinned tangents (4 per vertex) when the skin has normal-mapped meshes, else NULL */
    r3_mat4 *joints;     /* skinning matrix per joint: written by sample, read by apply */
    void *memory;
} r3_skin_instance;

int r3_skin_instance_init(r3_skin_instance *instance, const r3_skin *skin);
void r3_skin_instance_free(r3_skin_instance *instance);
/* animation < 0 gives the bind pose. Looping animations wrap, the others hold the last frame. */
void r3_skin_sample(r3_skin_instance *instance, int animation, float seconds);
void r3_skin_apply(r3_skin_instance *instance);

#endif
