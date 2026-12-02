/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d_model_internal.h"
#include <string.h>

typedef struct { int position, texcoord, normal; } obj_corner; /* texcoord/normal -1 when absent */
typedef struct { size_t first_corner; int corner_count, material; } obj_face;
typedef struct { size_t name, file, alpha_file, normal_file; r3_vec3 diffuse; float opacity; } mtl_entry;
typedef struct { int position, texcoord, normal, local; } corner_slot;

typedef struct {
    r3i_builder builder;
    r3_vec3 *positions;  size_t position_count, position_capacity;
    float *texcoords;    size_t texcoord_count, texcoord_capacity; /* pairs */
    r3_vec3 *normals;    size_t normal_count, normal_capacity;
    obj_corner *corners; size_t corner_count, corner_capacity;
    obj_face *faces;     size_t face_count, face_capacity;
    mtl_entry *mtl;      size_t mtl_count, mtl_capacity;
    char *mtl_strings;   size_t mtl_string_size, mtl_string_capacity;
    r3_vec3 *generated_normals;
    corner_slot *slots;
    int *local, *order, *material_first;
} obj_state;

static void obj_state_free(obj_state *s)
{
    r3i_builder_free(&s->builder);
    R3D_FREE(s->positions);
    R3D_FREE(s->texcoords);
    R3D_FREE(s->normals);
    R3D_FREE(s->corners);
    R3D_FREE(s->faces);
    R3D_FREE(s->mtl);
    R3D_FREE(s->mtl_strings);
    R3D_FREE(s->generated_normals);
    R3D_FREE(s->slots);
    R3D_FREE(s->local);
    R3D_FREE(s->order);
    R3D_FREE(s->material_first);
}

static size_t mtl_string(obj_state *s, const char *text, size_t length)
{
    if (!R3I_RESERVE(s->mtl_strings, s->mtl_string_capacity, s->mtl_string_size + length + 1)) {
        r3i_out_of_memory(&s->builder);
        return R3I_NONE;
    }
    size_t offset = s->mtl_string_size;
    memcpy(s->mtl_strings + offset, text, length);
    s->mtl_strings[offset + length] = '\0';
    s->mtl_string_size += length + 1;
    return offset;
}

/* map_Kd may carry options ("-s 1 1 1 file.png"); then the file is the last word. */
static void texture_path(r3i_cursor *c, const char **path, size_t *length)
{
    if (!r3i_rest_of_line(c, path, length)) { *length = 0; return; }
    if (**path != '-') return;
    const char *end = *path + *length, *start = end;
    while (start > *path && start[-1] != ' ' && start[-1] != '\t') start--;
    *path = start;
    *length = (size_t)(end - start);
}

