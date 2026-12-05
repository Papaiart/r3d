/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d_model_internal.h"
#include <math.h>
#include <string.h>

/* IQM version 2 layout (http://sauerbraten.org/iqm/ - iqm.h). Everything little-endian. */
enum { IQM_POSITION = 0, IQM_TEXCOORD = 1, IQM_NORMAL = 2, IQM_BLENDINDEXES = 4, IQM_BLENDWEIGHTS = 5 };
enum { IQM_BYTE, IQM_UBYTE, IQM_SHORT, IQM_USHORT, IQM_INT, IQM_UINT, IQM_HALF, IQM_FLOAT, IQM_DOUBLE };
enum {
    H_VERSION = 16, H_FILESIZE = 20, H_NUM_TEXT = 28, H_OFS_TEXT = 32, H_NUM_MESHES = 36, H_OFS_MESHES = 40,
    H_NUM_VERTEXARRAYS = 44, H_NUM_VERTEXES = 48, H_OFS_VERTEXARRAYS = 52, H_NUM_TRIANGLES = 56,
    H_OFS_TRIANGLES = 60, H_NUM_JOINTS = 68, H_OFS_JOINTS = 72, H_NUM_POSES = 76, H_OFS_POSES = 80,
    H_NUM_ANIMS = 84, H_OFS_ANIMS = 88, H_NUM_FRAMES = 92, H_NUM_FRAMECHANNELS = 96, H_OFS_FRAMES = 100,
    HEADER_SIZE = 124
};
#define MESH_SIZE 24
#define VERTEXARRAY_SIZE 20
#define TRIANGLE_SIZE 12
#define JOINT_SIZE 48
#define POSE_SIZE 88
#define ANIM_SIZE 20
#define IQM_LOOP 1u
#define MAX_JOINTS 256 /* blend indices are stored as bytes */

typedef struct {
    const unsigned char *data;
    size_t size;
    uint32_t text_size, text_offset;
} iqm_file;

typedef struct {
    const unsigned char *data;
    uint32_t format, components;
} vertex_array;

static uint32_t u32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t u16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }

static float f32(const unsigned char *p)
{
    uint32_t bits = u32(p);
    float value;
    memcpy(&value, &bits, sizeof value);
    return isfinite(value) ? value : 0.0f; /* garbage must not reach the rasterizer as NaN */
}

static int in_file(const iqm_file *f, uint32_t offset, uint32_t count, size_t element_size)
{
    return offset <= f->size && (element_size == 0 || count <= (f->size - offset) / element_size);
}

static const char *text_at(const iqm_file *f, uint32_t offset, size_t *length)
{
    if (offset >= f->text_size) return NULL;
    const char *start = (const char *)f->data + f->text_offset + offset;
    const char *end = memchr(start, '\0', f->text_size - offset);
    if (!end) return NULL;
    *length = (size_t)(end - start);
    return start;
}

static size_t format_size(uint32_t format)
{
    switch (format) {
    case IQM_BYTE: case IQM_UBYTE: return 1;
    case IQM_SHORT: case IQM_USHORT: case IQM_HALF: return 2;
    case IQM_INT: case IQM_UINT: case IQM_FLOAT: return 4;
    case IQM_DOUBLE: return 8;
    default: return 0;
    }
}

static float component(const vertex_array *a, uint32_t vertex, uint32_t index)
{
    if (index >= a->components) return 0.0f;
    const unsigned char *p = a->data + ((size_t)vertex * a->components + index) * format_size(a->format);
    switch (a->format) {
    case IQM_UBYTE: return (float)p[0];
    case IQM_BYTE: return (float)(signed char)p[0];
    case IQM_USHORT: return (float)u16(p);
    case IQM_SHORT: return (float)(int16_t)u16(p);
    case IQM_UINT: return (float)u32(p);
    case IQM_INT: return (float)(int32_t)u32(p);
    case IQM_FLOAT: return f32(p);
    default: return 0.0f;
    }
}

