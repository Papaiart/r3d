#include "r3d.h"
#include <math.h>
#include <string.h>

enum { ATTR_INV_W, ATTR_U, ATTR_V, ATTR_LIGHTMAP_U, ATTR_LIGHTMAP_V, ATTR_R, ATTR_G, ATTR_B, ATTR_COUNT };
enum { PLANE_NEAR, PLANE_RIGHT, PLANE_LEFT, PLANE_TOP, PLANE_BOTTOM, PLANE_COUNT };

#define MAX_POLYGON_VERTICES (3 + PLANE_COUNT)
#define FIXED_ONE 65536.0f
#define DEPTH_SHIFT 14

typedef struct { float x, y, attr[ATTR_COUNT]; } screen_vertex;

typedef struct {
    const r3_texture *texture, *lightmap;
    int attribute_count;
    int stencil_mode;
    r3_blend blend;
    int alpha_cut;
    int opacity; /* 0..256 */
} raster_state;

static const uint16_t white_texel = 0xFFFF, black_texel = 0x0000;
static const r3_texture white_texture = { &white_texel, 0, 0, NULL };
static const r3_texture black_texture = { &black_texel, 0, 0, NULL };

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

void r3_clear(r3_context *ctx, uint16_t clear_color)
{
    int count = ctx->width * ctx->height;
    for (int i = 0; i < count; i++) ctx->color[i] = clear_color;
    memset(ctx->depth, 0, (size_t)count * sizeof *ctx->depth);
    if (ctx->stencil) memset(ctx->stencil, 0, (size_t)count);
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

static void project(const r3_context *ctx, const r3_clip_vertex *c, screen_vertex *s, int attribute_count)
{
    float inv_w = 1.0f / c->w;
    s->x = ctx->half_width + c->x * inv_w * ctx->half_width;
    s->y = ctx->half_height - c->y * inv_w * ctx->half_height;
    s->attr[ATTR_INV_W] = inv_w;
    if (attribute_count == 1) return;
    s->attr[ATTR_U] = c->u * inv_w;
    s->attr[ATTR_V] = c->v * inv_w;
    s->attr[ATTR_LIGHTMAP_U] = c->lightmap_u * inv_w;
    s->attr[ATTR_LIGHTMAP_V] = c->lightmap_v * inv_w;
    s->attr[ATTR_R] = c->r;
    s->attr[ATTR_G] = c->g;
    s->attr[ATTR_B] = c->b;
}

static int clamp_int(int value, int low, int high) { return value < low ? low : value > high ? high : value; }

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

static void shaded_span(r3_context *ctx, int y, int x_begin, int x_end,
                        const float *base, const float *dx, const float *dy, const raster_state *rs)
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

    const uint16_t *texels = rs->texture->texels, *lumels = rs->lightmap->texels;
    uint32_t texture_width_bits = rs->texture->width_bits, lightmap_width_bits = rs->lightmap->width_bits;
    uint32_t texture_u_mask = (1u << texture_width_bits) - 1, texture_v_mask = (1u << rs->texture->height_bits) - 1;
    uint32_t lightmap_u_mask = (1u << lightmap_width_bits) - 1, lightmap_v_mask = (1u << rs->lightmap->height_bits) - 1;

    int offset = y * ctx->width + x_begin;
    uint16_t *color = ctx->color + offset;
    uint16_t *depth = ctx->depth + offset;

    const uint8_t *alpha = rs->texture->alpha;
    const r3_blend blend = rs->blend;
    const int alpha_cut = rs->alpha_cut, opacity = rs->opacity;
    const int plain = blend == R3_BLEND_OPAQUE && (alpha_cut == 0 || !alpha);
    const uint32_t phase = ctx->blend_phase;
    const uint8_t *dither_row = dither[(y + (int)(phase >> 2)) & 3];
    const int dither_x = x_begin + (int)phase;
    const uint16_t *span_start = color;

    float w = 1.0f / inv_w;
    int32_t u = (int32_t)(u_over_w * w * FIXED_ONE), v = (int32_t)(v_over_w * w * FIXED_ONE);
    int32_t lu = (int32_t)(lu_over_w * w * FIXED_ONE), lv = (int32_t)(lv_over_w * w * FIXED_ONE);

    int remaining = x_end - x_begin;
    while (remaining > 0) {
        int n = remaining < R3_SPAN_LENGTH ? remaining : R3_SPAN_LENGTH;
        inv_w += dx[ATTR_INV_W] * n;
        u_over_w += dx[ATTR_U] * n;
        v_over_w += dx[ATTR_V] * n;
        lu_over_w += dx[ATTR_LIGHTMAP_U] * n;
        lv_over_w += dx[ATTR_LIGHTMAP_V] * n;
        w = 1.0f / (inv_w > 1e-6f ? inv_w : 1e-6f);
        int32_t u_next = (int32_t)(u_over_w * w * FIXED_ONE), v_next = (int32_t)(v_over_w * w * FIXED_ONE);
        int32_t lu_next = (int32_t)(lu_over_w * w * FIXED_ONE), lv_next = (int32_t)(lv_over_w * w * FIXED_ONE);
        int32_t u_step, v_step, lu_step, lv_step;
        if (n == R3_SPAN_LENGTH) {
            u_step = (u_next - u) / R3_SPAN_LENGTH; v_step = (v_next - v) / R3_SPAN_LENGTH;
            lu_step = (lu_next - lu) / R3_SPAN_LENGTH; lv_step = (lv_next - lv) / R3_SPAN_LENGTH;
        } else {
            u_step = (u_next - u) / n; v_step = (v_next - v) / n;
            lu_step = (lu_next - lu) / n; lv_step = (lv_next - lv) / n;
        }
#define TEXEL_INDEX ((((uint32_t)v >> 16) & texture_v_mask) << texture_width_bits | (((uint32_t)u >> 16) & texture_u_mask))
#define LIT(texel)                                                                                                   \
    do {                                                                                                             \
        uint16_t lumel = lumels[((((uint32_t)lv >> 16) & lightmap_v_mask) << lightmap_width_bits) |                  \
                                (((uint32_t)lu >> 16) & lightmap_u_mask)];                                           \
        int light_r = ((lumel >> 8) & 0xF8) + (r >> 16);                                                             \
        int light_g = ((lumel >> 3) & 0xFC) + (g >> 16);                                                             \
        int light_b = ((lumel << 3) & 0xF8) + (b >> 16);                                                             \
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
                    LIT(texel);
                    *color = lit;
                }
                u += u_step; v += v_step; lu += lu_step; lv += lv_step;
                r += r_step; g += g_step; b += b_step;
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
                        LIT(texel);
                        if (blend == R3_BLEND_OPAQUE) {
                            *depth = z;
                            *color = lit;
                        } else {
                            *color = blend_pixel(lit, *color, (unit_256(coverage) * opacity) >> 8, blend,
                                                 dither_row[(dither_x + (int)(color - span_start)) & 3]);
                        }
                    }
                }
                u += u_step; v += v_step; lu += lu_step; lv += lv_step;
                r += r_step; g += g_step; b += b_step;
                depth_value += (uint32_t)depth_step;
                color++; depth++;
            }
        }
