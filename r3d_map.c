/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d_model_internal.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define MAX_BRUSH_FACES 256
#define MAX_WINDING (MAX_BRUSH_FACES + 4)
#define ON_EPSILON 0.01        /* map units; the value qbsp uses */
#define BASE_WINDING 1.0e6     /* larger than any map; doubles keep the clip exact enough */

typedef struct {
    double normal[3], distance;
    double s_axis[3], s_offset, t_axis[3], t_offset; /* texel = dot(p, axis) + offset */
    double texture_width, texture_height;
    int material;
} map_face;

typedef struct { int material; size_t first, count; } map_polygon;
typedef struct { int material, index; } polygon_key;
typedef struct { size_t key, value; } pair_offsets;
typedef struct { size_t first_pair, pair_count; int first_mesh, mesh_count; } entity_offsets;

typedef struct {
    r3i_builder builder;
    const char *text, *p, *end;
    r3_axis axis;
    float scale;
    int failed;
    map_face *faces;
    int face_count;
    double (*windings)[MAX_WINDING][3]; /* scratch polygons: two for the brush clip, two for the cells */
    double subdivide;
    r3_vertex *vertices;      size_t vertex_count, vertex_capacity;
    map_polygon *polygons;    size_t polygon_count, polygon_capacity;
    polygon_key *keys;        size_t key_capacity;
    pair_offsets *pairs;      size_t pair_count, pair_capacity;
    entity_offsets *entities; size_t entity_count, entity_capacity;
} map_state;

static const char *tool_textures[] = {
    "clip", "playerclip", "monsterclip", "botclip", "weapclip", "fullclip", "skip", "trigger", "aaatrigger",
    "hint", "hintskip", "nodraw", "nodrawnonsolid", "origin", "caulk", "null", "areaportal", "cluster", "donotenter"
};

static int is_tool_texture(const char *name, size_t length)
{
    size_t start = length;
    while (start > 0 && name[start - 1] != '/' && name[start - 1] != '\\') start--;
    for (size_t i = 0; i < sizeof tool_textures / sizeof *tool_textures; i++)
        if (r3i_equal_nocase(name + start, length - start, tool_textures[i])) return 1;
    return 0;
}

static void fail(map_state *s, const char *what)
{
    if (s->failed) return;
    int line = 1;
    for (const char *q = s->text; q < s->p && q < s->end; q++) line += *q == '\n';
    r3i_error(s->builder.params, "line %d: %s", line, what);
    s->failed = 1;
}

static int is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v'; }

static void skip_space(map_state *s)
{
    for (;;) {
        while (s->p < s->end && is_space(*s->p)) s->p++;
        if (s->end - s->p >= 2 && s->p[0] == '/' && s->p[1] == '/') {
            while (s->p < s->end && *s->p != '\n') s->p++;
            continue;
        }
        return;
    }
}

static int peek(map_state *s)
{
    skip_space(s);
    return s->p < s->end ? (unsigned char)*s->p : -1;
}

static int expect(map_state *s, char c)
{
    if (peek(s) != (unsigned char)c) {
        char message[32] = "expected 'x'";
        message[10] = c;
        fail(s, message);
        return 0;
    }
    s->p++;
    return 1;
}

static int number(map_state *s, double *out)
{
    float value;
    skip_space(s);
    if (!r3i_parse_float(&s->p, s->end, &value)) { fail(s, "expected a number"); return 0; }
    *out = value;
    return 1;
}

static int quoted(map_state *s, const char **text, size_t *length)
{
    if (!expect(s, '"')) return 0;
    const char *start = s->p;
    while (s->p < s->end && *s->p != '"' && *s->p != '\n') s->p++;
    if (s->p >= s->end || *s->p != '"') { fail(s, "unterminated string"); return 0; }
    *text = start;
    *length = (size_t)(s->p - start);
    s->p++;
    return 1;
}

