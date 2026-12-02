/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d.h"
#include <math.h>
#include <string.h>

enum {
    ATTR_INV_W, ATTR_U, ATTR_V, ATTR_LIGHTMAP_U, ATTR_LIGHTMAP_V, ATTR_R, ATTR_G, ATTR_B,
    ATTR_BASIC_COUNT, /* what a mesh without a normal map interpolates */
    ATTR_DIFFUSE_R = ATTR_BASIC_COUNT, ATTR_DIFFUSE_G, ATTR_DIFFUSE_B, ATTR_SLOPE_U, ATTR_SLOPE_V,
    ATTR_COUNT
};
enum { PLANE_NEAR, PLANE_RIGHT, PLANE_LEFT, PLANE_TOP, PLANE_BOTTOM, PLANE_COUNT };

#define MAX_POLYGON_VERTICES (3 + PLANE_COUNT)
#define FIXED_ONE 65536.0f
#define DEPTH_SHIFT 14

typedef struct { float x, y, attr[ATTR_COUNT]; } screen_vertex;

/* what a span needs to read one mip level of a texture, worked out once per mesh */
typedef struct {
    uint32_t offset, width_bits, height_bits, u_mask, v_mask;
    float u_scale, v_scale; /* base level texels to this level's, in 16.16 */
} mip_level;

typedef struct {
    const r3_texture *texture, *lightmap;
    int attribute_count;
    int stencil_mode;
    r3_blend blend;
    int alpha_cut;
    int opacity; /* 0..256 */
    const r3_normal_map *normal_map;
    /* mip levels in use (clamped); the tables are filled in when levels > 0 */
    int texture_levels, normal_levels;
    mip_level texture_mips[R3_MAX_MIP_LEVELS + 1];
    uint32_t normal_offsets[R3_MAX_MIP_LEVELS + 1];
    /* fog: amount = clamp(w * fog_scale + fog_offset, 0, 256), towards fog_target (spread, see spread565) */
    int fogged;
    uint32_t fog_target;
    float fog_scale, fog_offset;
} raster_state;

/* the size of a side at a mip level: halves each level, down to 1 (bits 0) */
static int level_bits(int bits, int level) { return bits > level ? bits - level : 0; }

/* how many levels after the base a texture of this size can have, and how many of those are asked for */
static int usable_levels(int width_bits, int height_bits, int asked)
{
    int most = width_bits > height_bits ? width_bits : height_bits;
    if (most > R3_MAX_MIP_LEVELS) most = R3_MAX_MIP_LEVELS;
    return asked < most ? asked : most;
}

static void level_offsets(uint32_t *offsets, int width_bits, int height_bits, int levels)
{
    offsets[0] = 0;
    for (int k = 1; k <= levels; k++)
        offsets[k] = offsets[k - 1] + (1u << (level_bits(width_bits, k - 1) + level_bits(height_bits, k - 1)));
}

static void mip_table(mip_level *table, int width_bits, int height_bits, int levels)
{
    uint32_t offset = 0;
    for (int k = 0; k <= levels; k++) {
        mip_level *m = &table[k];
        m->offset = offset;
        m->width_bits = (uint32_t)level_bits(width_bits, k);
        m->height_bits = (uint32_t)level_bits(height_bits, k);
        m->u_mask = (1u << m->width_bits) - 1;
        m->v_mask = (1u << m->height_bits) - 1;
        m->u_scale = FIXED_ONE / (float)(1 << (width_bits - (int)m->width_bits));
        m->v_scale = FIXED_ONE / (float)(1 << (height_bits - (int)m->height_bits));
        offset += 1u << (m->width_bits + m->height_bits);
    }
}

/* floor(x / 2) for negative x too */
static int floor_half(int x) { return x >= 0 ? x / 2 : -((1 - x) / 2); }

/* round(log2(sqrt(rho2))): the mip level for rho2 = the squared texel step per pixel */
static int mip_lod(float rho2)
{
    if (!(rho2 < 1e18f)) rho2 = 1e18f; /* huge, infinite or NaN */
    /* floor(log2(rho2 * 2)) is the float's exponent field (zero and denormals come out at -127: level 0) */
    float twice = rho2 * 2.0f;
    uint32_t bits;
    memcpy(&bits, &twice, sizeof bits);
    return floor_half((int)(bits >> 23) - 127);
}

static const uint16_t white_texel = 0xFFFF, black_texel = 0x0000;
static const r3_texture white_texture = { &white_texel, 0, 0, NULL, 0 };
static const r3_texture black_texture = { &black_texel, 0, 0, NULL, 0 };

/* 0..255 -> 0..256, so that 255 means "all of it" in a >> 8 multiply */
static int unit_256(int value) { return value + (value >> 7); }

/* 4x4 ordered dither thresholds (0..255). Blending in 565 truncates every channel; with 5-bit red and blue and a
   6-bit green, many faint layers (smoke) would lose more red and blue than green and drift to green. Rounding
   against a threshold that changes per pixel - and, through ctx->blend_phase, per layer, so a pixel stacked
   sixteen times meets all sixteen - is unbiased, so the colour converges where it should. */
static const uint8_t dither[4][4] = {
    { 8, 136, 40, 168 }, { 200, 72, 232, 104 }, { 56, 184, 24, 152 }, { 248, 120, 216, 88 }
};

static uint16_t blend_pixel(uint16_t source, uint16_t target, int a, r3_blend mode, int bias)
{
    int sr = source >> 11, sg = (source >> 5) & 63, sb = source & 31;
    int dr = target >> 11, dg = (target >> 5) & 63, db = target & 31;
    if (mode == R3_BLEND_ADD) {
        dr += (sr * a + bias) >> 8; dg += (sg * a + bias) >> 8; db += (sb * a + bias) >> 8;
        if (dr > 31) dr = 31;
        if (dg > 63) dg = 63;
        if (db > 31) db = 31;
    } else {
        dr += ((sr - dr) * a + bias) >> 8; dg += ((sg - dg) * a + bias) >> 8; db += ((sb - db) * a + bias) >> 8;
    }
    return (uint16_t)((dr << 11) | (dg << 5) | db);
}