/* translate, quaternion (x, y, z, w), scale -> column-major matrix */
static r3_mat4 trs(const float *t, const float *q_in, const float *s)
{
    float q[4] = { q_in[0], q_in[1], q_in[2], q_in[3] };
    float length = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length > 0.0f) for (int i = 0; i < 4; i++) q[i] /= length;
    else q[3] = 1.0f;
    float x = q[0], y = q[1], z = q[2], w = q[3];
    r3_mat4 m = r3_mat4_identity();
    m.m[0] = (1 - 2 * (y * y + z * z)) * s[0]; m.m[1] = 2 * (x * y + w * z) * s[0];       m.m[2] = 2 * (x * z - w * y) * s[0];
    m.m[4] = 2 * (x * y - w * z) * s[1];       m.m[5] = (1 - 2 * (x * x + z * z)) * s[1]; m.m[6] = 2 * (y * z + w * x) * s[1];
    m.m[8] = 2 * (x * z + w * y) * s[2];       m.m[9] = 2 * (y * z - w * x) * s[2];       m.m[10] = (1 - 2 * (x * x + y * y)) * s[2];
    m.m[12] = t[0]; m.m[13] = t[1]; m.m[14] = t[2];
    return m;
}

static int read_vertex_arrays(const iqm_file *f, uint32_t vertex_count, vertex_array arrays[6], r3_load_params *params)
{
    uint32_t count = u32(f->data + H_NUM_VERTEXARRAYS), offset = u32(f->data + H_OFS_VERTEXARRAYS);
    memset(arrays, 0, 6 * sizeof *arrays);
    if (!in_file(f, offset, count, VERTEXARRAY_SIZE)) { r3i_error(params, "vertex arrays outside the file"); return 0; }
    for (uint32_t i = 0; i < count; i++) {
        const unsigned char *va = f->data + offset + (size_t)i * VERTEXARRAY_SIZE;
        uint32_t type = u32(va), format = u32(va + 8), components = u32(va + 12), data = u32(va + 16);
        if (type > IQM_BLENDWEIGHTS || type == 3) continue; /* tangents, colors, custom: not drawn */
        size_t element = format_size(format);
        int float_type = type == IQM_POSITION || type == IQM_TEXCOORD || type == IQM_NORMAL;
        if (!element || format == IQM_HALF || format == IQM_DOUBLE || (float_type && format != IQM_FLOAT) ||
            components == 0 || components > 16) {
            r3i_error(params, "vertex array %u has an unsupported format", (unsigned)type);
            return 0;
        }
        if (!in_file(f, data, vertex_count, element * components)) {
            r3i_error(params, "vertex array %u outside the file", (unsigned)type);
            return 0;
        }
        arrays[type].data = f->data + data;
        arrays[type].format = format;
        arrays[type].components = components;
    }
    if (!arrays[IQM_POSITION].data || arrays[IQM_POSITION].components < 3) {
        r3i_error(params, "no positions");
        return 0;
    }
    return 1;
}

/* four influences, weights rescaled to sum to exactly 255 */
static void blend_of(const vertex_array arrays[6], uint32_t vertex, int joint_count, uint8_t *indices, uint8_t *weights)
{
    float w[4];
    int index[4], total = 0, largest = 0;
    float sum = 0.0f;
    for (int i = 0; i < 4; i++) {
        index[i] = arrays[IQM_BLENDINDEXES].data ? (int)component(&arrays[IQM_BLENDINDEXES], vertex, (uint32_t)i) : 0;
        w[i] = arrays[IQM_BLENDWEIGHTS].data ? component(&arrays[IQM_BLENDWEIGHTS], vertex, (uint32_t)i) : (i == 0);
        if (arrays[IQM_BLENDWEIGHTS].format == IQM_UBYTE) w[i] /= 255.0f;
        if (index[i] < 0 || index[i] >= joint_count || w[i] < 0.0f) { index[i] = 0; w[i] = 0.0f; }
        sum += w[i];
    }
    if (sum <= 0.0f) { w[0] = sum = 1.0f; index[0] = 0; }
    for (int i = 0; i < 4; i++) {
        int value = (int)(w[i] / sum * 255.0f + 0.5f);
        weights[i] = (uint8_t)(value > 255 ? 255 : value);
        indices[i] = (uint8_t)index[i];
        total += weights[i];
        if (weights[i] > weights[largest]) largest = i;
    }
    weights[largest] = (uint8_t)(weights[largest] + 255 - total);
}