static void parse_mtl(obj_state *s, const char *text, size_t size)
{
    r3i_cursor c = { text, text + size };
    mtl_entry *current = NULL;
    while (c.p < c.end && !s->builder.failed) {
        const char *word, *value;
        size_t length, value_length;
        if (!r3i_word(&c, &word, &length)) { r3i_next_line(&c); continue; }
        if (r3i_word_is(word, length, "newmtl")) {
            current = NULL;
            if (r3i_rest_of_line(&c, &value, &value_length)) {
                if (!R3I_RESERVE(s->mtl, s->mtl_capacity, s->mtl_count + 1)) { r3i_out_of_memory(&s->builder); break; }
                current = &s->mtl[s->mtl_count++];
                current->name = mtl_string(s, value, value_length);
                current->file = R3I_NONE;
                current->alpha_file = R3I_NONE;
                current->normal_file = R3I_NONE;
                current->diffuse = r3_vec3_make(1.0f, 1.0f, 1.0f);
                current->opacity = 1.0f;
            }
        } else if (current && r3i_word_is(word, length, "Kd")) {
            float rgb[3];
            if (r3i_float(&c, &rgb[0]) && r3i_float(&c, &rgb[1]) && r3i_float(&c, &rgb[2]))
                current->diffuse = r3_vec3_make(rgb[0], rgb[1], rgb[2]);
        } else if (current && r3i_word_is(word, length, "map_Kd")) {
            texture_path(&c, &value, &value_length);
            if (value_length) current->file = mtl_string(s, value, value_length);
        } else if (current && (r3i_word_is(word, length, "map_Bump") || r3i_word_is(word, length, "map_bump") ||
                               r3i_word_is(word, length, "bump") || r3i_word_is(word, length, "norm"))) {
            texture_path(&c, &value, &value_length); /* "-bm 1 file.png": the file is the last word */
            if (value_length) current->normal_file = mtl_string(s, value, value_length);
        } else if (current && r3i_word_is(word, length, "map_d")) {
            texture_path(&c, &value, &value_length);
            if (value_length) current->alpha_file = mtl_string(s, value, value_length);
        } else if (current && (r3i_word_is(word, length, "d") || r3i_word_is(word, length, "Tr"))) {
            float value_read;
            if (r3i_float(&c, &value_read)) current->opacity = length == 1 ? value_read : 1.0f - value_read; /* Tr = 1 - d */
        }
        r3i_next_line(&c);
    }
}

static int use_material(obj_state *s, const char *name, size_t length)
{
    for (size_t i = 0; i < s->mtl_count; i++) {
        const mtl_entry *entry = &s->mtl[i];
        if (entry->name == R3I_NONE) continue;
        const char *entry_name = s->mtl_strings + entry->name;
        if (strlen(entry_name) != length || memcmp(entry_name, name, length) != 0) continue;
        const char *file = entry->file == R3I_NONE ? NULL : s->mtl_strings + entry->file;
        r3i_look look = r3i_default_look();
        look.diffuse = entry->diffuse;
        if (entry->alpha_file != R3I_NONE) {
            look.alpha_file = s->mtl_strings + entry->alpha_file;
            look.alpha_file_length = strlen(look.alpha_file);
        }
        if (entry->normal_file != R3I_NONE) {
            look.normal_file = s->mtl_strings + entry->normal_file;
            look.normal_file_length = strlen(look.normal_file);
        }
        float opacity = entry->opacity < 0.0f ? 0.0f : entry->opacity > 1.0f ? 1.0f : entry->opacity;
        if (opacity < 1.0f) { /* d 0.5 -> half see-through */
            look.blend = R3_BLEND_ALPHA;
            look.transparency = (uint8_t)((1.0f - opacity) * 255.0f + 0.5f);
        }
        return r3i_material(&s->builder, name, length, file, file ? strlen(file) : 0, &look);
    }
    r3i_look look = r3i_default_look();
    return r3i_material(&s->builder, name, length, NULL, 0, &look);
}

/* "7", "7/2", "7//3", "7/2/3"; negative numbers count back from the latest element. */
static int parse_corner(obj_state *s, const char *word, size_t length, obj_corner *out)
{
    const char *p = word, *end = word + length;
    long values[3] = { 0, 0, 0 };
    size_t counts[3] = { s->position_count, s->texcoord_count, s->normal_count };
    int present[3] = { 0, 0, 0 };
    if (!r3i_parse_int(&p, end, &values[0])) return 0;
    present[0] = 1;
    if (p < end && *p == '/') {
        p++;
        if (p < end && *p != '/') {
            if (!r3i_parse_int(&p, end, &values[1])) return 0;
            present[1] = 1;
        }
        if (p < end && *p == '/') {
            p++;
            if (!r3i_parse_int(&p, end, &values[2])) return 0;
            present[2] = 1;
        }
    }
    if (p != end) return 0;
    int resolved[3] = { -1, -1, -1 };
    for (int i = 0; i < 3; i++) {
        if (!present[i]) continue;
        long v = values[i];
        if (v > 0) resolved[i] = (int)(v - 1);                 /* checked against the final counts later */
        else if (v < 0 && (size_t)-v <= counts[i]) resolved[i] = (int)((long)counts[i] + v);
        else return 0;
    }
    out->position = resolved[0];
    out->texcoord = resolved[1];
    out->normal = resolved[2];
    return 1;
}