static int bare_word(map_state *s, const char **text, size_t *length)
{
    skip_space(s);
    if (s->p < s->end && *s->p == '"') return quoted(s, text, length);
    const char *start = s->p;
    while (s->p < s->end && !is_space(*s->p)) s->p++;
    *text = start;
    *length = (size_t)(s->p - start);
    if (!*length) { fail(s, "expected a texture name"); return 0; }
    return 1;
}

static double dot3(const double *a, const double *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

static void cross3(const double *a, const double *b, double *out)
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}

static int normalize3(double *v)
{
    double length = sqrt(dot3(v, v));
    if (length < 1e-12) return 0;
    v[0] /= length; v[1] /= length; v[2] /= length;
    return 1;
}

/* Quake's TextureAxisFromPlane + qbsp's rotation and scale, for the original face format. */
static void quake_axes(map_face *face, double x_offset, double y_offset, double rotation, double x_scale, double y_scale)
{
    static const double base_axis[18][3] = {
        { 0, 0, 1 }, { 1, 0, 0 }, { 0, -1, 0 },   /* floor */
        { 0, 0, -1 }, { 1, 0, 0 }, { 0, -1, 0 },  /* ceiling */
        { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, -1 },   /* west wall */
        { -1, 0, 0 }, { 0, 1, 0 }, { 0, 0, -1 },  /* east wall */
        { 0, 1, 0 }, { 1, 0, 0 }, { 0, 0, -1 },   /* south wall */
        { 0, -1, 0 }, { 1, 0, 0 }, { 0, 0, -1 }   /* north wall */
    };
    int best_axis = 0;
    double best = 0.0;
    for (int i = 0; i < 6; i++) {
        double d = dot3(face->normal, base_axis[i * 3]);
        if (d > best) { best = d; best_axis = i; }
    }
    double vecs[2][3];
    memcpy(vecs[0], base_axis[best_axis * 3 + 1], sizeof vecs[0]);
    memcpy(vecs[1], base_axis[best_axis * 3 + 2], sizeof vecs[1]);

    double sine, cosine;
    if (rotation == 0.0) { sine = 0.0; cosine = 1.0; }
    else if (rotation == 90.0) { sine = 1.0; cosine = 0.0; }
    else if (rotation == 180.0) { sine = 0.0; cosine = -1.0; }
    else if (rotation == 270.0) { sine = -1.0; cosine = 0.0; }
    else { double a = rotation / 180.0 * 3.14159265358979323846; sine = sin(a); cosine = cos(a); }
    int sv = vecs[0][0] != 0.0 ? 0 : vecs[0][1] != 0.0 ? 1 : 2;
    int tv = vecs[1][0] != 0.0 ? 0 : vecs[1][1] != 0.0 ? 1 : 2;
    for (int i = 0; i < 2; i++) {
        double ns = cosine * vecs[i][sv] - sine * vecs[i][tv];
        double nt = sine * vecs[i][sv] + cosine * vecs[i][tv];
        vecs[i][sv] = ns;
        vecs[i][tv] = nt;
    }
    if (x_scale == 0.0) x_scale = 1.0;
    if (y_scale == 0.0) y_scale = 1.0;
    for (int j = 0; j < 3; j++) {
        face->s_axis[j] = vecs[0][j] / x_scale;
        face->t_axis[j] = vecs[1][j] / y_scale;
    }
    face->s_offset = x_offset;
    face->t_offset = y_offset;
}

static int bracket(map_state *s, double *axis, double *offset)
{
    return expect(s, '[') && number(s, &axis[0]) && number(s, &axis[1]) && number(s, &axis[2]) && number(s, offset) &&
           expect(s, ']');
}