int r3_load_iqm(r3_skin *skin, const void *data, size_t size, r3_load_params *params)
{
    r3_load_params fallback;
    if (!params) { memset(&fallback, 0, sizeof fallback); params = &fallback; }
    params->error[0] = '\0';
    memset(skin, 0, sizeof *skin);
    iqm_file f = { (const unsigned char *)data, size, 0, 0 };
    if (!data || size < HEADER_SIZE || memcmp(f.data, "INTERQUAKEMODEL", 16) != 0) {
        r3i_error(params, "not an IQM file");
        return 0;
    }
    if (u32(f.data + H_VERSION) != 2) { r3i_error(params, "IQM version %u, only 2 is supported", (unsigned)u32(f.data + H_VERSION)); return 0; }
    if (u32(f.data + H_FILESIZE) > size) { r3i_error(params, "file is truncated"); return 0; }
    f.size = u32(f.data + H_FILESIZE);
    f.text_size = u32(f.data + H_NUM_TEXT);
    f.text_offset = u32(f.data + H_OFS_TEXT);
    if (!in_file(&f, f.text_offset, f.text_size, 1)) { r3i_error(params, "text outside the file"); return 0; }

    uint32_t vertex_count = u32(f.data + H_NUM_VERTEXES), triangle_count = u32(f.data + H_NUM_TRIANGLES);
    uint32_t mesh_count = u32(f.data + H_NUM_MESHES), joint_count = u32(f.data + H_NUM_JOINTS);
    uint32_t pose_count = u32(f.data + H_NUM_POSES), anim_count = u32(f.data + H_NUM_ANIMS);
    uint32_t frame_count = u32(f.data + H_NUM_FRAMES), channel_count = u32(f.data + H_NUM_FRAMECHANNELS);
    uint32_t meshes_at = u32(f.data + H_OFS_MESHES), triangles_at = u32(f.data + H_OFS_TRIANGLES);
    uint32_t joints_at = u32(f.data + H_OFS_JOINTS), poses_at = u32(f.data + H_OFS_POSES);
    uint32_t anims_at = u32(f.data + H_OFS_ANIMS), frames_at = u32(f.data + H_OFS_FRAMES);
    if (!in_file(&f, meshes_at, mesh_count, MESH_SIZE) || !in_file(&f, triangles_at, triangle_count, TRIANGLE_SIZE) ||
        !in_file(&f, joints_at, joint_count, JOINT_SIZE) || !in_file(&f, poses_at, pose_count, POSE_SIZE) ||
        !in_file(&f, anims_at, anim_count, ANIM_SIZE) ||
        (channel_count && !in_file(&f, frames_at, frame_count, (size_t)channel_count * 2))) {
        r3i_error(params, "a section lies outside the file");
        return 0;
    }
    if (joint_count > MAX_JOINTS) { r3i_error(params, "%u joints, at most %d are supported", (unsigned)joint_count, MAX_JOINTS); return 0; }
    if (frame_count && pose_count != joint_count) { r3i_error(params, "animation poses do not match the joints"); return 0; }
    if (frame_count && !joint_count) frame_count = 0;

    vertex_array arrays[6];
    if (!read_vertex_arrays(&f, vertex_count, arrays, params)) return 0;

    r3_axis axis = params->up_axis == R3_AXIS_DEFAULT ? R3_AXIS_Z_UP : params->up_axis;
    float scale = params->scale > 0.0f ? params->scale : 1.0f;
    r3i_builder b;
    r3i_builder_init(&b, params);
    uint8_t *blend = NULL;        /* 8 bytes per emitted vertex: 4 indices, 4 weights */
    size_t blend_capacity = 0;
    r3_mat4 *base = NULL;         /* joint_count bind matrices, then joint_count inverses */
    unsigned char *block = NULL;
    int ok = 0;

    for (uint32_t m = 0; m < mesh_count && !b.failed; m++) {
        const unsigned char *mesh = f.data + meshes_at + (size_t)m * MESH_SIZE;
        uint32_t first_vertex = u32(mesh + 8), mesh_vertices = u32(mesh + 12);
        uint32_t first_triangle = u32(mesh + 16), mesh_triangles = u32(mesh + 20);
        if (first_vertex > vertex_count || mesh_vertices > vertex_count - first_vertex ||
            first_triangle > triangle_count || mesh_triangles > triangle_count - first_triangle) {
            r3i_error(params, "mesh %u points outside the vertex or triangle arrays", (unsigned)m);
            goto done;
        }
        if (mesh_vertices > R3I_MAX_MESH_VERTICES) {
            r3i_error(params, "mesh %u has more than %d vertices", (unsigned)m, R3I_MAX_MESH_VERTICES);
            goto done;
        }
        size_t name_length = 0;
        const char *material_name = text_at(&f, u32(mesh + 4), &name_length);
        if (!material_name) material_name = "";
        r3i_look look = r3i_default_look();
        int material = r3i_material(&b, material_name, name_length, material_name, name_length, &look);
        if (material < 0) goto done;
        if (b.materials[material].look.hidden || !mesh_vertices) continue;
        r3i_begin_mesh(&b, material);
        if (!R3I_RESERVE(blend, blend_capacity, (b.vertex_count + mesh_vertices) * 8)) { r3i_out_of_memory(&b); goto done; }
        for (uint32_t i = 0; i < mesh_vertices; i++) {
            uint32_t source = first_vertex + i;
            r3_vertex v;
            memset(&v, 0, sizeof v);
            v.position = r3_vec3_make(component(&arrays[IQM_POSITION], source, 0), component(&arrays[IQM_POSITION], source, 1),
                                      component(&arrays[IQM_POSITION], source, 2));
            if (arrays[IQM_NORMAL].data)
                v.normal = r3_vec3_make(component(&arrays[IQM_NORMAL], source, 0), component(&arrays[IQM_NORMAL], source, 1),
                                        component(&arrays[IQM_NORMAL], source, 2));
            if (arrays[IQM_TEXCOORD].data) {
                v.u = component(&arrays[IQM_TEXCOORD], source, 0);
                v.v = component(&arrays[IQM_TEXCOORD], source, 1); /* IQM counts v from the top already */
            }
            r3i_convert(axis, scale, &v.position, &v.normal);
            size_t at = b.vertex_count * 8;
            if (r3i_vertex(&b, &v) < 0) goto done;
            blend_of(arrays, source, (int)joint_count, blend + at, blend + at + 4);
        }
        for (uint32_t t = 0; t < mesh_triangles; t++) {
            const unsigned char *tri = f.data + triangles_at + (size_t)(first_triangle + t) * TRIANGLE_SIZE;
            uint32_t a = u32(tri) - first_vertex, c = u32(tri + 4) - first_vertex, d = u32(tri + 8) - first_vertex;
            if (a >= mesh_vertices || c >= mesh_vertices || d >= mesh_vertices) continue; /* unsigned: also below */
            r3i_triangle(&b, (int)d, (int)c, (int)a); /* IQM front faces are clockwise */
        }
    }
    if (b.failed) goto done;
    if (!b.vertex_count) { r3i_error(params, "no geometry"); goto done; }

    /* bind pose: global matrices and their inverses */
    base = (r3_mat4 *)R3D_REALLOC(NULL, (joint_count ? joint_count : 1) * 2 * sizeof(r3_mat4));
    if (!base) { r3i_out_of_memory(&b); goto done; }
    r3_mat4 *inverse = base + joint_count;
    int32_t parents[MAX_JOINTS];
    size_t name_offsets[MAX_JOINTS];
    for (uint32_t j = 0; j < joint_count; j++) {
        const unsigned char *joint = f.data + joints_at + (size_t)j * JOINT_SIZE;
        float values[10];
        for (int k = 0; k < 10; k++) values[k] = f32(joint + 8 + k * 4);
        parents[j] = (int32_t)u32(joint + 4);
        if (parents[j] >= (int32_t)j || parents[j] < -1) { r3i_error(params, "joint %u: parent must come first", (unsigned)j); goto done; }
        size_t length = 0;
        const char *name = text_at(&f, u32(joint), &length);
        name_offsets[j] = r3i_string(&b, name ? name : "", name ? length : 0);
        r3_mat4 local = trs(values, values + 3, values + 7);
        base[j] = parents[j] >= 0 ? r3_mat4_multiply(&base[parents[j]], &local) : local;
        inverse[j] = r3_mat4_inverse_affine(&base[j]);
    }

    uint32_t channels_used = 0;
    for (uint32_t p = 0; p < pose_count && frame_count; p++) {
        const unsigned char *pose = f.data + poses_at + (size_t)p * POSE_SIZE;
        int32_t parent = (int32_t)u32(pose);
        if (parent >= (int32_t)p || parent < -1) { r3i_error(params, "pose %u: parent must come first", (unsigned)p); goto done; }
        uint32_t mask = u32(pose + 4);
        for (int c = 0; c < 10; c++) channels_used += (mask >> c) & 1;
    }
    if (frame_count && channels_used != channel_count) { r3i_error(params, "frame channels do not match the poses"); goto done; }

    size_t *animation_names = NULL;
    if (anim_count) {
        animation_names = (size_t *)R3D_REALLOC(NULL, anim_count * sizeof(size_t));
        if (!animation_names) { r3i_out_of_memory(&b); goto done; }
        for (uint32_t a = 0; a < anim_count; a++) {
            size_t length = 0;
            const char *name = text_at(&f, u32(f.data + anims_at + (size_t)a * ANIM_SIZE), &length);
            animation_names[a] = r3i_string(&b, name ? name : "", name ? length : 0);
        }
    }

    const char *strings;
    if (!r3i_finish(&b, &skin->model, &strings)) { R3D_FREE(animation_names); goto done; }

    /* one block: names, parents, animations, frames, blend data */
    size_t names_size = ((size_t)joint_count * sizeof(char *) + 15) & ~(size_t)15;
    size_t parents_size = ((size_t)joint_count * sizeof(int) + 15) & ~(size_t)15;
    size_t anims_size = ((size_t)anim_count * sizeof(r3_animation) + 15) & ~(size_t)15;
    size_t frames_size = (size_t)frame_count * joint_count * 12 * sizeof(float);
    if (frame_count && frames_size / frame_count / 12 / sizeof(float) != joint_count) { r3i_error(params, "too many frames"); R3D_FREE(animation_names); goto done; }
    size_t blend_size = (size_t)skin->model.vertex_count * 4;
    block = (unsigned char *)R3D_REALLOC(NULL, names_size + parents_size + anims_size + frames_size + 2 * blend_size + 1);
    if (!block) { r3i_error(params, "out of memory"); R3D_FREE(animation_names); goto done; }
    const char **joint_names = (const char **)(void *)block;
    int *joint_parents = (int *)(void *)(block + names_size);
    r3_animation *animations = (r3_animation *)(void *)(block + names_size + parents_size);
    float *frames = (float *)(void *)(block + names_size + parents_size + anims_size);
    uint8_t *blend_indices = block + names_size + parents_size + anims_size + frames_size;
    uint8_t *blend_weights = blend_indices + blend_size;

    for (uint32_t j = 0; j < joint_count; j++) {
        joint_names[j] = strings + name_offsets[j];
        joint_parents[j] = parents[j];
    }
    for (uint32_t a = 0; a < anim_count; a++) {
        const unsigned char *anim = f.data + anims_at + (size_t)a * ANIM_SIZE;
        uint32_t first = u32(anim + 4), count = u32(anim + 8);
        if (first > frame_count || count > frame_count - first) count = first = 0; /* broken range: no frames */
        animations[a].name = strings + animation_names[a];
        animations[a].first_frame = (int)first;
        animations[a].frame_count = (int)count;
        animations[a].framerate = f32(anim + 12) > 0.0f ? f32(anim + 12) : 24.0f;
        animations[a].loop = (u32(anim + 16) & IQM_LOOP) != 0;
    }
    R3D_FREE(animation_names);

    /* Each frame stores parent_bind * local * inverse(bind) per joint, already in engine space,
       so sampling is: blend two frames, then multiply down the hierarchy. */
    r3_mat4 to_engine = r3_mat4_identity(), from_engine = r3_mat4_identity();
    if (axis == R3_AXIS_Z_UP) {
        to_engine.m[5] = 0.0f; to_engine.m[9] = 1.0f; to_engine.m[6] = -1.0f; to_engine.m[10] = 0.0f;
        from_engine.m[5] = 0.0f; from_engine.m[6] = 1.0f; from_engine.m[9] = -1.0f; from_engine.m[10] = 0.0f;
    }
    const unsigned char *channel = f.data + frames_at;
    for (uint32_t frame = 0; frame < frame_count; frame++)
        for (uint32_t p = 0; p < pose_count; p++) {
            const unsigned char *pose = f.data + poses_at + (size_t)p * POSE_SIZE;
            int32_t parent = (int32_t)u32(pose);
            uint32_t mask = u32(pose + 4);
            float values[10];
            for (int c = 0; c < 10; c++) {
                values[c] = f32(pose + 8 + c * 4);
                if (mask & (1u << c)) { values[c] += (float)u16(channel) * f32(pose + 48 + c * 4); channel += 2; }
            }
            r3_mat4 local = trs(values, values + 3, values + 7);
            r3_mat4 relative = parent >= 0 ? r3_mat4_multiply(&base[parent], &local) : local;
            r3_mat4 m = r3_mat4_multiply(&relative, &inverse[p]);
            m = r3_mat4_multiply(&to_engine, &m);
            m = r3_mat4_multiply(&m, &from_engine);
            float *out = frames + ((size_t)frame * joint_count + p) * 12;
            for (int column = 0; column < 4; column++)
                for (int row = 0; row < 3; row++) out[column * 3 + row] = m.m[column * 4 + row];
            out[9] *= scale; out[10] *= scale; out[11] *= scale;
        }
    for (int v = 0; v < skin->model.vertex_count; v++) {
        memcpy(blend_indices + (size_t)v * 4, blend + (size_t)v * 8, 4);
        memcpy(blend_weights + (size_t)v * 4, blend + (size_t)v * 8 + 4, 4);
    }

    skin->joint_count = (int)joint_count;
    skin->joint_names = joint_names;
    skin->joint_parents = joint_parents;
    skin->animations = animations;
    skin->animation_count = (int)anim_count;
    skin->frame_count = (int)frame_count;
    skin->frames = frames;
    skin->blend_indices = blend_indices;
    skin->blend_weights = blend_weights;
    skin->memory = block;
    block = NULL;
    ok = 1;

done:
    if (!ok) r3_model_free(&skin->model);
    R3D_FREE(block);
    R3D_FREE(base);
    R3D_FREE(blend);
    r3i_builder_free(&b);
    if (!ok) memset(skin, 0, sizeof *skin);
    return ok;
}

