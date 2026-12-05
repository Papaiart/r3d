/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d_model_internal.h"
#include <float.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

int r3i_reserve_raw(void *pointer_address, size_t *capacity, size_t needed, size_t element_size)
{
    size_t new_capacity = *capacity ? *capacity : 16;
    while (new_capacity < needed) {
        if (new_capacity > (size_t)-1 / 2) return 0;
        new_capacity *= 2;
    }
    if (new_capacity > (size_t)-1 / element_size) return 0;
    void *data;
    memcpy(&data, pointer_address, sizeof data);
    data = R3D_REALLOC(data, new_capacity * element_size);
    if (!data) return 0;
    memcpy(pointer_address, &data, sizeof data);
    *capacity = new_capacity;
    return 1;
}

void r3i_error(r3_load_params *params, const char *format, ...)
{
    if (!params || params->error[0]) return; /* keep the first, most specific message */
    va_list args;
    va_start(args, format);
    vsnprintf(params->error, sizeof params->error, format, args);
    va_end(args);
}

void r3i_convert(r3_axis axis, float scale, r3_vec3 *position, r3_vec3 *normal)
{
    if (axis == R3_AXIS_Z_UP) {
        if (position) { float y = position->y; position->y = position->z; position->z = -y; }
        if (normal) { float y = normal->y; normal->y = normal->z; normal->z = -y; }
    }
    if (position) { position->x *= scale; position->y *= scale; position->z *= scale; }
}

/* ---- text ---------------------------------------------------------------------------- */

static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_blank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\f' || c == '\v'; }

/* Locale-independent (a comma-decimal locale cannot break it) and bounded by `end`. */
int r3i_parse_float(const char **cursor, const char *end, float *out)
{
    const char *p = *cursor;
    int negative = 0, digits = 0, exponent = 0;
    uint64_t mantissa = 0;
    if (p < end && (*p == '+' || *p == '-')) negative = *p++ == '-';
    for (; p < end && is_digit(*p); p++, digits++) {
        if (mantissa < 100000000000000000ull) mantissa = mantissa * 10 + (uint64_t)(*p - '0');
        else exponent++;
    }
    if (p < end && *p == '.') {
        for (p++; p < end && is_digit(*p); p++, digits++)
            if (mantissa < 100000000000000000ull) { mantissa = mantissa * 10 + (uint64_t)(*p - '0'); exponent--; }
    }
    if (!digits) return 0;
    if (p < end && (*p == 'e' || *p == 'E')) {
        const char *q = p + 1;
        int exponent_negative = 0, value = 0;
        if (q < end && (*q == '+' || *q == '-')) exponent_negative = *q++ == '-';
        if (q < end && is_digit(*q)) {
            for (; q < end && is_digit(*q); q++) if (value < 10000) value = value * 10 + (*q - '0');
            exponent += exponent_negative ? -value : value;
            p = q;
        }
    }
    if (mantissa == 0) exponent = 0; /* 0e999 must not become 0 * inf */
    double result = (double)mantissa, power = 10.0;
    int magnitude = exponent < 0 ? -exponent : exponent;
    double factor = 1.0;
    for (; magnitude && factor < 1e300; magnitude >>= 1, power *= power) if (magnitude & 1) factor *= power;
    result = exponent < 0 ? result / factor : result * factor;
    if (result > FLT_MAX) result = FLT_MAX;
    *out = (float)(negative ? -result : result);
    *cursor = p;
    return 1;
}

int r3i_parse_int(const char **cursor, const char *end, long *out)
{
    const char *p = *cursor;
    int negative = 0;
    long value = 0;
    if (p < end && (*p == '+' || *p == '-')) negative = *p++ == '-';
    if (p >= end || !is_digit(*p)) return 0;
    for (; p < end && is_digit(*p); p++) if (value < 100000000L) value = value * 10 + (*p - '0');
    *out = negative ? -value : value;
    *cursor = p;
    return 1;
}

void r3i_skip_blank(r3i_cursor *c) { while (c->p < c->end && is_blank(*c->p)) c->p++; }

void r3i_next_line(r3i_cursor *c)
{
    while (c->p < c->end && *c->p != '\n') c->p++;
    if (c->p < c->end) c->p++;
}

int r3i_at_line_end(r3i_cursor *c)
{
    r3i_skip_blank(c);
    return c->p >= c->end || *c->p == '\n';
}