r3_vec3 r3_vec3_make(float x, float y, float z) { r3_vec3 v = { x, y, z }; return v; }
static r3_vec3 add(r3_vec3 a, r3_vec3 b) { return r3_vec3_make(a.x + b.x, a.y + b.y, a.z + b.z); }
static r3_vec3 sub(r3_vec3 a, r3_vec3 b) { return r3_vec3_make(a.x - b.x, a.y - b.y, a.z - b.z); }
static r3_vec3 scale(r3_vec3 a, float s) { return r3_vec3_make(a.x * s, a.y * s, a.z * s); }
static float dot(r3_vec3 a, r3_vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static r3_vec3 cross(r3_vec3 a, r3_vec3 b)
{
    return r3_vec3_make(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

r3_vec3 r3_vec3_normalize(r3_vec3 v)
{
    float length = sqrtf(dot(v, v));
    return length > 0.0f ? scale(v, 1.0f / length) : v;
}

static r3_vec3 transform_point(const r3_mat4 *m, r3_vec3 p)
{
    const float *e = m->m;
    return r3_vec3_make(e[0] * p.x + e[4] * p.y + e[8] * p.z + e[12],
                        e[1] * p.x + e[5] * p.y + e[9] * p.z + e[13],
                        e[2] * p.x + e[6] * p.y + e[10] * p.z + e[14]);
}

static r3_vec3 transform_direction(const r3_mat4 *m, r3_vec3 d)
{
    const float *e = m->m;
    return r3_vec3_make(e[0] * d.x + e[4] * d.y + e[8] * d.z,
                        e[1] * d.x + e[5] * d.y + e[9] * d.z,
                        e[2] * d.x + e[6] * d.y + e[10] * d.z);
}

r3_mat4 r3_mat4_identity(void)
{
    r3_mat4 r = { { 0 } };
    r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.0f;
    return r;
}

r3_mat4 r3_mat4_multiply(const r3_mat4 *a, const r3_mat4 *b)
{
    r3_mat4 r;
    for (int column = 0; column < 4; column++)
        for (int row = 0; row < 4; row++) {
            float sum = 0.0f;
            for (int k = 0; k < 4; k++) sum += a->m[k * 4 + row] * b->m[column * 4 + k];
            r.m[column * 4 + row] = sum;
        }
    return r;
}

r3_mat4 r3_mat4_translation(float x, float y, float z)
{
    r3_mat4 r = r3_mat4_identity();
    r.m[12] = x; r.m[13] = y; r.m[14] = z;
    return r;
}

r3_mat4 r3_mat4_scale(float x, float y, float z)
{
    r3_mat4 r = r3_mat4_identity();
    r.m[0] = x; r.m[5] = y; r.m[10] = z;
    return r;
}

r3_mat4 r3_mat4_rotation_x(float radians)
{
    r3_mat4 r = r3_mat4_identity();
    float c = cosf(radians), s = sinf(radians);
    r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c;
    return r;
}

r3_mat4 r3_mat4_rotation_y(float radians)
{
    r3_mat4 r = r3_mat4_identity();
    float c = cosf(radians), s = sinf(radians);
    r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c;
    return r;
}

r3_mat4 r3_mat4_rotation_z(float radians)
{
    r3_mat4 r = r3_mat4_identity();
    float c = cosf(radians), s = sinf(radians);
    r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c;
    return r;
}

r3_mat4 r3_mat4_look_at(r3_vec3 eye, r3_vec3 target, r3_vec3 up)
{
    r3_vec3 forward = r3_vec3_normalize(sub(target, eye));
    r3_vec3 side = r3_vec3_normalize(cross(forward, up));
    r3_vec3 true_up = cross(side, forward);
    r3_mat4 r = r3_mat4_identity();
    r.m[0] = side.x;     r.m[4] = side.y;     r.m[8] = side.z;      r.m[12] = -dot(side, eye);
    r.m[1] = true_up.x;  r.m[5] = true_up.y;  r.m[9] = true_up.z;   r.m[13] = -dot(true_up, eye);
    r.m[2] = -forward.x; r.m[6] = -forward.y; r.m[10] = -forward.z; r.m[14] = dot(forward, eye);
    return r;
}

r3_mat4 r3_mat4_inverse_affine(const r3_mat4 *m)
{
    const float *e = m->m;
    float a = e[0], b = e[4], c = e[8], d = e[1], f = e[5], g = e[9], h = e[2], i = e[6], j = e[10];
    float det = a * (f * j - g * i) - b * (d * j - g * h) + c * (d * i - f * h);
    float inv_det = det != 0.0f ? 1.0f / det : 0.0f;
    r3_mat4 r = r3_mat4_identity();
    r.m[0] = (f * j - g * i) * inv_det;  r.m[4] = -(b * j - c * i) * inv_det; r.m[8] = (b * g - c * f) * inv_det;
    r.m[1] = -(d * j - g * h) * inv_det; r.m[5] = (a * j - c * h) * inv_det;  r.m[9] = -(a * g - c * d) * inv_det;
    r.m[2] = (d * i - f * h) * inv_det;  r.m[6] = -(a * i - b * h) * inv_det; r.m[10] = (a * f - b * d) * inv_det;
    r3_vec3 translation = transform_direction(&r, r3_vec3_make(e[12], e[13], e[14]));
    r.m[12] = -translation.x; r.m[13] = -translation.y; r.m[14] = -translation.z;
    return r;
}

uint16_t r3_rgb565(int r, int g, int b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

void r3_init(r3_context *ctx, int width, int height, uint16_t *color, uint16_t *depth, uint8_t *stencil,
             r3_clip_vertex *scratch, int scratch_capacity)
{
    memset(ctx, 0, sizeof *ctx);
    ctx->width = width;
    ctx->height = height;
    ctx->half_width = width * 0.5f;
    ctx->half_height = height * 0.5f;
    ctx->color = color;
    ctx->depth = depth;
    ctx->stencil = stencil;
    ctx->scratch = scratch;
    ctx->scratch_capacity = scratch_capacity;
    ctx->shadow_brightness = 128;
    ctx->band_begin = 0;
    ctx->band_end = height;
    r3_mat4 identity = r3_mat4_identity();
    r3_set_camera(ctx, &identity, 1.0f, 0.1f);
}

void r3_set_camera(r3_context *ctx, const r3_mat4 *view, float vertical_fov_radians, float near_plane)
{
    ctx->view = *view;
    ctx->projection_y = 1.0f / tanf(vertical_fov_radians * 0.5f);
    ctx->projection_x = ctx->projection_y * (float)ctx->height / (float)ctx->width;
    ctx->near_plane = near_plane;
    ctx->depth_scale = near_plane * 65000.0f * (float)(1 << DEPTH_SHIFT);
}

void r3_set_fog(r3_context *ctx, uint16_t color, float start, float end)
{
    ctx->fog_color = color;
    ctx->fog_start = start;
    ctx->fog_end = end;
}

/* How much fog (0..256) at view depth w, as a line in w that fog_amount clamps. ADD draws fade to black, which
   takes their light away, instead of to the fog colour. Sets fogged = 0 when fog is off. */
/* RGB565 spread over 32 bits with room above every channel (green on top: 00000gggggg00000rrrrr000000bbbbb), so
   one multiply scales all three at once */
static uint32_t spread565(uint16_t c) { return ((uint32_t)c | (uint32_t)c << 16) & 0x07E0F81Fu; }

static void fog_setup(const r3_context *ctx, r3_blend blend, int *fogged, uint32_t *fog_target, float *fog_scale,
                      float *fog_offset)
{
    *fogged = ctx->fog_end > ctx->fog_start;
    if (!*fogged) return;
    *fog_target = spread565(blend == R3_BLEND_ADD ? 0 : ctx->fog_color);
    *fog_scale = 256.0f / (ctx->fog_end - ctx->fog_start);
    *fog_offset = -ctx->fog_start * *fog_scale;
}

static int32_t fog_amount(float w, float scale, float offset) /* 16.16, 0..256 */
{
    float amount = w * scale + offset;
    amount = amount < 0.0f ? 0.0f : amount > 256.0f ? 256.0f : amount;
    return (int32_t)(amount * FIXED_ONE);
}

/* The pixel moved amount / 256 (0..256) of the way to the fog, in 32 steps: the ordered dither threshold (0..255)
   rounds the amount, so the steps blend into each other instead of showing as bands. Blending all three channels
   in one spread multiply costs half of doing them one by one. */
static uint16_t fog_pixel(uint16_t c, int amount, uint32_t fog_target, int threshold)
{
    uint32_t f = (uint32_t)(amount * 32 + threshold) >> 8; /* 0..32 */
    uint32_t mixed = ((spread565(c) * (32 - f) + fog_target * f + 0x02008010u) >> 5) & 0x07E0F81Fu; /* + half, rounded */
    return (uint16_t)(mixed | mixed >> 16);
}

void r3_set_band(r3_context *ctx, int y_begin, int y_end)
{
    ctx->band_begin = y_begin < 0 ? 0 : y_begin > ctx->height ? ctx->height : y_begin;
    ctx->band_end = y_end < ctx->band_begin ? ctx->band_begin : y_end > ctx->height ? ctx->height : y_end;
}

void r3_clear(r3_context *ctx, uint16_t clear_color)
{
    size_t first = (size_t)ctx->band_begin * (size_t)ctx->width;
    size_t count = (size_t)(ctx->band_end - ctx->band_begin) * (size_t)ctx->width;
    uint16_t *color = ctx->color + first;
    for (size_t i = 0; i < count; i++) color[i] = clear_color;
    memset(ctx->depth + first, 0, count * sizeof *ctx->depth);
    if (ctx->stencil) memset(ctx->stencil + first, 0, count);
}

static float plane_distance(const r3_clip_vertex *v, int plane, float near_plane)
{
    switch (plane) {
    case PLANE_NEAR:  return v->w - near_plane;
    case PLANE_RIGHT: return v->w - v->x;
    case PLANE_LEFT:  return v->w + v->x;
    case PLANE_TOP:   return v->w - v->y;
    default:          return v->w + v->y;
    }
}

static void to_clip(const r3_context *ctx, r3_vec3 world, r3_clip_vertex *out)
{
    r3_vec3 view = transform_point(&ctx->view, world);
    out->x = view.x * ctx->projection_x;
    out->y = view.y * ctx->projection_y;
    out->w = -view.z;
    out->outcode = 0;
    for (int plane = 0; plane < PLANE_COUNT; plane++)
        if (plane_distance(out, plane, ctx->near_plane) < 0.0f) out->outcode |= (uint8_t)(1 << plane);
}

static void lerp_clip_vertex(const r3_clip_vertex *a, const r3_clip_vertex *b, float t, r3_clip_vertex *out)
{
#define LERP(field) out->field = a->field + (b->field - a->field) * t
    LERP(x); LERP(y); LERP(w); LERP(u); LERP(v);
    LERP(lightmap_u); LERP(lightmap_v); LERP(r); LERP(g); LERP(b);
    LERP(diffuse_r); LERP(diffuse_g); LERP(diffuse_b); LERP(slope_u); LERP(slope_v);
#undef LERP
}

static int clip_polygon(const r3_context *ctx, const r3_clip_vertex *in, int count, r3_clip_vertex *out, int plane)
{
    int out_count = 0;
    for (int i = 0; i < count; i++) {
        const r3_clip_vertex *a = &in[i], *b = &in[(i + 1) % count];
        float distance_a = plane_distance(a, plane, ctx->near_plane);
        float distance_b = plane_distance(b, plane, ctx->near_plane);
        if (distance_a >= 0.0f) out[out_count++] = *a;
        if ((distance_a >= 0.0f) != (distance_b >= 0.0f))
            lerp_clip_vertex(a, b, distance_a / (distance_a - distance_b), &out[out_count++]);
    }
    return out_count;
}

/* Projection in two steps: the position, which is all back-face culling needs, then the other attributes for the
   triangles that are drawn. */
static void project_position(const r3_context *ctx, const r3_clip_vertex *c, screen_vertex *s)
{
    float inv_w = 1.0f / c->w;
    s->x = ctx->half_width + c->x * inv_w * ctx->half_width;
    s->y = ctx->half_height - c->y * inv_w * ctx->half_height;
    s->attr[ATTR_INV_W] = inv_w;
}

static void project_attributes(const r3_clip_vertex *c, screen_vertex *s, int attribute_count)
{
    float inv_w = s->attr[ATTR_INV_W];
    if (attribute_count == 1) return;
    s->attr[ATTR_U] = c->u * inv_w;
    s->attr[ATTR_V] = c->v * inv_w;
    s->attr[ATTR_LIGHTMAP_U] = c->lightmap_u * inv_w;
    s->attr[ATTR_LIGHTMAP_V] = c->lightmap_v * inv_w;
    s->attr[ATTR_R] = c->r;
    s->attr[ATTR_G] = c->g;
    s->attr[ATTR_B] = c->b;
    if (attribute_count == ATTR_BASIC_COUNT) return;
    s->attr[ATTR_DIFFUSE_R] = c->diffuse_r; /* like r, g, b: linear on screen, as Gouraud shading is */
    s->attr[ATTR_DIFFUSE_G] = c->diffuse_g;
    s->attr[ATTR_DIFFUSE_B] = c->diffuse_b;
    s->attr[ATTR_SLOPE_U] = c->slope_u;
    s->attr[ATTR_SLOPE_V] = c->slope_v;
}

static int clamp_int(int value, int low, int high) { return value < low ? low : value > high ? high : value; }

/* (int)ceilf(f) without the library call: truncate, then step up if that went down. Out of range it gives what the
   conversion gives (the callers clamp). */
static int ceil_int(float f)
{
    int i = (int)f;
    return i + ((float)i < f);
}

static uint32_t depth_at(const r3_context *ctx, const float *base, const float *dx, const float *dy, float px, float py)
{
    return (uint32_t)((base[ATTR_INV_W] + dx[ATTR_INV_W] * px + dy[ATTR_INV_W] * py) * ctx->depth_scale);
}

static void stencil_span(r3_context *ctx, int y, int x_begin, int x_end,
                         const float *base, const float *dx, const float *dy, int delta)
{
    uint32_t depth_value = depth_at(ctx, base, dx, dy, x_begin + 0.5f, y + 0.5f);
    int32_t depth_step = (int32_t)(dx[ATTR_INV_W] * ctx->depth_scale);
    int offset = y * ctx->width;
    uint16_t *depth = ctx->depth + offset;
    uint8_t *stencil = ctx->stencil + offset;
    for (int x = x_begin; x < x_end; x++) {
        if ((uint16_t)(depth_value >> DEPTH_SHIFT) <= depth[x]) stencil[x] = (uint8_t)(stencil[x] + delta);
        depth_value += (uint32_t)depth_step;
    }
}

#if defined(_MSC_VER)
#define R3_FORCE_INLINE static __forceinline
#elif defined(__GNUC__)
#define R3_FORCE_INLINE static inline __attribute__((always_inline))
#else
#define R3_FORCE_INLINE static inline
#endif

/* Compiled eight times, with mipped, fogged and lightmapped constants: choosing a level per span makes the texture
   pointer and masks change inside the span loop, fog adds a step to every pixel, and a lightmap a lookup; draws
   without them should not pay. Without a lightmap (the black 1 x 1 default) the lookup would add 0. */
R3_FORCE_INLINE void shaded_span(r3_context *ctx, int y, int x_begin, int x_end, const float *base,
                                 const float *dx, const float *dy, const raster_state *rs, const int mipped,
                                 const int fogged, const int lightmapped)
{
    float px = x_begin + 0.5f, py = y + 0.5f;
    float inv_w = base[ATTR_INV_W] + dx[ATTR_INV_W] * px + dy[ATTR_INV_W] * py;
    float u_over_w = base[ATTR_U] + dx[ATTR_U] * px + dy[ATTR_U] * py;
    float v_over_w = base[ATTR_V] + dx[ATTR_V] * px + dy[ATTR_V] * py;
    float lu_over_w = base[ATTR_LIGHTMAP_U] + dx[ATTR_LIGHTMAP_U] * px + dy[ATTR_LIGHTMAP_U] * py;
    float lv_over_w = base[ATTR_LIGHTMAP_V] + dx[ATTR_LIGHTMAP_V] * px + dy[ATTR_LIGHTMAP_V] * py;

    int32_t r = (int32_t)((base[ATTR_R] + dx[ATTR_R] * px + dy[ATTR_R] * py) * FIXED_ONE);
    int32_t g = (int32_t)((base[ATTR_G] + dx[ATTR_G] * px + dy[ATTR_G] * py) * FIXED_ONE);
    int32_t b = (int32_t)((base[ATTR_B] + dx[ATTR_B] * px + dy[ATTR_B] * py) * FIXED_ONE);
    int32_t r_step = (int32_t)(dx[ATTR_R] * FIXED_ONE);
    int32_t g_step = (int32_t)(dx[ATTR_G] * FIXED_ONE);
    int32_t b_step = (int32_t)(dx[ATTR_B] * FIXED_ONE);

    uint32_t depth_value = depth_at(ctx, base, dx, dy, px, py);
    int32_t depth_step = (int32_t)(dx[ATTR_INV_W] * ctx->depth_scale);

    const int base_width_bits = rs->texture->width_bits, base_height_bits = rs->texture->height_bits;
    const uint16_t *texels = rs->texture->texels, *lumels = rs->lightmap->texels;
    uint32_t texture_width_bits = (uint32_t)base_width_bits, lightmap_width_bits = rs->lightmap->width_bits;
    uint32_t texture_u_mask = (1u << texture_width_bits) - 1, texture_v_mask = (1u << base_height_bits) - 1;
    uint32_t lightmap_u_mask = (1u << lightmap_width_bits) - 1, lightmap_v_mask = (1u << rs->lightmap->height_bits) - 1;

    int offset = y * ctx->width + x_begin;
    uint16_t *color = ctx->color + offset;
    uint16_t *depth = ctx->depth + offset;

    const uint8_t *alpha = rs->texture->alpha;
    const uint16_t *const base_texels = texels;
    const uint8_t *const base_alpha = alpha;
    const r3_blend blend = rs->blend;
    const int alpha_cut = rs->alpha_cut, opacity = rs->opacity;
    const r3_normal_map *normal_map = rs->normal_map;
    const int plain = blend == R3_BLEND_OPAQUE && (alpha_cut == 0 || !alpha) && !normal_map;
    const int bumped = blend == R3_BLEND_OPAQUE && (alpha_cut == 0 || !alpha) && normal_map; /* opaque, no cut */

    /* normal map: sampled with the texture's coordinates, rescaled to its own size */
    const int8_t *normals = NULL;
    uint32_t normal_u_shift = 0, normal_v_shift = 0, normal_u_mask = 0, normal_v_mask = 0, normal_width_bits = 0;
    int32_t dr = 0, dg = 0, db = 0, dr_step = 0, dg_step = 0, db_step = 0;
    int32_t su = 0, sv = 0, su_step = 0, sv_step = 0;
    if (normal_map) {
        normals = normal_map->xyz;
        normal_width_bits = normal_map->width_bits;
        normal_u_shift = 16 + texture_width_bits - normal_map->width_bits;
        normal_v_shift = 16 + (uint32_t)base_height_bits - normal_map->height_bits;
        normal_u_mask = (1u << normal_map->width_bits) - 1;
        normal_v_mask = (1u << normal_map->height_bits) - 1;
#define START(attr) (int32_t)((base[attr] + dx[attr] * px + dy[attr] * py) * FIXED_ONE)
        dr = START(ATTR_DIFFUSE_R); dg = START(ATTR_DIFFUSE_G); db = START(ATTR_DIFFUSE_B);
        su = START(ATTR_SLOPE_U); sv = START(ATTR_SLOPE_V);
#undef START
        dr_step = (int32_t)(dx[ATTR_DIFFUSE_R] * FIXED_ONE); dg_step = (int32_t)(dx[ATTR_DIFFUSE_G] * FIXED_ONE);
        db_step = (int32_t)(dx[ATTR_DIFFUSE_B] * FIXED_ONE);
        su_step = (int32_t)(dx[ATTR_SLOPE_U] * FIXED_ONE); sv_step = (int32_t)(dx[ATTR_SLOPE_V] * FIXED_ONE);
    }
    const uint32_t phase = ctx->blend_phase;
    const uint8_t *dither_row = dither[(y + (int)(phase >> 2)) & 3];
    const int dither_x = x_begin + (int)phase;
    const uint16_t *span_start = color;

    float w = 1.0f / inv_w;
    int32_t u = (int32_t)(u_over_w * w * FIXED_ONE), v = (int32_t)(v_over_w * w * FIXED_ONE);
    int32_t lu = (int32_t)(lu_over_w * w * FIXED_ONE), lv = (int32_t)(lv_over_w * w * FIXED_ONE);

    /* u and v count texels of the mip level in use (16.16), so the lookup below stays a shift by 16; the scales
       take the base level's coordinates to that level's */
    const int normal_lod_offset = normal_map ? (int)normal_map->width_bits - base_width_bits : 0;
    int texture_level = 0, normal_level = 0;
    uint32_t texture_height_bits = (uint32_t)base_height_bits;
    float u_scale = FIXED_ONE, v_scale = FIXED_ONE;

    /* Texels per pixel. With U = u/w and W = 1/w, u = U / W and du/dx = (dU/dx * W - U * dW/dx) * w^2. Along a
       row the bracket stays the same for x (its own x derivative cancels), and for y it changes by a fixed
       amount per pixel, so a span needs a few multiplies: |d/dx| and |d/dy| squared are across * w^4 and
       down * w^4. The level comes from their geometric mean: on a floor seen at a low angle the steps down the
       screen are far longer than across it, and the longer one alone blurs the floor flat, the way GPUs without
       anisotropic filtering do; the mean keeps the detail across and lets a little aliasing through down. It is
       kept within 8 : 1 of the longer step, so a texture that does not change across at all still gets levels. */
    float across = 0.0f, down_u = 0.0f, down_v = 0.0f, down_u_step = 0.0f, down_v_step = 0.0f;
    if (mipped) {
        float across_u = dx[ATTR_U] * inv_w - u_over_w * dx[ATTR_INV_W];
        float across_v = dx[ATTR_V] * inv_w - v_over_w * dx[ATTR_INV_W];
        across = across_u * across_u + across_v * across_v;
        down_u = dy[ATTR_U] * inv_w - u_over_w * dy[ATTR_INV_W];
        down_v = dy[ATTR_V] * inv_w - v_over_w * dy[ATTR_INV_W];
        down_u_step = dy[ATTR_U] * dx[ATTR_INV_W] - dx[ATTR_U] * dy[ATTR_INV_W];
        down_v_step = dy[ATTR_V] * dx[ATTR_INV_W] - dx[ATTR_V] * dy[ATTR_INV_W];
    }

    /* fog: exact at the ends of each span, a straight line between them, like the texture coordinates */
    const uint32_t fog_target = rs->fog_target;
    int32_t fog = fogged ? fog_amount(w, rs->fog_scale, rs->fog_offset) : 0, fog_step = 0;

    int remaining = x_end - x_begin;
    while (remaining > 0) {
        int n = remaining < R3_SPAN_LENGTH ? remaining : R3_SPAN_LENGTH;
        if (mipped) {
            float down = down_u * down_u + down_v * down_v, w2 = w * w;
            float longer = across > down ? across : down, mean = sqrtf(across * down);
            if (mean < longer * (1.0f / 64.0f)) mean = longer * (1.0f / 64.0f); /* at most 8 : 1 apart */
            int lod = mip_lod(mean * w2 * w2);
            down_u += down_u_step * (float)n;
            down_v += down_v_step * (float)n;
            int level = clamp_int(lod, 0, rs->texture_levels);
            int normal = normals ? clamp_int(lod + normal_lod_offset, 0, rs->normal_levels) : 0;
            if (level != texture_level) {
                const mip_level *m = &rs->texture_mips[level];
                texture_level = level;
                texture_width_bits = m->width_bits;
                texture_height_bits = m->height_bits;
                texels = base_texels + m->offset;
                alpha = base_alpha ? base_alpha + m->offset : NULL;
                texture_u_mask = m->u_mask;
                texture_v_mask = m->v_mask;
                u_scale = m->u_scale;
                v_scale = m->v_scale;
                u = (int32_t)(u_over_w * w * u_scale);
                v = (int32_t)(v_over_w * w * v_scale);
                normal_level = -1; /* the normal map's shifts depend on the texture level too */
            }
            if (normals && normal != normal_level) {
                /* the normal map's own level, reached from the texture level's coordinates */
                normal_level = normal;
                normals = normal_map->xyz + 3 * (size_t)rs->normal_offsets[normal];
                uint32_t wb = (uint32_t)level_bits(normal_map->width_bits, normal);
                uint32_t hb = (uint32_t)level_bits(normal_map->height_bits, normal);
                normal_width_bits = wb;
                normal_u_shift = 16 + texture_width_bits - wb;
                normal_v_shift = 16 + texture_height_bits - hb;
                normal_u_mask = (1u << wb) - 1;
                normal_v_mask = (1u << hb) - 1;
            }
        }
        inv_w += dx[ATTR_INV_W] * n;
        u_over_w += dx[ATTR_U] * n;
        v_over_w += dx[ATTR_V] * n;
        if (lightmapped) {
            lu_over_w += dx[ATTR_LIGHTMAP_U] * n;
            lv_over_w += dx[ATTR_LIGHTMAP_V] * n;
        }
        w = 1.0f / (inv_w > 1e-6f ? inv_w : 1e-6f);
        int32_t u_next = (int32_t)(u_over_w * w * u_scale), v_next = (int32_t)(v_over_w * w * v_scale);
        int32_t lu_next = 0, lv_next = 0, fog_next = 0;
        if (lightmapped) {
            lu_next = (int32_t)(lu_over_w * w * FIXED_ONE);
            lv_next = (int32_t)(lv_over_w * w * FIXED_ONE);
        }
        if (fogged) fog_next = fog_amount(w, rs->fog_scale, rs->fog_offset);
        int32_t u_step = 0, v_step = 0, lu_step = 0, lv_step = 0;
        /* A span cut short by the triangle's edge divides by n; with n a constant in each case the compiler
           divides by multiplying, which gives the same quotients without the slow division. */
#define SPAN_STEPS(k)                                                                                                \
    do {                                                                                                             \
        u_step = (u_next - u) / (k); v_step = (v_next - v) / (k);                                                    \
        if (lightmapped) { lu_step = (lu_next - lu) / (k); lv_step = (lv_next - lv) / (k); }                         \
        if (fogged) fog_step = (fog_next - fog) / (k);                                                               \
    } while (0)
        if (n == R3_SPAN_LENGTH) SPAN_STEPS(R3_SPAN_LENGTH);
        else switch (n) {
            case 1: SPAN_STEPS(1); break;   case 2: SPAN_STEPS(2); break;   case 3: SPAN_STEPS(3); break;
            case 4: SPAN_STEPS(4); break;   case 5: SPAN_STEPS(5); break;   case 6: SPAN_STEPS(6); break;
            case 7: SPAN_STEPS(7); break;   case 8: SPAN_STEPS(8); break;   case 9: SPAN_STEPS(9); break;
            case 10: SPAN_STEPS(10); break; case 11: SPAN_STEPS(11); break; case 12: SPAN_STEPS(12); break;
            case 13: SPAN_STEPS(13); break; case 14: SPAN_STEPS(14); break; case 15: SPAN_STEPS(15); break;
            default: SPAN_STEPS(n); break;
        }
#undef SPAN_STEPS
#define TEXEL_INDEX ((((uint32_t)v >> 16) & texture_v_mask) << texture_width_bits | (((uint32_t)u >> 16) & texture_u_mask))
#define LIT(texel, extra_r, extra_g, extra_b)                                                                         \
    do {                                                                                                             \
        uint16_t lumel = lightmapped ? lumels[((((uint32_t)lv >> 16) & lightmap_v_mask) << lightmap_width_bits) |    \
                                              (((uint32_t)lu >> 16) & lightmap_u_mask)] : 0;                         \
        int light_r = ((lumel >> 8) & 0xF8) + (r >> 16) + (extra_r);                                                 \
        int light_g = ((lumel >> 3) & 0xFC) + (g >> 16) + (extra_g);                                                 \
        int light_b = ((lumel << 3) & 0xF8) + (b >> 16) + (extra_b);                                                 \
        light_r &= ~(light_r >> 31); light_g &= ~(light_g >> 31); light_b &= ~(light_b >> 31);                       \
        if (light_r > 255) light_r = 255;                                                                            \
        if (light_g > 255) light_g = 255;                                                                            \
        if (light_b > 255) light_b = 255;                                                                            \
        lit = (uint16_t)(((((texel >> 11) * light_r) >> 8) << 11) | (((((texel >> 5) & 63) * light_g) >> 8) << 5) | \
                         (((texel & 31) * light_b) >> 8));                                                           \
    } while (0)
        if (plain) {
            for (int i = 0; i < n; i++) {
                uint16_t z = (uint16_t)(depth_value >> DEPTH_SHIFT);
                if (z > *depth) {
                    *depth = z;
                    uint16_t texel = texels[TEXEL_INDEX], lit;
                    LIT(texel, 0, 0, 0);
                    if (fogged)
                        lit = fog_pixel(lit, fog >> 16, fog_target, dither_row[(dither_x + (int)(color - span_start)) & 3]);
                    *color = lit;
                }
                u += u_step; v += v_step;
                if (lightmapped) { lu += lu_step; lv += lv_step; }
                r += r_step; g += g_step; b += b_step;
                if (fogged) fog += fog_step;
                depth_value += (uint32_t)depth_step;
                color++; depth++;
            }
        } else if (bumped) {
            /* the common normal-mapped wall: as below, without the alpha and blend tests */
            for (int i = 0; i < n; i++) {
                uint16_t z = (uint16_t)(depth_value >> DEPTH_SHIFT);
                if (z > *depth) {
                    *depth = z;
                    uint16_t texel = texels[TEXEL_INDEX], lit;
                    const int8_t *texel_normal = normals + 3 * ((((uint32_t)v >> normal_v_shift) & normal_v_mask) << normal_width_bits |
                                                     (((uint32_t)u >> normal_u_shift) & normal_u_mask));
                    int tilt = ((texel_normal[2] * 256 + texel_normal[0] * (su >> 8) +
                                 texel_normal[1] * (sv >> 8)) * 516 + 32768) >> 16;
                    tilt = clamp_int(tilt, 0, 1024);
                    LIT(texel, ((dr >> 16) * tilt) >> 8, ((dg >> 16) * tilt) >> 8, ((db >> 16) * tilt) >> 8);
                    if (fogged)
                        lit = fog_pixel(lit, fog >> 16, fog_target, dither_row[(dither_x + (int)(color - span_start)) & 3]);
                    *color = lit;
                }
                u += u_step; v += v_step;
                if (lightmapped) { lu += lu_step; lv += lv_step; }
                r += r_step; g += g_step; b += b_step;
                dr += dr_step; dg += dg_step; db += db_step; su += su_step; sv += sv_step;
                if (fogged) fog += fog_step;
                depth_value += (uint32_t)depth_step;
                color++; depth++;
            }
        } else {
            /* alpha cut, ALPHA and ADD: the texel's alpha decides before anything is written */
            for (int i = 0; i < n; i++) {
                uint16_t z = (uint16_t)(depth_value >> DEPTH_SHIFT);
                if (z > *depth) {
                    uint32_t index = TEXEL_INDEX;
                    int coverage = alpha ? alpha[index] : 255;
                    if (coverage >= alpha_cut) {
                        uint16_t texel = texels[index], lit;
                        int extra_r = 0, extra_g = 0, extra_b = 0;
                        if (normals) {
                            /* the diffuse part scaled by n . L / L.z, with L = (slope_u, slope_v, 1) */
                            const int8_t *texel_normal = normals + 3 * ((((uint32_t)v >> normal_v_shift) & normal_v_mask) << normal_width_bits |
                                                             (((uint32_t)u >> normal_u_shift) & normal_u_mask));
                            int tilt = ((texel_normal[2] * 256 + texel_normal[0] * (su >> 8) +
                                         texel_normal[1] * (sv >> 8)) * 516 + 32768) >> 16; /* / 127, rounded */
                            tilt = clamp_int(tilt, 0, 1024);
                            extra_r = ((dr >> 16) * tilt) >> 8;
                            extra_g = ((dg >> 16) * tilt) >> 8;
                            extra_b = ((db >> 16) * tilt) >> 8;
                        }
                        LIT(texel, extra_r, extra_g, extra_b);
                        if (fogged)
                            lit = fog_pixel(lit, fog >> 16, fog_target,
                                            dither_row[(dither_x + (int)(color - span_start)) & 3]);
                        if (blend == R3_BLEND_OPAQUE) {
                            *depth = z;
                            *color = lit;
                        } else {
                            *color = blend_pixel(lit, *color, (unit_256(coverage) * opacity) >> 8, blend,
                                                 dither_row[(dither_x + (int)(color - span_start)) & 3]);
                        }
                    }
                }
                u += u_step; v += v_step;
                if (lightmapped) { lu += lu_step; lv += lv_step; }
                r += r_step; g += g_step; b += b_step;
                dr += dr_step; dg += dg_step; db += db_step; su += su_step; sv += sv_step;
                if (fogged) fog += fog_step;
                depth_value += (uint32_t)depth_step;
                color++; depth++;
            }
        }
#undef LIT
#undef TEXEL_INDEX
        u = u_next; v = v_next; lu = lu_next; lv = lv_next;
        fog = fog_next;
        remaining -= n;
    }
}

#define SHADED_SPAN_VARIANT(name, mipped, fogged, lightmapped)                                                     \
    static void name(r3_context *ctx, int y, int x_begin, int x_end, const float *base, const float *dx,          \
                     const float *dy, const raster_state *rs)                                                    \
    {                                                                                                            \
        shaded_span(ctx, y, x_begin, x_end, base, dx, dy, rs, mipped, fogged, lightmapped);                      \
    }
SHADED_SPAN_VARIANT(span_000, 0, 0, 0)
SHADED_SPAN_VARIANT(span_001, 0, 0, 1)
SHADED_SPAN_VARIANT(span_010, 0, 1, 0)
SHADED_SPAN_VARIANT(span_011, 0, 1, 1)
SHADED_SPAN_VARIANT(span_100, 1, 0, 0)
SHADED_SPAN_VARIANT(span_101, 1, 0, 1)
SHADED_SPAN_VARIANT(span_110, 1, 1, 0)
SHADED_SPAN_VARIANT(span_111, 1, 1, 1)
#undef SHADED_SPAN_VARIANT

typedef void (*span_function)(r3_context *, int, int, int, const float *, const float *, const float *,
                              const raster_state *);
/* indexed by mipped * 4 + fogged * 2 + lightmapped */
static const span_function span_variants[8] = { span_000, span_001, span_010, span_011,
                                                span_100, span_101, span_110, span_111 };

static void raster_triangle(r3_context *ctx, const screen_vertex *v0, const screen_vertex *v1, const screen_vertex *v2,
                            const raster_state *rs, int stencil_delta)
{
    float ex1 = v1->x - v0->x, ey1 = v1->y - v0->y, ex2 = v2->x - v0->x, ey2 = v2->y - v0->y;
    float area = ex1 * ey2 - ex2 * ey1;
    if (area == 0.0f) return;
    float inv_area = 1.0f / area;
    float base[ATTR_COUNT], dx[ATTR_COUNT], dy[ATTR_COUNT];
    for (int i = 0; i < rs->attribute_count; i++) {
        float da1 = v1->attr[i] - v0->attr[i], da2 = v2->attr[i] - v0->attr[i];
        dx[i] = (da1 * ey2 - da2 * ey1) * inv_area;
        dy[i] = (da2 * ex1 - da1 * ex2) * inv_area;
        base[i] = v0->attr[i] - dx[i] * v0->x - dy[i] * v0->y;
    }

    const screen_vertex *top = v0, *mid = v1, *bottom = v2, *swap;
    if (mid->y < top->y) { swap = top; top = mid; mid = swap; }
    if (bottom->y < top->y) { swap = top; top = bottom; bottom = swap; }
    if (bottom->y < mid->y) { swap = mid; mid = bottom; bottom = swap; }

    int y_begin = clamp_int(ceil_int(top->y - 0.5f), ctx->band_begin, ctx->band_end);
    int y_end = clamp_int(ceil_int(bottom->y - 0.5f), ctx->band_begin, ctx->band_end);
    if (y_begin >= y_end) return;

    const int mipped = rs->texture_levels > 0 || rs->normal_levels > 0;
    const span_function span = span_variants[mipped * 4 + (rs->fogged != 0) * 2 + (rs->lightmap != &black_texture)];
    float long_slope = (bottom->x - top->x) / (bottom->y - top->y);
    float upper_slope = mid->y > top->y ? (mid->x - top->x) / (mid->y - top->y) : 0.0f;
    float lower_slope = bottom->y > mid->y ? (bottom->x - mid->x) / (bottom->y - mid->y) : 0.0f;

    for (int y = y_begin; y < y_end; y++) {
        float yc = y + 0.5f;
        float long_x = top->x + long_slope * (yc - top->y);
        float short_x = yc < mid->y ? top->x + upper_slope * (yc - top->y) : mid->x + lower_slope * (yc - mid->y);
        float left = long_x < short_x ? long_x : short_x;
        float right = long_x < short_x ? short_x : long_x;
        int x_begin = clamp_int(ceil_int(left - 0.5f), 0, ctx->width);
        int x_end = clamp_int(ceil_int(right - 0.5f), 0, ctx->width);
        if (x_begin >= x_end) continue;
        if (rs->stencil_mode) stencil_span(ctx, y, x_begin, x_end, base, dx, dy, stencil_delta);
        else span(ctx, y, x_begin, x_end, base, dx, dy, rs);
    }
}

/* twice the signed area on screen; negative faces the camera */
static float polygon_area(const screen_vertex *screen, int count)
{
    float area = 0.0f;
    for (int i = 0; i < count; i++) {
        int j = (i + 1) % count;
        area += screen[i].x * screen[j].y - screen[j].x * screen[i].y;
    }
    return area;
}

/* whether a polygon leaves rows begin .. end - 1 alone (raster_triangle's own row rule, on the whole polygon) */
static int misses_rows(const screen_vertex *screen, int count, int begin, int end)
{
    float top = screen[0].y, bottom = screen[0].y;
    for (int i = 1; i < count; i++) {
        if (screen[i].y < top) top = screen[i].y;
        if (screen[i].y > bottom) bottom = screen[i].y;
    }
    if (!(top == top && bottom == bottom)) return 0; /* NaN: let the rasterizer have its say */
    return ceil_int(bottom - 0.5f) <= begin || ceil_int(top - 0.5f) >= end;
}

static void draw_triangle(r3_context *ctx, const r3_clip_vertex *a, const r3_clip_vertex *b, const r3_clip_vertex *c,
                          const raster_state *rs)
{
    if (a->outcode & b->outcode & c->outcode) return;
    const r3_clip_vertex *corners[MAX_POLYGON_VERTICES] = { a, b, c };
    int count = 3;
    uint8_t crossed = a->outcode | b->outcode | c->outcode;
    r3_clip_vertex buffers[2][MAX_POLYGON_VERTICES];
    if (crossed) { /* most triangles are inside the view and need no copies */
        r3_clip_vertex *polygon = buffers[0];
        polygon[0] = *a; polygon[1] = *b; polygon[2] = *c;
        for (int plane = 0; plane < PLANE_COUNT && count >= 3; plane++) {
            if (!(crossed & (1 << plane))) continue;
            r3_clip_vertex *target = polygon == buffers[0] ? buffers[1] : buffers[0];
            count = clip_polygon(ctx, polygon, count, target, plane);
            polygon = target;
        }
        if (count < 3) return;
        for (int i = 0; i < count; i++) corners[i] = &polygon[i];
    }

    screen_vertex screen[MAX_POLYGON_VERTICES];
    for (int i = 0; i < count; i++) project_position(ctx, corners[i], &screen[i]);
    if (misses_rows(screen, count, ctx->band_begin, ctx->band_end)) return;
    float area = polygon_area(screen, count);

    int stencil_delta = 0;
    if (rs->stencil_mode) {
        if (area == 0.0f) return;
        stencil_delta = area > 0.0f ? 1 : -1;
    } else if (area >= 0.0f) {
        return;
    }
    for (int i = 0; i < count; i++) project_attributes(corners[i], &screen[i], rs->attribute_count);
    for (int i = 1; i + 1 < count; i++) raster_triangle(ctx, &screen[0], &screen[i], &screen[i + 1], rs, stencil_delta);
}

static void light_vertex(const r3_context *ctx, r3_vec3 position, r3_vec3 normal, r3_clip_vertex *out)
{
    r3_vec3 sum = ctx->ambient;
    for (int i = 0; i < ctx->light_count; i++) {
        const r3_light *light = &ctx->lights[i];
        r3_vec3 to_light;
        float attenuation = 1.0f;
        if (light->type == R3_LIGHT_POINT) {
            r3_vec3 delta = sub(light->position, position);
            float distance = sqrtf(dot(delta, delta));
            if (distance >= light->range || distance <= 0.0f) continue;
            to_light = scale(delta, 1.0f / distance);
            attenuation = 1.0f - distance / light->range;
            attenuation *= attenuation;
        } else {
            to_light = scale(light->direction, -1.0f);
        }
        float lambert = dot(normal, to_light);
        if (lambert > 0.0f) sum = add(sum, scale(light->color, lambert * attenuation));
    }
    out->r = sum.x >= 1.0f ? 255.0f : sum.x * 255.0f;
    out->g = sum.y >= 1.0f ? 255.0f : sum.y * 255.0f;
    out->b = sum.z >= 1.0f ? 255.0f : sum.z * 255.0f;
}

/* The same lights split for normal mapping: ambient into r, g, b, the diffuse part into diffuse_*, and the
   direction the diffuse light comes from, weighted by what each light gives, in the surface frame
   (tangent, bitangent towards the top of the image, normal) as slopes L.x / L.z and L.y / L.z. */
static void light_vertex_bumped(const r3_context *ctx, r3_vec3 position, r3_vec3 normal, r3_vec3 tangent,
                                r3_vec3 bitangent, r3_clip_vertex *out)
{
    r3_vec3 diffuse = r3_vec3_make(0.0f, 0.0f, 0.0f), direction = diffuse;
    for (int i = 0; i < ctx->light_count; i++) {
        const r3_light *light = &ctx->lights[i];
        r3_vec3 to_light;
        float attenuation = 1.0f;
        if (light->type == R3_LIGHT_POINT) {
            r3_vec3 delta = sub(light->position, position);
            float distance = sqrtf(dot(delta, delta));
            if (distance >= light->range || distance <= 0.0f) continue;
            to_light = scale(delta, 1.0f / distance);
            attenuation = 1.0f - distance / light->range;
            attenuation *= attenuation;
        } else {
            to_light = scale(light->direction, -1.0f);
        }
        float lambert = dot(normal, to_light);
        if (lambert <= 0.0f) continue;
        r3_vec3 gives = scale(light->color, lambert * attenuation);
        diffuse = add(diffuse, gives);
        direction = add(direction, scale(to_light, (gives.x + gives.y + gives.z) / lambert));
    }
    out->r = ctx->ambient.x >= 1.0f ? 255.0f : ctx->ambient.x * 255.0f;
    out->g = ctx->ambient.y >= 1.0f ? 255.0f : ctx->ambient.y * 255.0f;
    out->b = ctx->ambient.z >= 1.0f ? 255.0f : ctx->ambient.z * 255.0f;
    out->diffuse_r = diffuse.x >= 4.0f ? 1020.0f : diffuse.x * 255.0f;
    out->diffuse_g = diffuse.y >= 4.0f ? 1020.0f : diffuse.y * 255.0f;
    out->diffuse_b = diffuse.z >= 4.0f ? 1020.0f : diffuse.z * 255.0f;
    float along = dot(direction, normal);
    if (along > 0.0f) {
        float su = dot(direction, tangent) / along, sv = dot(direction, bitangent) / along;
        out->slope_u = su < -8.0f ? -8.0f : su > 8.0f ? 8.0f : su;
        out->slope_v = sv < -8.0f ? -8.0f : sv > 8.0f ? 8.0f : sv;
    } else {
        out->slope_u = out->slope_v = 0.0f;
    }
}

/* the light at vertex i of the mesh, into its scratch entry */
static void light_mesh_vertex(const r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, int normal_mapped, int i,
                              r3_clip_vertex *target)
{
    const r3_vertex *source = &mesh->vertices[i];
    r3_vec3 world = transform_point(model, source->position);
    r3_vec3 normal = r3_vec3_normalize(transform_direction(model, source->normal));
    target->lit = 1;
    if (!normal_mapped) {
        light_vertex(ctx, world, normal, target);
        return;
    }
    /* the bitangent is transformed, not rebuilt with a cross product, so a mirroring model matrix keeps it */
    const float *t = mesh->tangents + (size_t)i * 4;
    r3_vec3 local_tangent = r3_vec3_make(t[0], t[1], t[2]);
    r3_vec3 local_bitangent = scale(cross(source->normal, local_tangent), t[3]);
    r3_vec3 tangent = transform_direction(model, local_tangent);
    tangent = r3_vec3_normalize(sub(tangent, scale(normal, dot(normal, tangent))));
    r3_vec3 bitangent = transform_direction(model, local_bitangent);
    bitangent = sub(bitangent, scale(normal, dot(normal, bitangent)));
    bitangent = r3_vec3_normalize(sub(bitangent, scale(tangent, dot(tangent, bitangent))));
    light_vertex_bumped(ctx, world, normal, tangent, bitangent, target);
}

/* Positions, outcodes, texture coordinates and, in front of the near plane, the projected position of every
   vertex; the lighting comes later, for the vertices that need it. */
static void transform_mesh(const r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, r3_clip_vertex *out)
{
    const r3_texture *texture = mesh->texture ? mesh->texture : &white_texture;
    const r3_texture *lightmap = mesh->lightmap ? mesh->lightmap : &black_texture;
    float texture_width = (float)(1 << texture->width_bits), texture_height = (float)(1 << texture->height_bits);
    float lightmap_width = (float)(1 << lightmap->width_bits), lightmap_height = (float)(1 << lightmap->height_bits);
    for (int i = 0; i < mesh->vertex_count; i++) {
        const r3_vertex *source = &mesh->vertices[i];
        r3_clip_vertex *target = &out[i];
        to_clip(ctx, transform_point(model, source->position), target);
        target->u = source->u * texture_width;
        target->v = source->v * texture_height;
        target->lightmap_u = source->lightmap_u * lightmap_width;
        target->lightmap_v = source->lightmap_v * lightmap_height;
        target->lit = 0;
        if (!(target->outcode & (1 << PLANE_NEAR))) {
            screen_vertex s;
            project_position(ctx, target, &s);
            target->screen_x = s.x;
            target->screen_y = s.y;
            target->inv_w = s.attr[ATTR_INV_W];
        }
    }
}

/* For a triangle that needs no clipping: its corners on screen (as project_position puts them), and whether it
   draws nothing in rows begin .. end - 1 - off them, or facing away. These are draw_triangle's own tests. */
static int unclipped_hidden(const r3_clip_vertex *const corner[3], screen_vertex screen[3], int begin, int end)
{
    for (int k = 0; k < 3; k++) {
        screen[k].x = corner[k]->screen_x;
        screen[k].y = corner[k]->screen_y;
        screen[k].attr[ATTR_INV_W] = corner[k]->inv_w;
    }
    return misses_rows(screen, 3, begin, end) || polygon_area(screen, 3) >= 0.0f;
}

/* Lights the vertices of every triangle that can draw something in rows begin .. end - 1. */
static void light_mesh(const r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, r3_clip_vertex *vertices,
                       int begin, int end)
{
    const int normal_mapped = mesh->normal_map && mesh->tangents;
    const uint16_t *indices = mesh->indices;
    for (int t = 0; t < mesh->triangle_count; t++, indices += 3) {
        r3_clip_vertex *corner[3] = { &vertices[indices[0]], &vertices[indices[1]], &vertices[indices[2]] };
        if (corner[0]->outcode & corner[1]->outcode & corner[2]->outcode) continue;
        screen_vertex screen[3];
        if (!(corner[0]->outcode | corner[1]->outcode | corner[2]->outcode) &&
            unclipped_hidden((const r3_clip_vertex *const *)corner, screen, begin, end))
            continue;
        for (int k = 0; k < 3; k++)
            if (!corner[k]->lit) light_mesh_vertex(ctx, mesh, model, normal_mapped, indices[k], corner[k]);
    }
}

/* Draws the triangles that reach the context's band. lazy: light the vertices on the way (r3_draw_mesh, whose
   vertices are its own); otherwise they must be lit already (r3_prepare_mesh). */
static void raster_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_clip_vertex *vertices, const r3_mat4 *lazy)
{
    const r3_normal_map *normal_map = mesh->normal_map && mesh->tangents ? mesh->normal_map : NULL;
    raster_state rs = {
        mesh->texture ? mesh->texture : &white_texture,
        mesh->lightmap ? mesh->lightmap : &black_texture,
        normal_map ? ATTR_COUNT : ATTR_BASIC_COUNT, 0,
        mesh->blend, mesh->alpha_cut, 256 - unit_256(mesh->transparency),
        normal_map, 0, 0, { { 0 } }, { 0 }, 0, 0, 0.0f, 0.0f /* mip levels and fog: below */
    };
    if (mesh->blend != R3_BLEND_OPAQUE) {
        if (rs.opacity == 0) return;
        ctx->blend_phase++;
    }
    fog_setup(ctx, mesh->blend, &rs.fogged, &rs.fog_target, &rs.fog_scale, &rs.fog_offset);
    rs.texture_levels = usable_levels(rs.texture->width_bits, rs.texture->height_bits, rs.texture->mip_levels);
    if (rs.texture_levels) mip_table(rs.texture_mips, rs.texture->width_bits, rs.texture->height_bits, rs.texture_levels);
    if (normal_map) {
        rs.normal_levels = usable_levels(normal_map->width_bits, normal_map->height_bits, normal_map->mip_levels);
        if (rs.normal_levels) level_offsets(rs.normal_offsets, normal_map->width_bits, normal_map->height_bits, rs.normal_levels);
    }

    const uint16_t *indices = mesh->indices;
    for (int t = 0; t < mesh->triangle_count; t++, indices += 3) {
        const r3_clip_vertex *corner[3] = { &vertices[indices[0]], &vertices[indices[1]], &vertices[indices[2]] };
        if (corner[0]->outcode & corner[1]->outcode & corner[2]->outcode) continue;
        int clipped = (corner[0]->outcode | corner[1]->outcode | corner[2]->outcode) != 0;
        screen_vertex screen[3];
        if (!clipped && unclipped_hidden(corner, screen, ctx->band_begin, ctx->band_end)) continue;
        if (lazy)
            for (int k = 0; k < 3; k++)
                if (!corner[k]->lit)
                    light_mesh_vertex(ctx, mesh, lazy, normal_map != NULL, indices[k], (r3_clip_vertex *)corner[k]);
        if (clipped) {
            draw_triangle(ctx, corner[0], corner[1], corner[2], &rs);
        } else { /* what draw_triangle would do, with the projection and the tests already done */
            for (int k = 0; k < 3; k++) project_attributes(corner[k], &screen[k], rs.attribute_count);
            raster_triangle(ctx, &screen[0], &screen[1], &screen[2], &rs, 0);
        }
    }
}

void r3_draw_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model)
{
    if (mesh->vertex_count > ctx->scratch_capacity) return;
    if (mesh->blend != R3_BLEND_OPAQUE && mesh->transparency == 255) return; /* invisible: skip the vertices too */
    transform_mesh(ctx, mesh, model, ctx->scratch);
    /* Lighting is most of a vertex's cost, so it waits for the first drawn triangle that needs the vertex:
       triangles outside the view, facing away or outside the band never pay for it. */
    raster_mesh(ctx, mesh, ctx->scratch, model);
}

void r3_prepare_mesh(const r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, r3_clip_vertex *vertices)
{
    transform_mesh(ctx, mesh, model, vertices);
    light_mesh(ctx, mesh, model, vertices, 0, ctx->height);
}

void r3_draw_prepared_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_clip_vertex *vertices)
{
    raster_mesh(ctx, mesh, vertices, NULL);
}

static int same_position(r3_vec3 a, r3_vec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

void r3_mesh_build_adjacency(r3_mesh *mesh, int32_t *adjacency)
{
    const uint16_t *idx = mesh->indices;
    const r3_vertex *v = mesh->vertices;
    for (int t = 0; t < mesh->triangle_count; t++)
        for (int e = 0; e < 3; e++) {
            r3_vec3 a = v[idx[t * 3 + e]].position, b = v[idx[t * 3 + (e + 1) % 3]].position;
            adjacency[t * 3 + e] = -1;
            for (int o = 0; o < mesh->triangle_count && adjacency[t * 3 + e] < 0; o++) {
                if (o == t) continue;
                for (int f = 0; f < 3; f++)
                    if (same_position(v[idx[o * 3 + f]].position, b) && same_position(v[idx[o * 3 + (f + 1) % 3]].position, a)) {
                        adjacency[t * 3 + e] = o;
                        break;
                    }
            }
        }
    mesh->adjacency = adjacency;
}

static int triangle_faces_light(const r3_mesh *mesh, int triangle, r3_vec3 local_light, int is_point)
{
    const uint16_t *idx = &mesh->indices[triangle * 3];
    r3_vec3 a = mesh->vertices[idx[0]].position;
    r3_vec3 normal = cross(sub(mesh->vertices[idx[1]].position, a), sub(mesh->vertices[idx[2]].position, a));
    return is_point ? dot(normal, sub(local_light, a)) > 0.0f : dot(normal, local_light) < 0.0f;
}

void r3_draw_shadow_volume(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, const r3_light *light, float extrusion)
{
    if (!ctx->stencil || !mesh->adjacency || mesh->vertex_count * 2 > ctx->scratch_capacity) return;
    int is_point = light->type == R3_LIGHT_POINT;
    r3_mat4 inverse = r3_mat4_inverse_affine(model);
    r3_vec3 local_light = is_point ? transform_point(&inverse, light->position) : transform_direction(&inverse, light->direction);
    r3_vec3 direction = r3_vec3_normalize(light->direction);
    r3_clip_vertex *scratch = ctx->scratch;

    for (int i = 0; i < mesh->vertex_count; i++) {
        r3_vec3 world = transform_point(model, mesh->vertices[i].position);
        r3_vec3 away = is_point ? r3_vec3_normalize(sub(world, light->position)) : direction;
        to_clip(ctx, world, &scratch[i * 2]);
        to_clip(ctx, add(world, scale(away, extrusion)), &scratch[i * 2 + 1]);
    }

    raster_state rs = { &white_texture, &black_texture, 1, 1, R3_BLEND_OPAQUE, 0, 256, NULL, 0, 0, { { 0 } }, { 0 },
                        0, 0, 0.0f, 0.0f };
    for (int t = 0; t < mesh->triangle_count; t++) {
        if (!triangle_faces_light(mesh, t, local_light, is_point)) continue;
        const uint16_t *idx = &mesh->indices[t * 3];
        draw_triangle(ctx, &scratch[idx[0] * 2], &scratch[idx[1] * 2], &scratch[idx[2] * 2], &rs);
        draw_triangle(ctx, &scratch[idx[0] * 2 + 1], &scratch[idx[2] * 2 + 1], &scratch[idx[1] * 2 + 1], &rs);
        for (int e = 0; e < 3; e++) {
            int neighbor = mesh->adjacency[t * 3 + e];
            if (neighbor >= 0 && triangle_faces_light(mesh, neighbor, local_light, is_point)) continue;
            int edge_start = idx[e] * 2, edge_end = idx[(e + 1) % 3] * 2;
            draw_triangle(ctx, &scratch[edge_end], &scratch[edge_start], &scratch[edge_start + 1], &rs);
            draw_triangle(ctx, &scratch[edge_end], &scratch[edge_start + 1], &scratch[edge_end + 1], &rs);
        }
    }
}

void r3_apply_shadows(r3_context *ctx)
{
    size_t first = (size_t)ctx->band_begin * (size_t)ctx->width;
    size_t count = (size_t)(ctx->band_end - ctx->band_begin) * (size_t)ctx->width;
    int k = ctx->shadow_brightness;
    uint16_t *color = ctx->color + first;
    uint8_t *stencil = ctx->stencil + first;
    for (size_t i = 0; i < count; i++) {
        if (!stencil[i]) continue;
        uint16_t c = color[i];
        color[i] = (uint16_t)(((((c >> 11) * k) >> 8) << 11) | (((((c >> 5) & 63) * k) >> 8) << 5) | (((c & 31) * k) >> 8));
        stencil[i] = 0;
    }
}

void r3_draw_sprites(r3_context *ctx, const r3_sprite *sprites, int count, const r3_texture *texture, r3_blend blend,
                     uint8_t alpha_cut)
{
    const r3_texture *t = texture ? texture : &white_texture;
    const int levels = usable_levels(t->width_bits, t->height_bits, t->mip_levels);
    int fogged = 0;
    uint32_t fog_target = 0;
    float fog_scale = 0.0f, fog_offset = 0.0f;
    fog_setup(ctx, blend, &fogged, &fog_target, &fog_scale, &fog_offset);
    uint32_t offsets[R3_MAX_MIP_LEVELS + 1];
    level_offsets(offsets, t->width_bits, t->height_bits, levels);
    for (int s = 0; s < count; s++) {
        const r3_sprite *sprite = &sprites[s];
        if (blend != R3_BLEND_OPAQUE && sprite->a == 0) continue;
        r3_vec3 view = transform_point(&ctx->view, sprite->position);
        float w = -view.z;
        if (!(w >= ctx->near_plane)) continue; /* behind the camera, or NaN */
        float inv_w = 1.0f / w;
        float center_x = ctx->half_width + view.x * ctx->projection_x * inv_w * ctx->half_width;
        float center_y = ctx->half_height - view.y * ctx->projection_y * inv_w * ctx->half_height;
        float half = 0.5f * sprite->size * ctx->projection_y * inv_w * ctx->half_height;
        /* an infinite size or centre would turn the texture step into inf * 0 = NaN */
        if (!(half > 0.0f) || !isfinite(half) || !isfinite(center_x) || !isfinite(center_y)) continue;
        float left = center_x - half, right = center_x + half, top = center_y - half, bottom = center_y + half;
        if (!(right > 0.0f && bottom > 0.0f && left < (float)ctx->width && top < (float)ctx->height)) continue;
        /* clamp in float first: a huge sprite must not overflow the int conversion */
        int x_begin = (int)ceilf((left < 0.0f ? 0.0f : left) - 0.5f);
        int x_end = (int)ceilf((right > (float)ctx->width ? (float)ctx->width : right) - 0.5f);
        int y_begin = (int)ceilf((top < 0.0f ? 0.0f : top) - 0.5f);
        int y_end = (int)ceilf((bottom > (float)ctx->height ? (float)ctx->height : bottom) - 0.5f);
        x_begin = clamp_int(x_begin, 0, ctx->width); x_end = clamp_int(x_end, 0, ctx->width);
        y_begin = clamp_int(y_begin, 0, ctx->height); y_end = clamp_int(y_end, 0, ctx->height);
        if (x_begin >= x_end || y_begin >= y_end) continue;

        uint16_t z = (uint16_t)((uint32_t)(inv_w * ctx->depth_scale) >> DEPTH_SHIFT);
        const uint32_t phase = ctx->blend_phase++; /* before the band: every band must count the same sprites */
        if (y_begin < ctx->band_begin) y_begin = ctx->band_begin;
        if (y_end > ctx->band_end) y_end = ctx->band_end;
        if (y_begin >= y_end) continue;
        /* one mip level for the whole sprite: it faces the camera, so texels per pixel are the same everywhere */
        float base_texels_x = (float)(1 << t->width_bits) / (2.0f * half);
        float base_texels_y = (float)(1 << t->height_bits) / (2.0f * half);
        int level = levels ? clamp_int(mip_lod(base_texels_x > base_texels_y ? base_texels_x * base_texels_x
                                                                              : base_texels_y * base_texels_y),
                                       0, levels)
                           : 0;
        const uint32_t width_bits = (uint32_t)level_bits(t->width_bits, level);
        const int texture_width = 1 << width_bits, texture_height = 1 << level_bits(t->height_bits, level);
        const uint16_t *texels = t->texels + offsets[level];
        const uint8_t *alpha = t->alpha ? t->alpha + offsets[level] : NULL;
        float texels_x = (float)texture_width / (2.0f * half), texels_y = (float)texture_height / (2.0f * half);
        if (texels_x > (float)texture_width) texels_x = (float)texture_width; /* smaller than a pixel */
        if (texels_y > (float)texture_height) texels_y = (float)texture_height;
        int32_t u_step = (int32_t)(texels_x * FIXED_ONE);
        int32_t u_start = (int32_t)(((float)x_begin + 0.5f - left) * texels_x * FIXED_ONE);
        int tint_r = unit_256(sprite->r), tint_g = unit_256(sprite->g), tint_b = unit_256(sprite->b);
        const int fog = fogged ? (int)(fog_amount(w, fog_scale, fog_offset) >> 16) : 0; /* the same all over */
        int opacity = unit_256(sprite->a);

        for (int y = y_begin; y < y_end; y++) {
            int row = (int)(((float)y + 0.5f - top) * texels_y);
            row = clamp_int(row, 0, texture_height - 1);
            uint16_t *color = ctx->color + y * ctx->width + x_begin;
            uint16_t *depth = ctx->depth + y * ctx->width + x_begin;
            const uint8_t *dither_row = dither[(y + (int)(phase >> 2)) & 3];
            int32_t u = u_start;
            for (int x = x_begin; x < x_end; x++, u += u_step, color++, depth++) {
                if (z <= *depth) continue;
                int column = clamp_int(u >> 16, 0, texture_width - 1);
                uint32_t index = (uint32_t)row << width_bits | (uint32_t)column;
                int coverage = alpha ? alpha[index] : 255;
                if (coverage < alpha_cut) continue;
                uint16_t texel = texels[index];
                uint16_t tinted = (uint16_t)(((((texel >> 11) * tint_r) >> 8) << 11) |
                                             (((((texel >> 5) & 63) * tint_g) >> 8) << 5) |
                                             (((texel & 31) * tint_b) >> 8));
                if (fog) tinted = fog_pixel(tinted, fog, fog_target, dither_row[(x + (int)phase) & 3]);
                if (blend == R3_BLEND_OPAQUE) {
                    *depth = z;
                    *color = tinted;
                } else {
                    *color = blend_pixel(tinted, *color, (unit_256(coverage) * opacity) >> 8, blend,
                                         dither_row[(x + (int)phase) & 3]);
                }
            }
        }
    }
}

void r3_mesh_build_tangents(const r3_mesh *mesh, float *tangents)
{
    /* accumulate dP/du and dP/dv over the triangles around each vertex (area weighted), then make the tangent
       perpendicular to the normal and record which way the bitangent runs */
    memset(tangents, 0, (size_t)mesh->vertex_count * 4 * sizeof *tangents);
    for (int t = 0; t < mesh->triangle_count; t++) {
        const uint16_t *idx = &mesh->indices[t * 3];
        const r3_vertex *a = &mesh->vertices[idx[0]], *b = &mesh->vertices[idx[1]], *c = &mesh->vertices[idx[2]];
        r3_vec3 e1 = sub(b->position, a->position), e2 = sub(c->position, a->position);
        float du1 = b->u - a->u, dv1 = b->v - a->v, du2 = c->u - a->u, dv2 = c->v - a->v;
        float det = du1 * dv2 - du2 * dv1;
        if (det == 0.0f || !isfinite(det)) continue;
        float k = 1.0f / det;
        r3_vec3 along_u = scale(sub(scale(e1, dv2), scale(e2, dv1)), k);
        r3_vec3 along_v = scale(sub(scale(e2, du1), scale(e1, du2)), k);
        float area = sqrtf(dot(cross(e1, e2), cross(e1, e2)));
        along_u = scale(r3_vec3_normalize(along_u), area);
        along_v = scale(r3_vec3_normalize(along_v), area);
        for (int corner = 0; corner < 3; corner++) {
            float *out = tangents + (size_t)idx[corner] * 4;
            out[0] += along_u.x; out[1] += along_u.y; out[2] += along_u.z;
            /* w collects the bitangent's agreement with "towards the top of the image" (= -dP/dv) */
            r3_vec3 n = mesh->vertices[idx[corner]].normal;
            out[3] += dot(cross(n, r3_vec3_normalize(along_u)), scale(along_v, -1.0f));
        }
    }
    for (int i = 0; i < mesh->vertex_count; i++) {
        float *out = tangents + (size_t)i * 4;
        r3_vec3 n = r3_vec3_normalize(mesh->vertices[i].normal);
        r3_vec3 t = r3_vec3_make(out[0], out[1], out[2]);
        t = sub(t, scale(n, dot(n, t)));
        if (dot(t, t) < 1e-12f) { /* no usable texture coordinates: any direction along the surface */
            t = fabsf(n.x) < 0.9f ? r3_vec3_make(1.0f, 0.0f, 0.0f) : r3_vec3_make(0.0f, 1.0f, 0.0f);
            t = sub(t, scale(n, dot(n, t)));
        }
        t = r3_vec3_normalize(t);
        out[0] = t.x; out[1] = t.y; out[2] = t.z;
        out[3] = out[3] < 0.0f ? -1.0f : 1.0f;
    }
}

static int8_t to_signed_byte(float value)
{
    float scaled = value * 127.0f;
    return (int8_t)(scaled >= 127.0f ? 127 : scaled <= -127.0f ? -127 : (int)(scaled + (scaled >= 0.0f ? 0.5f : -0.5f)));
}

static void store_normal(int8_t *out, float x, float y, float z)
{
    float length = sqrtf(x * x + y * y + z * z);
    if (!(length > 0.0f)) { x = 0.0f; y = 0.0f; z = 1.0f; length = 1.0f; }
    out[0] = to_signed_byte(x / length);
    out[1] = to_signed_byte(y / length);
    out[2] = to_signed_byte(z / length);
}

void r3_normal_map_from_rgb(r3_normal_map *map, int8_t *xyz, const uint8_t *rgb, int width_bits, int height_bits,
                            int green_down)
{
    int count = 1 << (width_bits + height_bits);
    for (int i = 0; i < count; i++) {
        float x = rgb[i * 3] / 127.5f - 1.0f, y = rgb[i * 3 + 1] / 127.5f - 1.0f, z = rgb[i * 3 + 2] / 127.5f - 1.0f;
        store_normal(xyz + i * 3, x, green_down ? -y : y, z);
    }
    map->xyz = xyz;
    map->width_bits = (uint8_t)width_bits;
    map->height_bits = (uint8_t)height_bits;
    map->mip_levels = 0;
}

void r3_normal_map_from_height(r3_normal_map *map, int8_t *xyz, const uint8_t *height, int width_bits,
                               int height_bits, float strength)
{
    int width = 1 << width_bits, rows = 1 << height_bits;
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < width; x++) {
            int left = height[y * width + ((x - 1) & (width - 1))], right = height[y * width + ((x + 1) & (width - 1))];
            int above = height[((y - 1) & (rows - 1)) * width + x], below = height[((y + 1) & (rows - 1)) * width + x];
            float slope_x = (float)(right - left) / (2.0f * 255.0f) * strength;   /* rise towards +u */
            float slope_up = (float)(above - below) / (2.0f * 255.0f) * strength; /* rise towards the top */
            store_normal(xyz + (y * width + x) * 3, -slope_x, -slope_up, 1.0f);
        }
    map->xyz = xyz;
    map->width_bits = (uint8_t)width_bits;
    map->height_bits = (uint8_t)height_bits;
    map->mip_levels = 0;
}

int r3_mip_chain_size(int width_bits, int height_bits)
{
    int levels = width_bits > height_bits ? width_bits : height_bits, total = 0;
    for (int k = 0; k <= levels; k++) total += 1 << (level_bits(width_bits, k) + level_bits(height_bits, k));
    return total;
}

/* The 2 x 2 block of the level above that a texel of the next level covers (1 x 2 or 2 x 1 once a side is at 1). */
static void source_block(int x, int y, int source_width_bits, int width_bits, int source_height_bits, int height_bits,
                         uint32_t index[4])
{
    int x0 = source_width_bits > width_bits ? x * 2 : x, x1 = source_width_bits > width_bits ? x * 2 + 1 : x;
    int y0 = source_height_bits > height_bits ? y * 2 : y, y1 = source_height_bits > height_bits ? y * 2 + 1 : y;
    index[0] = (uint32_t)y0 << source_width_bits | (uint32_t)x0;
    index[1] = (uint32_t)y0 << source_width_bits | (uint32_t)x1;
    index[2] = (uint32_t)y1 << source_width_bits | (uint32_t)x0;
    index[3] = (uint32_t)y1 << source_width_bits | (uint32_t)x1;
}

/* how many alpha values reach the cut */
static int passing(const uint8_t *alpha, int count, int cut)
{
    int n = 0;
    for (int i = 0; i < count; i++) n += alpha[i] >= cut;
    return n;
}

/* Rescales a level's alpha so that as near to wanted of its count values as can be reach the cut
   (coverage-preserving mipmaps): finds the threshold t with that many values at or above it and maps t to the cut.
   Equal values pass or fail together, so a grate finer than a texel is all solid or all gone: whichever is nearer. */
static void keep_coverage(uint8_t *alpha, int count, int cut, int wanted)
{
    int histogram[256] = { 0 };
    for (int i = 0; i < count; i++) histogram[alpha[i]]++;
    int threshold = 256, at_or_above = 0; /* at_or_above values are >= threshold */
    while (threshold > 1) {
        int more = at_or_above + histogram[threshold - 1];
        if (more >= wanted) {
            if (more - wanted <= wanted - at_or_above) threshold--; /* a tie keeps the texels */
            break;
        }
        at_or_above = more;
        threshold--;
    }
    if (threshold == cut) return;
    for (int i = 0; i < count; i++) {
        int scaled = alpha[i] * cut / threshold; /* threshold -> cut exactly, anything below it stays below */
        alpha[i] = (uint8_t)(scaled > 255 ? 255 : scaled);
    }
}

void r3_texture_build_mips(r3_texture *texture, uint16_t *texels, uint8_t *alpha, int width_bits, int height_bits,
                           uint8_t alpha_cut)
{
    int levels = usable_levels(width_bits, height_bits, R3_MAX_MIP_LEVELS);
    int base_count = 1 << (width_bits + height_bits);
    float base_coverage = alpha && alpha_cut ? (float)passing(alpha, base_count, alpha_cut) / (float)base_count : 0.0f;
    uint32_t source = 0, target = (uint32_t)base_count;
    for (int k = 1; k <= levels; k++) {
        int source_wb = level_bits(width_bits, k - 1), source_hb = level_bits(height_bits, k - 1);
        int wb = level_bits(width_bits, k), hb = level_bits(height_bits, k);
        for (int y = 0; y < 1 << hb; y++)
            for (int x = 0; x < 1 << wb; x++) {
                uint32_t index[4];
                source_block(x, y, source_wb, wb, source_hb, hb, index);
                int r = 0, g = 0, b = 0, weight = 0, plain_r = 0, plain_g = 0, plain_b = 0;
                for (int i = 0; i < 4; i++) {
                    uint16_t c = texels[source + index[i]];
                    int a = alpha ? alpha[source + index[i]] : 255;
                    int cr = c >> 11, cg = (c >> 5) & 63, cb = c & 31;
                    r += cr * a; g += cg * a; b += cb * a; weight += a;
                    plain_r += cr; plain_g += cg; plain_b += cb;
                }
                int coverage = weight;
                /* all four see-through: their plain average, so blending still has a sensible colour */
                if (weight == 0) { r = plain_r; g = plain_g; b = plain_b; weight = 4; }
                uint32_t out = target + ((uint32_t)y << wb | (uint32_t)x);
                texels[out] = (uint16_t)(((r + weight / 2) / weight) << 11 | ((g + weight / 2) / weight) << 5 |
                                         ((b + weight / 2) / weight));
                if (alpha) alpha[out] = (uint8_t)((coverage + 2) / 4);
            }
        int count = 1 << (wb + hb);
        if (alpha && alpha_cut) keep_coverage(alpha + target, count, alpha_cut, (int)(base_coverage * (float)count + 0.5f));
        source = target;
        target += (uint32_t)count;
    }
    texture->texels = texels;
    texture->alpha = alpha;
    texture->width_bits = (uint8_t)width_bits;
    texture->height_bits = (uint8_t)height_bits;
    texture->mip_levels = (uint8_t)levels;
}

void r3_normal_map_build_mips(r3_normal_map *map, int8_t *xyz)
{
    int width_bits = map->width_bits, height_bits = map->height_bits;
    int levels = usable_levels(width_bits, height_bits, R3_MAX_MIP_LEVELS);
    uint32_t source = 0, target = 1u << (width_bits + height_bits);
    for (int k = 1; k <= levels; k++) {
        int source_wb = level_bits(width_bits, k - 1), source_hb = level_bits(height_bits, k - 1);
        int wb = level_bits(width_bits, k), hb = level_bits(height_bits, k);
        for (int y = 0; y < 1 << hb; y++)
            for (int x = 0; x < 1 << wb; x++) {
                uint32_t index[4];
                source_block(x, y, source_wb, wb, source_hb, hb, index);
                float sum[3] = { 0.0f, 0.0f, 0.0f };
                for (int i = 0; i < 4; i++)
                    for (int c = 0; c < 3; c++) sum[c] += xyz[3 * (size_t)(source + index[i]) + c];
                store_normal(xyz + 3 * (size_t)(target + ((uint32_t)y << wb | (uint32_t)x)), sum[0], sum[1], sum[2]);
            }
        source = target;
        target += 1u << (wb + hb);
    }
    map->xyz = xyz;
    map->mip_levels = (uint8_t)levels;
}

void r3_fill_rect(r3_context *ctx, int x, int y, int width, int height, uint16_t color, uint8_t alpha)
{
    if (!alpha || width <= 0 || height <= 0) return;
    /* clip in 64 bits: x + width must not overflow for rectangles far off screen */
    int64_t x0 = x, y0 = y, x1 = (int64_t)x + width, y1 = (int64_t)y + height;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > ctx->width) x1 = ctx->width;
    if (y1 > ctx->height) y1 = ctx->height;
    if (x0 >= x1 || y0 >= y1) return;
    const uint32_t phase = ctx->blend_phase++; /* before the band, as for sprites */
    if (y0 < ctx->band_begin) y0 = ctx->band_begin;
    if (y1 > ctx->band_end) y1 = ctx->band_end;
    const int a = unit_256(alpha);
    for (int64_t row = y0; row < y1; row++) {
        uint16_t *pixel = ctx->color + row * ctx->width + x0;
        if (alpha == 255) {
            for (int64_t column = x0; column < x1; column++) *pixel++ = color;
            continue;
        }
        const uint8_t *dither_row = dither[(row + (phase >> 2)) & 3];
        for (int64_t column = x0; column < x1; column++, pixel++)
            *pixel = blend_pixel(color, *pixel, a, R3_BLEND_ALPHA, dither_row[(column + phase) & 3]);
    }
}