void r3_skin_free(r3_skin *skin)
{
    if (!skin) return;
    r3_model_free(&skin->model);
    R3D_FREE(skin->memory);
    memset(skin, 0, sizeof *skin);
}

int r3_skin_find_animation(const r3_skin *skin, const char *name)
{
    for (int i = 0; i < skin->animation_count; i++)
        if (strcmp(skin->animations[i].name, name) == 0) return i;
    return -1;
}

int r3_skin_instance_init(r3_skin_instance *instance, const r3_skin *skin)
{
    memset(instance, 0, sizeof *instance);
    size_t meshes_size = ((size_t)skin->model.mesh_count * sizeof(r3_mesh) + 15) & ~(size_t)15;
    size_t joints_size = ((size_t)(skin->joint_count ? skin->joint_count : 1) * sizeof(r3_mat4) + 15) & ~(size_t)15;
    size_t vertices_size = ((size_t)skin->model.vertex_count * sizeof(r3_vertex) + 15) & ~(size_t)15;
    const float *bind_tangents = NULL; /* the model's tangent array, parallel to all its vertices */
    const r3_vertex *first = skin->model.mesh_count ? skin->model.meshes[0].vertices : NULL;
    for (int i = 0; i < skin->model.mesh_count && !bind_tangents; i++)
        if (skin->model.meshes[i].tangents)
            bind_tangents = skin->model.meshes[i].tangents - (skin->model.meshes[i].vertices - first) * 4;
    size_t tangents_size = bind_tangents ? (size_t)skin->model.vertex_count * 4 * sizeof(float) : 0;
    unsigned char *block = (unsigned char *)R3D_REALLOC(NULL, meshes_size + joints_size + vertices_size + tangents_size + 1);
    if (!block) return 0;
    instance->skin = skin;
    instance->meshes = (r3_mesh *)(void *)block;
    instance->joints = (r3_mat4 *)(void *)(block + meshes_size);
    instance->vertices = (r3_vertex *)(void *)(block + meshes_size + joints_size);
    instance->tangents = bind_tangents ? (float *)(void *)(block + meshes_size + joints_size + vertices_size) : NULL;
    instance->memory = block;
    const r3_vertex *bind = first;
    if (skin->model.vertex_count) memcpy(instance->vertices, bind, (size_t)skin->model.vertex_count * sizeof(r3_vertex));
    if (tangents_size) memcpy(instance->tangents, bind_tangents, tangents_size);
    for (int i = 0; i < skin->model.mesh_count; i++) {
        instance->meshes[i] = skin->model.meshes[i];
        instance->meshes[i].vertices = instance->vertices + (skin->model.meshes[i].vertices - bind);
        instance->meshes[i].lighting = NULL; /* its vertices move: baked light would not follow them */
        if (skin->model.meshes[i].tangents)
            instance->meshes[i].tangents = instance->tangents + (skin->model.meshes[i].vertices - bind) * 4;
    }
    for (int j = 0; j < skin->joint_count; j++) instance->joints[j] = r3_mat4_identity();
    return 1;
}