int r3i_word(r3i_cursor *c, const char **word, size_t *length)
{
    if (r3i_at_line_end(c)) return 0;
    const char *start = c->p;
    while (c->p < c->end && !is_blank(*c->p) && *c->p != '\n') c->p++;
    *word = start;
    *length = (size_t)(c->p - start);
    return 1;
}

int r3i_float(r3i_cursor *c, float *out)
{
    if (r3i_at_line_end(c)) return 0;
    return r3i_parse_float(&c->p, c->end, out);
}

int r3i_rest_of_line(r3i_cursor *c, const char **text, size_t *length)
{
    if (r3i_at_line_end(c)) return 0;
    const char *start = c->p, *last = c->p;
    while (c->p < c->end && *c->p != '\n') {
        if (!is_blank(*c->p)) last = c->p;
        c->p++;
    }
    *text = start;
    *length = (size_t)(last - start) + 1;
    return 1;
}

int r3i_word_is(const char *word, size_t length, const char *literal)
{
    return strlen(literal) == length && memcmp(word, literal, length) == 0;
}

int r3i_equal_nocase(const char *a, size_t a_length, const char *b)
{
    size_t i = 0;
    for (; i < a_length && b[i]; i++) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'Z') y = (char)(y - 'A' + 'a');
        if (x != y) return 0;
    }
    return i == a_length && !b[i];
}

/* ---- builder ------------------------------------------------------------------------- */

void r3i_builder_init(r3i_builder *b, r3_load_params *params)
{
    memset(b, 0, sizeof *b);
    b->params = params;
}

void r3i_builder_free(r3i_builder *b)
{
    R3D_FREE(b->vertices);
    R3D_FREE(b->indices);
    R3D_FREE(b->meshes);
    R3D_FREE(b->materials);
    R3D_FREE(b->strings);
    memset(b, 0, sizeof *b);
}

void r3i_out_of_memory(r3i_builder *b)
{
    if (!b->failed) r3i_error(b->params, "out of memory");
    b->failed = 1;
}

size_t r3i_string(r3i_builder *b, const char *text, size_t length)
{
    if (b->failed) return R3I_NONE;
    if (!R3I_RESERVE(b->strings, b->string_capacity, b->string_size + length + 1)) {
        r3i_out_of_memory(b);
        return R3I_NONE;
    }
    size_t offset = b->string_size;
    if (length) memcpy(b->strings + offset, text, length);
    b->strings[offset + length] = '\0';
    b->string_size += length + 1;
    return offset;
}

r3i_look r3i_default_look(void)
{
    r3i_look look;
    memset(&look, 0, sizeof look);
    look.diffuse = r3_vec3_make(1.0f, 1.0f, 1.0f);
    return look;
}

int r3i_material(r3i_builder *b, const char *name, size_t name_length, const char *file, size_t file_length,
                 const r3i_look *look)
{
    if (b->failed) return -1;
    for (size_t i = 0; i < b->material_count; i++) {
        const char *existing = b->strings + b->materials[i].name;
        if (strlen(existing) == name_length && memcmp(existing, name, name_length) == 0) return (int)i;
    }
    if (b->material_count >= 0x7FFFFFF || !R3I_RESERVE(b->materials, b->material_capacity, b->material_count + 1)) {
        r3i_out_of_memory(b);
        return -1;
    }
    r3i_material_entry *m = &b->materials[b->material_count];
    m->name = r3i_string(b, name, name_length);
    m->texture_file = file ? r3i_string(b, file, file_length) : R3I_NONE;
    m->alpha_file = look->alpha_file ? r3i_string(b, look->alpha_file, look->alpha_file_length) : R3I_NONE;
    m->normal_file = look->normal_file ? r3i_string(b, look->normal_file, look->normal_file_length) : R3I_NONE;
    m->look = *look;
    m->look.alpha_file = m->look.normal_file = NULL;
    m->texture = NULL;
    m->normal_map = NULL;
    if (b->failed) return -1;
    if (b->params && b->params->resolve_texture) {
        r3_material view;
        view.name = b->strings + m->name;
        view.texture_file = m->texture_file == R3I_NONE ? NULL : b->strings + m->texture_file;
        view.alpha_file = m->alpha_file == R3I_NONE ? NULL : b->strings + m->alpha_file;
        view.normal_file = m->normal_file == R3I_NONE ? NULL : b->strings + m->normal_file;
        view.normal_map = NULL;
        view.diffuse = look->diffuse;
        view.texture = NULL;
        view.hidden = look->hidden;
        view.blend = look->blend;
        view.alpha_cut = look->alpha_cut;
        view.transparency = look->transparency;
        m->texture = b->params->resolve_texture(b->params->user, &view);
        m->look.hidden = view.hidden;
        m->look.blend = view.blend;
        m->look.alpha_cut = view.alpha_cut;
        m->look.transparency = view.transparency;
        m->normal_map = view.normal_map;
    }
    return (int)b->material_count++;
}