#undef LIT
#undef TEXEL_INDEX
        u = u_next; v = v_next; lu = lu_next; lv = lv_next;
        remaining -= n;
    }
}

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

    int y_begin = clamp_int((int)ceilf(top->y - 0.5f), 0, ctx->height);
    int y_end = clamp_int((int)ceilf(bottom->y - 0.5f), 0, ctx->height);
    if (y_begin >= y_end) return;

    float long_slope = (bottom->x - top->x) / (bottom->y - top->y);
    float upper_slope = mid->y > top->y ? (mid->x - top->x) / (mid->y - top->y) : 0.0f;
    float lower_slope = bottom->y > mid->y ? (bottom->x - mid->x) / (bottom->y - mid->y) : 0.0f;

    for (int y = y_begin; y < y_end; y++) {
        float yc = y + 0.5f;
        float long_x = top->x + long_slope * (yc - top->y);
        float short_x = yc < mid->y ? top->x + upper_slope * (yc - top->y) : mid->x + lower_slope * (yc - mid->y);
        float left = long_x < short_x ? long_x : short_x;
        float right = long_x < short_x ? short_x : long_x;
        int x_begin = clamp_int((int)ceilf(left - 0.5f), 0, ctx->width);
        int x_end = clamp_int((int)ceilf(right - 0.5f), 0, ctx->width);
        if (x_begin >= x_end) continue;
        if (rs->stencil_mode) stencil_span(ctx, y, x_begin, x_end, base, dx, dy, stencil_delta);
        else shaded_span(ctx, y, x_begin, x_end, base, dx, dy, rs);
    }
}