static void parse_obj(obj_state *s, const char *text, size_t size)
{
    r3i_cursor c = { text, text + size };
    int material = -1;
    while (c.p < c.end && !s->builder.failed) {
        const char *word;
        size_t length;
        if (!r3i_word(&c, &word, &length)) { r3i_next_line(&c); continue; }
        if (r3i_word_is(word, length, "v") || r3i_word_is(word, length, "vn")) {
            int is_normal = length == 2;
            float xyz[3] = { 0.0f, 0.0f, 0.0f };
            for (int i = 0; i < 3; i++) if (!r3i_float(&c, &xyz[i])) break;
            if (is_normal) {
                if (!R3I_RESERVE(s->normals, s->normal_capacity, s->normal_count + 1)) { r3i_out_of_memory(&s->builder); break; }
                s->normals[s->normal_count++] = r3_vec3_make(xyz[0], xyz[1], xyz[2]);
            } else {
                if (!R3I_RESERVE(s->positions, s->position_capacity, s->position_count + 1)) { r3i_out_of_memory(&s->builder); break; }
                s->positions[s->position_count++] = r3_vec3_make(xyz[0], xyz[1], xyz[2]);
            }
        } else if (r3i_word_is(word, length, "vt")) {
            float uv[2] = { 0.0f, 0.0f };
            if (r3i_float(&c, &uv[0])) r3i_float(&c, &uv[1]);
            if (!R3I_RESERVE(s->texcoords, s->texcoord_capacity, (s->texcoord_count + 1) * 2)) { r3i_out_of_memory(&s->builder); break; }
            s->texcoords[s->texcoord_count * 2] = uv[0];
            s->texcoords[s->texcoord_count * 2 + 1] = uv[1];
            s->texcoord_count++;
        } else if (r3i_word_is(word, length, "usemtl")) {
            const char *name;
            size_t name_length;
            if (r3i_rest_of_line(&c, &name, &name_length)) material = use_material(s, name, name_length);
        } else if (r3i_word_is(word, length, "f") || r3i_word_is(word, length, "fo")) {
            if (material < 0) material = use_material(s, "default", 7);
            obj_face face = { s->corner_count, 0, material };
            int valid = 1;
            const char *token;
            size_t token_length;
            while (r3i_word(&c, &token, &token_length)) {
                obj_corner corner;
                if (!parse_corner(s, token, token_length, &corner)) { valid = 0; break; }
                if (!R3I_RESERVE(s->corners, s->corner_capacity, s->corner_count + 1)) { r3i_out_of_memory(&s->builder); valid = 0; break; }
                s->corners[s->corner_count++] = corner;
                face.corner_count++;
            }
            if (valid && face.corner_count >= 3 && material >= 0) {
                if (!R3I_RESERVE(s->faces, s->face_capacity, s->face_count + 1)) { r3i_out_of_memory(&s->builder); break; }
                s->faces[s->face_count++] = face;
            } else {
                s->corner_count = face.first_corner; /* drop the malformed face */
            }
        }
        r3i_next_line(&c);
    }
}

static int face_is_valid(const obj_state *s, const obj_face *face)
{
    for (int i = 0; i < face->corner_count; i++) {
        const obj_corner *k = &s->corners[face->first_corner + (size_t)i];
        if (k->position < 0 || (size_t)k->position >= s->position_count) return 0;
        if (k->texcoord >= 0 && (size_t)k->texcoord >= s->texcoord_count) return 0;
        if (k->normal >= 0 && (size_t)k->normal >= s->normal_count) return 0;
    }
    return 1;
}