void r3i_begin_mesh(r3i_builder *b, int material)
{
    if (b->failed) return;
    if (!R3I_RESERVE(b->meshes, b->mesh_capacity, b->mesh_count + 1)) {
        r3i_out_of_memory(b);
        return;
    }
    r3i_mesh *mesh = &b->meshes[b->mesh_count++];
    mesh->material = material;
    mesh->first_vertex = b->vertex_count;
    mesh->vertex_count = 0;
    mesh->first_index = b->index_count;
    mesh->index_count = 0;
}

int r3i_room(r3i_builder *b, int count)
{
    if (b->failed || !b->mesh_count) return 0;
    r3i_mesh *mesh = &b->meshes[b->mesh_count - 1];
    if (mesh->vertex_count + (size_t)count <= R3I_MAX_MESH_VERTICES) return 0;
    r3i_begin_mesh(b, mesh->material);
    return 1;
}

int r3i_vertex(r3i_builder *b, const r3_vertex *v)
{
    if (b->failed || !b->mesh_count) return -1;
    r3i_mesh *mesh = &b->meshes[b->mesh_count - 1];
    if (mesh->vertex_count >= R3I_MAX_MESH_VERTICES) {
        r3i_error(b->params, "a mesh needs more than %d vertices", R3I_MAX_MESH_VERTICES);
        b->failed = 1;
        return -1;
    }
    if (!R3I_RESERVE(b->vertices, b->vertex_capacity, b->vertex_count + 1)) {
        r3i_out_of_memory(b);
        return -1;
    }
    b->vertices[b->vertex_count++] = *v;
    return (int)mesh->vertex_count++;
}

void r3i_triangle(r3i_builder *b, int a, int c, int d)
{
    if (b->failed || !b->mesh_count || a == c || c == d || a == d) return;
    if (!R3I_RESERVE(b->indices, b->index_capacity, b->index_count + 3)) {
        r3i_out_of_memory(b);
        return;
    }
    b->indices[b->index_count++] = (uint16_t)a;
    b->indices[b->index_count++] = (uint16_t)c;
    b->indices[b->index_count++] = (uint16_t)d;
    b->meshes[b->mesh_count - 1].index_count += 3;
}

static size_t align_up(size_t value) { return (value + 15) & ~(size_t)15; }