static void parse_face(map_state *s)
{
    double points[3][3];
    for (int i = 0; i < 3; i++)
        if (!expect(s, '(') || !number(s, &points[i][0]) || !number(s, &points[i][1]) || !number(s, &points[i][2]) ||
            !expect(s, ')'))
            return;
    const char *name;
    size_t name_length;
    if (!bare_word(s, &name, &name_length)) return;

    map_face face;
    memset(&face, 0, sizeof face);
    int valve = peek(s) == '[';
    double rotation, x_scale, y_scale;
    if (valve) {
        if (!bracket(s, face.s_axis, &face.s_offset) || !bracket(s, face.t_axis, &face.t_offset)) return;
        if (!number(s, &rotation) || !number(s, &x_scale) || !number(s, &y_scale)) return;
    } else {
        double x_offset, y_offset;
        if (!number(s, &x_offset) || !number(s, &y_offset) || !number(s, &rotation) || !number(s, &x_scale) ||
            !number(s, &y_scale))
            return;
        face.s_offset = x_offset; /* axes come after the normal is known */
        face.t_offset = y_offset;
    }
    /* Quake 2/3 append content flags, surface flags and a value: skip numbers until the line ends */
    for (;;) {
        while (s->p < s->end && (*s->p == ' ' || *s->p == '\t' || *s->p == '\r')) s->p++;
        float ignored;
        if (s->p >= s->end || *s->p == '\n' || !r3i_parse_float(&s->p, s->end, &ignored)) break;
    }

    /* the three points run clockwise seen from outside: n = (p1 - p2) x (p3 - p2) points out */
    double a[3], b[3];
    for (int i = 0; i < 3; i++) { a[i] = points[0][i] - points[1][i]; b[i] = points[2][i] - points[1][i]; }
    cross3(a, b, face.normal);
    if (!normalize3(face.normal)) return; /* degenerate plane: ignore the face, like qbsp */
    face.distance = dot3(points[1], face.normal);

    if (valve) {
        if (x_scale == 0.0) x_scale = 1.0;
        if (y_scale == 0.0) y_scale = 1.0;
        for (int j = 0; j < 3; j++) { face.s_axis[j] /= x_scale; face.t_axis[j] /= y_scale; }
    } else {
        quake_axes(&face, face.s_offset, face.t_offset, rotation, x_scale, y_scale);
    }

    r3i_look look = r3i_default_look();
    look.hidden = is_tool_texture(name, name_length);
    if (name[0] == '{') look.alpha_cut = 128; /* Half-Life: the palette's last colour is see-through */
    face.material = r3i_material(&s->builder, name, name_length, NULL, 0, &look);
    if (face.material < 0) { s->failed = 1; return; }
    const r3_texture *texture = s->builder.materials[face.material].texture;
    face.texture_width = texture ? (double)(1u << texture->width_bits) : 64.0;
    face.texture_height = texture ? (double)(1u << texture->height_bits) : 64.0;

    if (s->face_count >= MAX_BRUSH_FACES) { fail(s, "brush has too many faces"); return; }
    s->faces[s->face_count++] = face;
}

/* Keeps the part of the polygon behind the plane (inside the brush). */
static int clip(double (*in)[3], int count, double (*out)[3], const double *normal, double distance)
{
    double distances[MAX_WINDING];
    int sides[MAX_WINDING], front = 0, back = 0;
    for (int i = 0; i < count; i++) {
        distances[i] = dot3(in[i], normal) - distance;
        sides[i] = distances[i] > ON_EPSILON ? 1 : distances[i] < -ON_EPSILON ? -1 : 0;
        front += sides[i] > 0;
        back += sides[i] < 0;
    }
    if (!front) { memcpy(out, in, (size_t)count * sizeof *in); return count; }
    if (!back) return 0;
    int n = 0;
    for (int i = 0; i < count; i++) {
        int next = (i + 1) % count;
        if (sides[i] <= 0) memcpy(out[n++], in[i], sizeof *in);
        if (sides[i] == 0 || sides[next] == 0 || sides[i] == sides[next]) continue;
        double t = distances[i] / (distances[i] - distances[next]);
        for (int k = 0; k < 3; k++) {
            if (normal[k] == 1.0) out[n][k] = distance;          /* exact on axial planes */
            else if (normal[k] == -1.0) out[n][k] = -distance;
            else out[n][k] = in[i][k] + t * (in[next][k] - in[i][k]);
        }
        n++;
    }
    return n;
}