/* Area-weighted smooth normals for corners that do not name one. */
static int generate_normals(obj_state *s)
{
    int needed = 0;
    for (size_t i = 0; i < s->corner_count && !needed; i++) needed = s->corners[i].normal < 0;
    if (!needed) return 1;
    s->generated_normals = (r3_vec3 *)R3D_REALLOC(NULL, (s->position_count ? s->position_count : 1) * sizeof(r3_vec3));
    if (!s->generated_normals) { r3i_out_of_memory(&s->builder); return 0; }
    memset(s->generated_normals, 0, s->position_count * sizeof(r3_vec3));
    for (size_t f = 0; f < s->face_count; f++) {
        const obj_face *face = &s->faces[f];
        if (!face_is_valid(s, face)) continue;
        r3_vec3 n = r3_vec3_make(0.0f, 0.0f, 0.0f);
        for (int i = 0; i < face->corner_count; i++) { /* Newell's method: robust for any planar-ish polygon */
            r3_vec3 a = s->positions[s->corners[face->first_corner + (size_t)i].position];
            r3_vec3 b = s->positions[s->corners[face->first_corner + (size_t)((i + 1) % face->corner_count)].position];
            n.x += (a.y - b.y) * (a.z + b.z);
            n.y += (a.z - b.z) * (a.x + b.x);
            n.z += (a.x - b.x) * (a.y + b.y);
        }
        for (int i = 0; i < face->corner_count; i++) {
            r3_vec3 *sum = &s->generated_normals[s->corners[face->first_corner + (size_t)i].position];
            sum->x += n.x; sum->y += n.y; sum->z += n.z;
        }
    }
    for (size_t i = 0; i < s->position_count; i++) s->generated_normals[i] = r3_vec3_normalize(s->generated_normals[i]);
    return 1;
}

static uint32_t corner_hash(const obj_corner *k)
{
    uint32_t h = (uint32_t)k->position * 73856093u ^ (uint32_t)k->texcoord * 19349663u ^ (uint32_t)k->normal * 83492791u;
    return h ^ (h >> 15);
}