static void draw_triangle(r3_context *ctx, const r3_clip_vertex *a, const r3_clip_vertex *b, const r3_clip_vertex *c,
                          const raster_state *rs)
{
    if (a->outcode & b->outcode & c->outcode) return;
    r3_clip_vertex buffers[2][MAX_POLYGON_VERTICES];
    r3_clip_vertex *polygon = buffers[0];
    polygon[0] = *a; polygon[1] = *b; polygon[2] = *c;
    int count = 3;
    uint8_t crossed = a->outcode | b->outcode | c->outcode;
    for (int plane = 0; plane < PLANE_COUNT && count >= 3; plane++) {
        if (!(crossed & (1 << plane))) continue;
        r3_clip_vertex *target = polygon == buffers[0] ? buffers[1] : buffers[0];
        count = clip_polygon(ctx, polygon, count, target, plane);
        polygon = target;
    }
    if (count < 3) return;

    screen_vertex screen[MAX_POLYGON_VERTICES];
    float area = 0.0f;
    for (int i = 0; i < count; i++) project(ctx, &polygon[i], &screen[i], rs->attribute_count);
    for (int i = 0; i < count; i++) {
        int j = (i + 1) % count;
        area += screen[i].x * screen[j].y - screen[j].x * screen[i].y;
    }

    int stencil_delta = 0;
    if (rs->stencil_mode) {
        if (area == 0.0f) return;
        stencil_delta = area > 0.0f ? 1 : -1;
    } else if (area >= 0.0f) {
        return;
    }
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

void r3_draw_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model)
{
    if (mesh->vertex_count > ctx->scratch_capacity) return;
    raster_state rs = {
        mesh->texture ? mesh->texture : &white_texture,
        mesh->lightmap ? mesh->lightmap : &black_texture,
        ATTR_COUNT, 0,
        mesh->blend, mesh->alpha_cut, 256 - unit_256(mesh->transparency)
    };
    if (mesh->blend != R3_BLEND_OPAQUE) {
        if (rs.opacity == 0) return;
        ctx->blend_phase++;
    }
    float texture_width = (float)(1 << rs.texture->width_bits), texture_height = (float)(1 << rs.texture->height_bits);
    float lightmap_width = (float)(1 << rs.lightmap->width_bits), lightmap_height = (float)(1 << rs.lightmap->height_bits);

    for (int i = 0; i < mesh->vertex_count; i++) {
        const r3_vertex *source = &mesh->vertices[i];
        r3_clip_vertex *target = &ctx->scratch[i];
        r3_vec3 world = transform_point(model, source->position);
        r3_vec3 normal = r3_vec3_normalize(transform_direction(model, source->normal));
        to_clip(ctx, world, target);
        target->u = source->u * texture_width;
        target->v = source->v * texture_height;
        target->lightmap_u = source->lightmap_u * lightmap_width;
        target->lightmap_v = source->lightmap_v * lightmap_height;
        light_vertex(ctx, world, normal, target);
    }
    const uint16_t *indices = mesh->indices;
    for (int t = 0; t < mesh->triangle_count; t++, indices += 3)
        draw_triangle(ctx, &ctx->scratch[indices[0]], &ctx->scratch[indices[1]], &ctx->scratch[indices[2]], &rs);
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

    raster_state rs = { &white_texture, &black_texture, 1, 1, R3_BLEND_OPAQUE, 0, 256 };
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
    int count = ctx->width * ctx->height, k = ctx->shadow_brightness;
    uint16_t *color = ctx->color;
    uint8_t *stencil = ctx->stencil;
    for (int i = 0; i < count; i++) {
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
    const uint16_t *texels = t->texels;
    const uint8_t *alpha = t->alpha;
    const uint32_t width_bits = t->width_bits;
    const int texture_width = 1 << t->width_bits, texture_height = 1 << t->height_bits;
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
        const uint32_t phase = ctx->blend_phase++;
        float texels_x = (float)texture_width / (2.0f * half), texels_y = (float)texture_height / (2.0f * half);
        if (texels_x > (float)texture_width) texels_x = (float)texture_width; /* smaller than a pixel */
        if (texels_y > (float)texture_height) texels_y = (float)texture_height;
        int32_t u_step = (int32_t)(texels_x * FIXED_ONE);
        int32_t u_start = (int32_t)(((float)x_begin + 0.5f - left) * texels_x * FIXED_ONE);
        int tint_r = unit_256(sprite->r), tint_g = unit_256(sprite->g), tint_b = unit_256(sprite->b);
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