static int add_polygon(map_state *s, const map_face *face, double (*points)[3], int count)
{
    /* the base winding is clockwise around the outward normal; emit counter-clockwise */
    size_t first = s->vertex_count;
    if (!R3I_RESERVE(s->vertices, s->vertex_capacity, s->vertex_count + (size_t)count) ||
        !R3I_RESERVE(s->polygons, s->polygon_capacity, s->polygon_count + 1)) {
        r3i_out_of_memory(&s->builder);
        s->failed = 1;
        return 0;
    }
    r3_vec3 normal = r3_vec3_make((float)face->normal[0], (float)face->normal[1], (float)face->normal[2]);
    r3i_convert(s->axis, s->scale, NULL, &normal);
    for (int i = count - 1; i >= 0; i--) {
        const double *p = points[i];
        if (s->vertex_count > first) { /* drop slivers left by nearly parallel planes */
            const r3_vertex *last = &s->vertices[s->vertex_count - 1];
            r3_vec3 here = r3_vec3_make((float)p[0], (float)p[1], (float)p[2]);
            r3i_convert(s->axis, s->scale, &here, NULL);
            float dx = here.x - last->position.x, dy = here.y - last->position.y, dz = here.z - last->position.z;
            if (dx * dx + dy * dy + dz * dz < 1e-10f) continue;
        }
        r3_vertex *v = &s->vertices[s->vertex_count++];
        memset(v, 0, sizeof *v);
        v->position = r3_vec3_make((float)p[0], (float)p[1], (float)p[2]);
        r3i_convert(s->axis, s->scale, &v->position, NULL);
        v->normal = normal;
        v->u = (float)((dot3(p, face->s_axis) + face->s_offset) / face->texture_width);
        v->v = (float)((dot3(p, face->t_axis) + face->t_offset) / face->texture_height);
    }
    size_t produced = s->vertex_count - first;
    if (produced < 3) { s->vertex_count = first; return 1; }
    map_polygon *polygon = &s->polygons[s->polygon_count++];
    polygon->material = face->material;
    polygon->first = first;
    polygon->count = produced;
    return 1;
}

/* Cuts a face polygon along a world-aligned grid (in the two axes the face spreads over most), so faces of
   neighbouring brushes on one plane are cut along the same lines. Neighbouring cells compute their shared
   points from the same edge and the same grid line, so they meet exactly: no cracks inside a face. */
static void add_cells(map_state *s, const map_face *face, double (*points)[3], int count)
{
    double step = s->subdivide;
    if (step <= 0.0 || count + 4 > MAX_WINDING) { add_polygon(s, face, points, count); return; }
    int major = 0;
    for (int k = 1; k < 3; k++) if (fabs(face->normal[k]) > fabs(face->normal[major])) major = k;
    int a = (major + 1) % 3, b = (major + 2) % 3;
    double low_a = points[0][a], high_a = low_a, low_b = points[0][b], high_b = low_b;
    for (int i = 1; i < count; i++) {
        if (points[i][a] < low_a) low_a = points[i][a];
        if (points[i][a] > high_a) high_a = points[i][a];
        if (points[i][b] < low_b) low_b = points[i][b];
        if (points[i][b] > high_b) high_b = points[i][b];
    }
    double first_a = floor(low_a / step), last_a = ceil(high_a / step), first_b = floor(low_b / step), last_b = ceil(high_b / step);
    if ((last_a - first_a) * (last_b - first_b) > 65536.0) { add_polygon(s, face, points, count); return; } /* absurd sizes */
    double (*one)[3] = s->windings[2], (*two)[3] = s->windings[3];
    for (double i = first_a; i < last_a; i += 1.0)
        for (double j = first_b; j < last_b; j += 1.0) {
            double planes[4][4] = { { 0 } }; /* normal xyz, distance: keep dot(n, p) <= d */
            planes[0][a] = -1.0; planes[0][3] = -i * step;
            planes[1][a] = 1.0;  planes[1][3] = (i + 1.0) * step;
            planes[2][b] = -1.0; planes[2][3] = -j * step;
            planes[3][b] = 1.0;  planes[3][3] = (j + 1.0) * step;
            int n = count;
            double (*from)[3] = points;
            for (int p = 0; p < 4 && n >= 3; p++) {
                double (*to)[3] = from == one ? two : one;
                n = clip(from, n, to, planes[p], planes[p][3]);
                from = to;
            }
            if (n < 3) continue;
            /* a polygon that only touches this cell along a grid line leaves a flat sliver: skip it */
            double area[3] = { 0.0, 0.0, 0.0 };
            for (int k = 0; k < n; k++) {
                const double *p = from[k], *q = from[(k + 1) % n];
                area[0] += (p[1] - q[1]) * (p[2] + q[2]);
                area[1] += (p[2] - q[2]) * (p[0] + q[0]);
                area[2] += (p[0] - q[0]) * (p[1] + q[1]);
            }
            if (fabs(area[major]) < 1e-6 * step * step) continue;
            if (!add_polygon(s, face, from, n)) return;
        }
}