static void emit(obj_state *s, r3_axis axis, float scale)
{
    r3i_builder *b = &s->builder;
    int material_count = (int)b->material_count;
    s->material_first = (int *)R3D_REALLOC(NULL, (size_t)(material_count + 1) * sizeof(int));
    s->order = (int *)R3D_REALLOC(NULL, (s->face_count ? s->face_count : 1) * sizeof(int));
    if (!s->material_first || !s->order) { r3i_out_of_memory(b); return; }

    /* counting sort of faces by material: one mesh per material, however often usemtl switches */
    memset(s->material_first, 0, (size_t)(material_count + 1) * sizeof(int));
    for (size_t f = 0; f < s->face_count; f++) s->material_first[s->faces[f].material + 1]++;
    int max_corners = 3;
    for (int m = 0; m < material_count; m++) s->material_first[m + 1] += s->material_first[m];
    {
        int *cursor = (int *)R3D_REALLOC(NULL, (size_t)(material_count + 1) * sizeof(int));
        if (!cursor) { r3i_out_of_memory(b); return; }
        memcpy(cursor, s->material_first, (size_t)(material_count + 1) * sizeof(int));
        for (size_t f = 0; f < s->face_count; f++) {
            s->order[cursor[s->faces[f].material]++] = (int)f;
            if (s->faces[f].corner_count > max_corners) max_corners = s->faces[f].corner_count;
        }
        R3D_FREE(cursor);
    }

    /* A mesh holds at most min(its corners, 65535) distinct vertices: keep the table at most half full. */
    size_t largest_corners = 0;
    for (int m = 0; m < material_count; m++) {
        size_t corners = 0;
        for (int o = s->material_first[m]; o < s->material_first[m + 1]; o++)
            corners += (size_t)s->faces[s->order[o]].corner_count;
        if (corners > largest_corners) largest_corners = corners;
    }
    size_t slot_count = 64;
    size_t wanted = largest_corners < 65536 ? largest_corners * 2 : 2 * 65536;
    while (slot_count < wanted) slot_count *= 2;
    s->slots = (corner_slot *)R3D_REALLOC(NULL, slot_count * sizeof(corner_slot));
    s->local = (int *)R3D_REALLOC(NULL, (size_t)max_corners * sizeof(int));
    if (!s->slots || !s->local) { r3i_out_of_memory(b); return; }

    for (int m = 0; m < material_count && !b->failed; m++) {
        if (s->material_first[m] == s->material_first[m + 1] || b->materials[m].look.hidden) continue;
        r3i_begin_mesh(b, m);
        int reset = 1;
        for (int o = s->material_first[m]; o < s->material_first[m + 1] && !b->failed; o++) {
            const obj_face *face = &s->faces[s->order[o]];
            if (!face_is_valid(s, face)) continue;
            if (r3i_room(b, face->corner_count)) reset = 1;
            if (reset) {
                for (size_t i = 0; i < slot_count; i++) s->slots[i].local = -1;
                reset = 0;
            }
            for (int i = 0; i < face->corner_count; i++) {
                const obj_corner *k = &s->corners[face->first_corner + (size_t)i];
                size_t slot = corner_hash(k) & (slot_count - 1);
                while (s->slots[slot].local >= 0 &&
                       (s->slots[slot].position != k->position || s->slots[slot].texcoord != k->texcoord ||
                        s->slots[slot].normal != k->normal))
                    slot = (slot + 1) & (slot_count - 1);
                if (s->slots[slot].local < 0) {
                    r3_vertex v;
                    memset(&v, 0, sizeof v);
                    v.position = s->positions[k->position];
                    v.normal = k->normal >= 0 ? s->normals[k->normal] : s->generated_normals[k->position];
                    if (k->texcoord >= 0) {
                        v.u = s->texcoords[k->texcoord * 2];
                        v.v = 1.0f - s->texcoords[k->texcoord * 2 + 1]; /* OBJ counts v from the bottom */
                    }
                    r3i_convert(axis, scale, &v.position, &v.normal);
                    s->slots[slot].position = k->position;
                    s->slots[slot].texcoord = k->texcoord;
                    s->slots[slot].normal = k->normal;
                    s->slots[slot].local = r3i_vertex(b, &v);
                    if (s->slots[slot].local < 0) return;
                }
                s->local[i] = s->slots[slot].local;
            }
            for (int i = 1; i + 1 < face->corner_count; i++) r3i_triangle(b, s->local[0], s->local[i], s->local[i + 1]);
        }
    }
}

int r3_load_obj(r3_model *model, const char *obj, size_t obj_size, const char *mtl, size_t mtl_size,
                r3_load_params *params)
{
    r3_load_params fallback;
    if (!params) { memset(&fallback, 0, sizeof fallback); params = &fallback; }
    params->error[0] = '\0';
    memset(model, 0, sizeof *model);
    if (!obj) { r3i_error(params, "no OBJ data"); return 0; }

    obj_state s;
    memset(&s, 0, sizeof s);
    r3i_builder_init(&s.builder, params);
    r3_axis axis = params->up_axis == R3_AXIS_DEFAULT ? R3_AXIS_Y_UP : params->up_axis;
    float scale = params->scale > 0.0f ? params->scale : 1.0f;

    if (mtl) parse_mtl(&s, mtl, mtl_size);
    parse_obj(&s, obj, obj_size);
    if (!s.builder.failed && !s.face_count) r3i_error(params, "no faces in the OBJ data");
    if (!s.builder.failed && s.face_count && generate_normals(&s)) emit(&s, axis, scale);
    int ok = s.face_count && !s.builder.failed && r3i_finish(&s.builder, model, NULL);
    obj_state_free(&s);
    return ok;
}
