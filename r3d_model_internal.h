/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_MODEL_INTERNAL_H
#define R3D_MODEL_INTERNAL_H

/* Shared by the loader files. Not part of the public API. */

#include "r3d_model.h"
#include <stddef.h>
#include <stdint.h>

#ifndef R3D_REALLOC
#include <stdlib.h>
#define R3D_REALLOC(pointer, size) realloc(pointer, size)
#define R3D_FREE(pointer) free(pointer)
#endif

#define R3I_NONE ((size_t)-1)
#define R3I_MAX_MESH_VERTICES 65535

/* Grows array (any pointer type) so it holds at least `needed` elements. 0 when out of memory. */
int r3i_reserve_raw(void *pointer_address, size_t *capacity, size_t needed, size_t element_size);
#define R3I_RESERVE(array, capacity, needed) \
    ((size_t)(needed) <= (capacity) || r3i_reserve_raw(&(array), &(capacity), (size_t)(needed), sizeof *(array)))

void r3i_error(r3_load_params *params, const char *format, ...);
/* Converts a point (scaled) and a normal (not scaled) from file space to engine space. */
void r3i_convert(r3_axis axis, float scale, r3_vec3 *position, r3_vec3 *normal);

/* ---- text ---- */
typedef struct { const char *p, *end; } r3i_cursor;

int r3i_parse_float(const char **p, const char *end, float *out);
int r3i_parse_int(const char **p, const char *end, long *out);
void r3i_skip_blank(r3i_cursor *c);   /* spaces, tabs and \r, not the line end */
void r3i_next_line(r3i_cursor *c);    /* past the next \n */
int r3i_at_line_end(r3i_cursor *c);   /* skips blanks first */
int r3i_word(r3i_cursor *c, const char **word, size_t *length);
int r3i_float(r3i_cursor *c, float *out);
int r3i_rest_of_line(r3i_cursor *c, const char **text, size_t *length); /* trimmed */
int r3i_word_is(const char *word, size_t length, const char *literal);
int r3i_equal_nocase(const char *a, size_t a_length, const char *b);

/* ---- model builder ---- */
/* What a loader knows about a material before the resolver sees it. */
typedef struct {
    r3_vec3 diffuse;
    int hidden;
    r3_blend blend;
    uint8_t alpha_cut, transparency;
    const char *alpha_file; /* not NUL-terminated; NULL when absent */
    size_t alpha_file_length;
    const char *normal_file; /* likewise */
    size_t normal_file_length;
} r3i_look;

r3i_look r3i_default_look(void);

typedef struct {
    size_t name, texture_file, alpha_file, normal_file; /* offsets into strings, R3I_NONE when absent */
    r3i_look look;                                       /* its file pointers are unused once stored */
    const r3_texture *texture;
    const r3_normal_map *normal_map;
} r3i_material_entry;

typedef struct {
    int material;
    size_t first_vertex, vertex_count, first_index, index_count;
} r3i_mesh;

typedef struct {
    r3_load_params *params;
    r3_vertex *vertices;    size_t vertex_count, vertex_capacity;
    uint16_t *indices;      size_t index_count, index_capacity;
    r3i_mesh *meshes;       size_t mesh_count, mesh_capacity;
    r3i_material_entry *materials; size_t material_count, material_capacity;
    char *strings;          size_t string_size, string_capacity;
    int failed;
} r3i_builder;

void r3i_builder_init(r3i_builder *b, r3_load_params *params);
void r3i_builder_free(r3i_builder *b);
void r3i_out_of_memory(r3i_builder *b);
size_t r3i_string(r3i_builder *b, const char *text, size_t length);
/* Finds the material by name or adds it and asks the resolver. -1 on failure. */
int r3i_material(r3i_builder *b, const char *name, size_t name_length, const char *file, size_t file_length,
                 const r3i_look *look);
void r3i_begin_mesh(r3i_builder *b, int material);
/* Makes room for `count` more vertices in the current mesh; returns 1 when that started a new mesh. */
int r3i_room(r3i_builder *b, int count);
int r3i_vertex(r3i_builder *b, const r3_vertex *v); /* index within the current mesh, -1 on failure */
void r3i_triangle(r3i_builder *b, int a, int c, int d);
/* Packs everything into one allocation. *strings receives the packed string pool, so callers can
   turn their own string offsets into pointers. */
int r3i_finish(r3i_builder *b, r3_model *model, const char **strings);

#endif