static void build_brush(map_state *s)
{
    double (*windings)[MAX_WINDING][3] = s->windings;
    for (int i = 0; i < s->face_count && !s->failed; i++) {
        const map_face *face = &s->faces[i];
        int duplicate = 0;
        for (int j = 0; j < i && !duplicate; j++)
            duplicate = dot3(face->normal, s->faces[j].normal) > 1.0 - 1e-9 &&
                        fabs(face->distance - s->faces[j].distance) < ON_EPSILON;
        if (duplicate || s->builder.materials[face->material].look.hidden) continue;

        /* a huge square on the plane (qbsp's BaseWindingForPlane), then cut by every other plane */
        int major = 0;
        for (int k = 1; k < 3; k++) if (fabs(face->normal[k]) > fabs(face->normal[major])) major = k;
        double up[3] = { 0.0, 0.0, 0.0 }, right[3], origin[3];
        up[major == 2 ? 0 : 2] = 1.0;
        double d = dot3(up, face->normal);
        for (int k = 0; k < 3; k++) up[k] -= d * face->normal[k];
        normalize3(up);
        cross3(up, face->normal, right);
        for (int k = 0; k < 3; k++) {
            origin[k] = face->normal[k] * face->distance;
            up[k] *= BASE_WINDING;
            right[k] *= BASE_WINDING;
        }
        double (*polygon)[3] = windings[0];
        for (int k = 0; k < 3; k++) {
            polygon[0][k] = origin[k] - right[k] + up[k];
            polygon[1][k] = origin[k] + right[k] + up[k];
            polygon[2][k] = origin[k] + right[k] - up[k];
            polygon[3][k] = origin[k] - right[k] - up[k];
        }
        int count = 4;
        for (int j = 0; j < s->face_count && count >= 3; j++) {
            if (j == i) continue;
            const map_face *other = &s->faces[j];
            if (dot3(face->normal, other->normal) > 1.0 - 1e-9 && fabs(face->distance - other->distance) < ON_EPSILON)
                continue; /* the same plane written twice */
            double (*target)[3] = polygon == windings[0] ? windings[1] : windings[0];
            count = clip(polygon, count, target, other->normal, other->distance);
            polygon = target;
        }
        if (count >= 3) add_cells(s, face, polygon, count);
    }
}

static void skip_block(map_state *s)
{
    int depth = 0;
    if (!expect(s, '{')) return;
    depth = 1;
    while (depth > 0) {
        int c = peek(s);
        if (c < 0) { fail(s, "unexpected end of file inside a block"); return; }
        if (c == '"') {
            const char *ignored;
            size_t length;
            if (!quoted(s, &ignored, &length)) return;
            continue;
        }
        s->p++;
        depth += c == '{';
        depth -= c == '}';
    }
}