void r3_skin_instance_free(r3_skin_instance *instance)
{
    if (!instance) return;
    R3D_FREE(instance->memory);
    memset(instance, 0, sizeof *instance);
}

void r3_skin_sample(r3_skin_instance *instance, int animation, float seconds)
{
    const r3_skin *skin = instance->skin;
    const r3_animation *anim = animation >= 0 && animation < skin->animation_count ? &skin->animations[animation] : NULL;
    if (!anim || anim->frame_count <= 0) {
        for (int j = 0; j < skin->joint_count; j++) instance->joints[j] = r3_mat4_identity();
        return;
    }
    float frame = seconds * anim->framerate, count = (float)anim->frame_count;
    if (!(frame == frame)) frame = 0.0f; /* NaN */
    if (anim->loop) {
        frame = fmodf(frame, count);
        if (frame < 0.0f) frame += count;
        if (frame >= count) frame = 0.0f;
    } else {
        frame = frame < 0.0f ? 0.0f : frame > count - 1.0f ? count - 1.0f : frame;
    }
    int f0 = (int)frame, f1 = f0 + 1;
    float t = frame - (float)f0;
    if (f1 >= anim->frame_count) f1 = anim->loop ? 0 : anim->frame_count - 1;
    const float *a = skin->frames + (size_t)(anim->first_frame + f0) * skin->joint_count * 12;
    const float *b = skin->frames + (size_t)(anim->first_frame + f1) * skin->joint_count * 12;
    for (int j = 0; j < skin->joint_count; j++, a += 12, b += 12) {
        r3_mat4 m = r3_mat4_identity();
        for (int column = 0; column < 4; column++)
            for (int row = 0; row < 3; row++) {
                float x = a[column * 3 + row], y = b[column * 3 + row];
                m.m[column * 4 + row] = x + (y - x) * t;
            }
        int parent = skin->joint_parents[j];
        instance->joints[j] = parent >= 0 ? r3_mat4_multiply(&instance->joints[parent], &m) : m;
    }
}