int r3i_finish(r3i_builder *b, r3_model *model, const char **strings)
{
    memset(model, 0, sizeof *model);
    if (b->failed) return 0;
    if (b->vertex_count > 0x7FFFFFFF || b->index_count / 3 > 0x7FFFFFFF) {
        r3i_error(b->params, "model too large");
        return 0;
    }
    size_t meshes_at = 0;
    size_t materials_at = align_up(meshes_at + b->mesh_count * sizeof(r3_mesh));
    size_t mesh_material_at = align_up(materials_at + b->material_count * sizeof(r3_material));
    size_t vertices_at = align_up(mesh_material_at + b->mesh_count * sizeof(int));
    size_t indices_at = align_up(vertices_at + b->vertex_count * sizeof(r3_vertex));
    size_t tangent_vertices = 0; /* tangents run parallel to all vertices, filled only for normal-mapped meshes */
    for (size_t i = 0; i < b->mesh_count; i++)
        if (b->materials[b->meshes[i].material].normal_map) tangent_vertices = b->vertex_count;
    size_t tangents_at = align_up(indices_at + b->index_count * sizeof(uint16_t));
    size_t strings_at = align_up(tangents_at + tangent_vertices * 4 * sizeof(float));
    size_t total = strings_at + b->string_size + 1;

    unsigned char *block = (unsigned char *)R3D_REALLOC(NULL, total);
    if (!block) {
        r3i_out_of_memory(b);
        return 0;
    }
    r3_mesh *meshes = (r3_mesh *)(void *)(block + meshes_at);
    r3_material *materials = (r3_material *)(void *)(block + materials_at);
    int *mesh_material = (int *)(void *)(block + mesh_material_at);
    r3_vertex *vertices = (r3_vertex *)(void *)(block + vertices_at);
    uint16_t *indices = (uint16_t *)(void *)(block + indices_at);
    float *tangents = (float *)(void *)(block + tangents_at);
    char *pool = (char *)(block + strings_at);

    if (b->vertex_count) memcpy(vertices, b->vertices, b->vertex_count * sizeof *vertices);
    if (b->index_count) memcpy(indices, b->indices, b->index_count * sizeof *indices);
    if (b->string_size) memcpy(pool, b->strings, b->string_size);
    pool[b->string_size] = '\0';

    for (size_t i = 0; i < b->material_count; i++) {
        const r3i_material_entry *source = &b->materials[i];
        materials[i].name = pool + source->name;
        materials[i].texture_file = source->texture_file == R3I_NONE ? NULL : pool + source->texture_file;
        materials[i].alpha_file = source->alpha_file == R3I_NONE ? NULL : pool + source->alpha_file;
        materials[i].diffuse = source->look.diffuse;
        materials[i].texture = source->texture;
        materials[i].hidden = source->look.hidden;
        materials[i].blend = source->look.blend;
        materials[i].alpha_cut = source->look.alpha_cut;
        materials[i].transparency = source->look.transparency;
        materials[i].normal_file = source->normal_file == R3I_NONE ? NULL : pool + source->normal_file;
        materials[i].normal_map = source->normal_map;
    }
    int max_vertex_count = 0;
    for (size_t i = 0; i < b->mesh_count; i++) {
        const r3i_mesh *source = &b->meshes[i];
        r3_mesh *mesh = &meshes[i];
        mesh->vertices = vertices + source->first_vertex;
        mesh->indices = indices + source->first_index;
        mesh->adjacency = NULL;
        mesh->vertex_count = (int)source->vertex_count;
        mesh->triangle_count = (int)(source->index_count / 3);
        mesh->texture = b->materials[source->material].texture;
        mesh->lightmap = NULL;
        mesh->blend = b->materials[source->material].look.blend;
        mesh->alpha_cut = b->materials[source->material].look.alpha_cut;
        mesh->transparency = b->materials[source->material].look.transparency;
        mesh->normal_map = b->materials[source->material].normal_map;
        mesh->tangents = NULL;
        mesh->lighting = NULL;
        if (mesh->normal_map) {
            float *own = tangents + source->first_vertex * 4;
            r3_mesh_build_tangents(mesh, own);
            mesh->tangents = own;
        }
        r3_mesh_build_bounds(mesh);
        mesh_material[i] = source->material;
        if (mesh->vertex_count > max_vertex_count) max_vertex_count = mesh->vertex_count;
    }

    r3_vec3 low = r3_vec3_make(0.0f, 0.0f, 0.0f), high = low;
    for (size_t i = 0; i < b->vertex_count; i++) {
        r3_vec3 p = vertices[i].position;
        if (i == 0) { low = high = p; continue; }
        if (p.x < low.x) low.x = p.x;
        if (p.y < low.y) low.y = p.y;
        if (p.z < low.z) low.z = p.z;
        if (p.x > high.x) high.x = p.x;
        if (p.y > high.y) high.y = p.y;
        if (p.z > high.z) high.z = p.z;
    }

    model->meshes = meshes;
    model->mesh_material = mesh_material;
    model->mesh_count = (int)b->mesh_count;
    model->materials = materials;
    model->material_count = (int)b->material_count;
    model->vertex_count = (int)b->vertex_count;
    model->triangle_count = (int)(b->index_count / 3);
    model->max_vertex_count = max_vertex_count;
    model->bounds_min = low;
    model->bounds_max = high;
    model->memory = block;
    if (strings) *strings = pool;
    return 1;
}

void r3_model_free(r3_model *model)
{
    if (!model) return;
    R3D_FREE(model->memory);
    memset(model, 0, sizeof *model);
}