static void parse_brush(map_state *s)
{
    s->p++; /* '{' */
    s->face_count = 0;
    for (;;) {
        int c = peek(s);
        if (c == '(') { parse_face(s); }
        else if (c == '}') { s->p++; build_brush(s); return; }
        else if (c >= 0 && c != '{' && c != '"') {
            const char *word;
            size_t length;
            bare_word(s, &word, &length); /* brushDef, patchDef2, ...: formats we do not draw */
            skip_block(s);
        } else {
            fail(s, c < 0 ? "unexpected end of file inside a brush" : "unexpected character inside a brush");
        }
        if (s->failed) return;
    }
}

static int compare_keys(const void *a, const void *b)
{
    const polygon_key *x = (const polygon_key *)a, *y = (const polygon_key *)b;
    if (x->material != y->material) return x->material < y->material ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

static void emit_entity(map_state *s, entity_offsets *entity)
{
    r3i_builder *b = &s->builder;
    entity->first_mesh = (int)b->mesh_count;
    if (s->polygon_count) {
        if (!R3I_RESERVE(s->keys, s->key_capacity, s->polygon_count)) { r3i_out_of_memory(b); s->failed = 1; return; }
        for (size_t i = 0; i < s->polygon_count; i++) {
            s->keys[i].material = s->polygons[i].material;
            s->keys[i].index = (int)i;
        }
        qsort(s->keys, s->polygon_count, sizeof *s->keys, compare_keys);
        int material = -1;
        int local[MAX_WINDING];
        for (size_t i = 0; i < s->polygon_count && !b->failed; i++) {
            const map_polygon *polygon = &s->polygons[s->keys[i].index];
            if (polygon->material != material) {
                material = polygon->material;
                r3i_begin_mesh(b, material);
            }
            r3i_room(b, (int)polygon->count);
            for (size_t k = 0; k < polygon->count; k++) local[k] = r3i_vertex(b, &s->vertices[polygon->first + k]);
            for (size_t k = 1; k + 1 < polygon->count; k++) r3i_triangle(b, local[0], local[k], local[k + 1]);
        }
    }
    entity->mesh_count = (int)b->mesh_count - entity->first_mesh;
    s->polygon_count = 0;
    s->vertex_count = 0;
    if (b->failed) s->failed = 1;
}

static void parse_entity(map_state *s)
{
    if (!expect(s, '{')) return;
    if (!R3I_RESERVE(s->entities, s->entity_capacity, s->entity_count + 1)) { r3i_out_of_memory(&s->builder); s->failed = 1; return; }
    entity_offsets *entity = &s->entities[s->entity_count++];
    memset(entity, 0, sizeof *entity);
    entity->first_pair = s->pair_count;
    for (;;) {
        int c = peek(s);
        if (c == '"') {
            const char *key, *value;
            size_t key_length, value_length;
            if (!quoted(s, &key, &key_length) || !quoted(s, &value, &value_length)) return;
            if (!R3I_RESERVE(s->pairs, s->pair_capacity, s->pair_count + 1)) { r3i_out_of_memory(&s->builder); s->failed = 1; return; }
            s->pairs[s->pair_count].key = r3i_string(&s->builder, key, key_length);
            s->pairs[s->pair_count].value = r3i_string(&s->builder, value, value_length);
            s->pair_count++;
            entity->pair_count++;
        } else if (c == '{') {
            parse_brush(s);
        } else if (c == '}') {
            s->p++;
            emit_entity(s, entity);
            return;
        } else {
            fail(s, c < 0 ? "unexpected end of file inside an entity" : "unexpected character inside an entity");
        }
        if (s->failed || s->builder.failed) { s->failed = 1; return; }
    }
}

static int finish(map_state *s, r3_map *map)
{
    const char *strings;
    if (!r3i_finish(&s->builder, &map->model, &strings)) return 0;
    size_t entities_size = s->entity_count * sizeof(r3_map_entity);
    entities_size = (entities_size + 15) & ~(size_t)15;
    unsigned char *block = (unsigned char *)R3D_REALLOC(NULL, entities_size + s->pair_count * sizeof(r3_map_pair) + 1);
    if (!block) { r3i_error(s->builder.params, "out of memory"); r3_model_free(&map->model); return 0; }
    r3_map_entity *entities = (r3_map_entity *)(void *)block;
    r3_map_pair *pairs = (r3_map_pair *)(void *)(block + entities_size);
    for (size_t i = 0; i < s->pair_count; i++) {
        pairs[i].key = strings + s->pairs[i].key;
        pairs[i].value = strings + s->pairs[i].value;
    }
    for (size_t i = 0; i < s->entity_count; i++) {
        const entity_offsets *source = &s->entities[i];
        r3_map_entity *entity = &entities[i];
        entity->pairs = pairs + source->first_pair;
        entity->pair_count = (int)source->pair_count;
        entity->first_mesh = source->first_mesh;
        entity->mesh_count = source->mesh_count;
        const char *classname = r3_map_value(entity, "classname");
        entity->classname = classname ? classname : "";
    }
    map->entities = entities;
    map->entity_count = (int)s->entity_count;
    map->memory = block;
    return 1;
}

int r3_load_map(r3_map *map, const char *text, size_t size, r3_load_params *params)
{
    r3_load_params fallback;
    if (!params) { memset(&fallback, 0, sizeof fallback); params = &fallback; }
    params->error[0] = '\0';
    memset(map, 0, sizeof *map);
    if (!text) { r3i_error(params, "no map data"); return 0; }

    map_state s;
    memset(&s, 0, sizeof s);
    r3i_builder_init(&s.builder, params);
    s.text = s.p = text;
    s.end = text + size;
    s.axis = params->up_axis == R3_AXIS_DEFAULT ? R3_AXIS_Z_UP : params->up_axis;
    s.scale = params->scale > 0.0f ? params->scale : 1.0f / 32.0f;
    s.faces = (map_face *)R3D_REALLOC(NULL, MAX_BRUSH_FACES * sizeof(map_face));
    s.windings = (double (*)[MAX_WINDING][3])R3D_REALLOC(NULL, 4 * sizeof *s.windings);
    s.subdivide = params->subdivide > 0.0f ? params->subdivide : 0.0;
    if (!s.faces || !s.windings) {
        R3D_FREE(s.faces);
        R3D_FREE(s.windings);
        r3i_error(params, "out of memory");
        return 0;
    }

    while (!s.failed && peek(&s) >= 0) parse_entity(&s);
    if (!s.failed && !s.entity_count) r3i_error(params, "no entities in the map data");
    map->scale = s.scale;
    map->up_axis = s.axis;
    int ok = !s.failed && s.entity_count && finish(&s, map);

    R3D_FREE(s.faces);
    R3D_FREE(s.windings);
    R3D_FREE(s.vertices);
    R3D_FREE(s.polygons);
    R3D_FREE(s.keys);
    R3D_FREE(s.pairs);
    R3D_FREE(s.entities);
    r3i_builder_free(&s.builder);
    if (!ok) memset(map, 0, sizeof *map);
    return ok;
}

void r3_map_free(r3_map *map)
{
    if (!map) return;
    r3_model_free(&map->model);
    R3D_FREE(map->memory);
    memset(map, 0, sizeof *map);
}

const char *r3_map_value(const r3_map_entity *entity, const char *key)
{
    for (int i = 0; i < entity->pair_count; i++)
        if (strcmp(entity->pairs[i].key, key) == 0) return entity->pairs[i].value;
    return NULL;
}

int r3_map_point(const r3_map *map, const r3_map_entity *entity, const char *key, r3_vec3 *out)
{
    const char *value = r3_map_value(entity, key);
    if (!value) return 0;
    const char *p = value, *end = value + strlen(value);
    float xyz[3];
    for (int i = 0; i < 3; i++) {
        while (p < end && (*p == ' ' || *p == '\t')) p++;
        if (!r3i_parse_float(&p, end, &xyz[i])) return 0;
    }
    *out = r3_vec3_make(xyz[0], xyz[1], xyz[2]);
    r3i_convert(map->up_axis, map->scale, out, NULL);
    return 1;
}