void r3_skin_apply(r3_skin_instance *instance)
{
    const r3_skin *skin = instance->skin;
    if (!skin->joint_count || !skin->model.mesh_count) return;
    const r3_vertex *bind = skin->model.meshes[0].vertices;
    const float *bind_tangents = NULL;
    for (int i = 0; i < skin->model.mesh_count && !bind_tangents; i++)
        if (skin->model.meshes[i].tangents)
            bind_tangents = skin->model.meshes[i].tangents - (skin->model.meshes[i].vertices - bind) * 4;
    for (int v = 0; v < skin->model.vertex_count; v++) {
        const uint8_t *index = skin->blend_indices + (size_t)v * 4, *weight = skin->blend_weights + (size_t)v * 4;
        float m[12] = { 0 };
        for (int i = 0; i < 4; i++) {
            if (!weight[i]) continue;
            const float *joint = instance->joints[index[i]].m;
            float w = weight[i] * (1.0f / 255.0f);
            for (int column = 0; column < 4; column++)
                for (int row = 0; row < 3; row++) m[column * 3 + row] += joint[column * 4 + row] * w;
        }
        r3_vec3 p = bind[v].position, n = bind[v].normal;
        r3_vertex *out = &instance->vertices[v];
        out->position = r3_vec3_make(m[0] * p.x + m[3] * p.y + m[6] * p.z + m[9],
                                     m[1] * p.x + m[4] * p.y + m[7] * p.z + m[10],
                                     m[2] * p.x + m[5] * p.y + m[8] * p.z + m[11]);
        out->normal = r3_vec3_make(m[0] * n.x + m[3] * n.y + m[6] * n.z,
                                   m[1] * n.x + m[4] * n.y + m[7] * n.z,
                                   m[2] * n.x + m[5] * n.y + m[8] * n.z);
        if (instance->tangents) { /* turn the tangent with the vertex; w (handedness) stays */
            const float *t = bind_tangents + (size_t)v * 4;
            float *o = instance->tangents + (size_t)v * 4;
            o[0] = m[0] * t[0] + m[3] * t[1] + m[6] * t[2];
            o[1] = m[1] * t[0] + m[4] * t[1] + m[7] * t[2];
            o[2] = m[2] * t[0] + m[5] * t[1] + m[8] * t[2];
            o[3] = t[3];
        }
    }
    /* the pose moved the vertices: bounds from the bind pose could leave out a raised arm */
    for (int i = 0; i < skin->model.mesh_count; i++) r3_mesh_build_bounds(&instance->meshes[i]);
}
