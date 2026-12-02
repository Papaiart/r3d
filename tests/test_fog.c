/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for distance fog: off by default, none before the start, all fog past the end, the line between them,
 * how each blend mode and the sprites take it, and the per-span interpolation on a slanted wall.
 *
 *   test_fog <output folder>
 *
 * The expected colours are worked out by hand from the fog rule; the output folder receives a fogged floor
 * (fog.bmp) for eyeballing.
 */
#include "r3d.h"
#include "test_util.h"

#define PI 3.14159265358979f
#define W 64

static uint16_t color[W * W], depth[W * W];
static uint8_t stencil[W * W];
static r3_clip_vertex scratch[64];
static r3_context ctx;

static int R(uint16_t c) { return c >> 11; }
static int G(uint16_t c) { return (c >> 5) & 63; }
static int B(uint16_t c) { return c & 31; }
static uint16_t pixel(int x, int y) { return color[y * W + x]; }
static int about(int value, int expected) { return value >= expected - 1 && value <= expected + 1; }

/* a lit white texel: (30, 62, 30) under full ambient light */
static const int LIT_R = 30, LIT_G = 62, LIT_B = 30;
static const uint16_t FOG = 0x001F; /* blue (0, 0, 31) */

/* one channel moved amount / 256 of the way to the fog, as the renderer rounds it */
static int fogged(int channel, int fog, int amount) { return channel + (((fog - channel) * amount + 128) >> 8); }

/* Camera at the origin looking down -Z with a 90 degree field: a square of half size h at z = -h fills the view. */
static void reset(uint16_t clear)
{
    r3_init(&ctx, W, W, color, depth, stencil, scratch, 64);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&ctx, &view, PI / 2.0f, 0.1f);
    ctx.ambient = r3_vec3_make(1.0f, 1.0f, 1.0f);
    r3_clear(&ctx, clear);
}

static uint16_t white_texels[4 + 1] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
static uint8_t half_alpha[4 + 1] = { 128, 128, 128, 128, 128 };

static void draw_corners(const r3_vec3 *corners, const r3_texture *texture, r3_blend blend)
{
    static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    static const float uv[4][2] = { { 0, 1 }, { 1, 1 }, { 1, 0 }, { 0, 0 } };
    r3_vertex v[4];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 4; i++) {
        v[i].position = corners[i];
        v[i].normal = r3_vec3_make(0, 0, 1);
        v[i].u = uv[i][0];
        v[i].v = uv[i][1];
    }
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    mesh.texture = texture;
    mesh.blend = blend;
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(&ctx, &mesh, &identity);
}

/* a square facing the camera at depth d, filling the view */
static void draw_quad(float d, const r3_texture *texture, r3_blend blend)
{
    r3_vec3 corners[4] = { { -d, -d, -d }, { d, -d, -d }, { d, d, -d }, { -d, d, -d } };
    draw_corners(corners, texture, blend);
}

static void test_off_by_default(void)
{
    r3_texture white = { white_texels, 1, 1, NULL, 0 };
    reset(0x0000);
    CHECK(!(ctx.fog_end > ctx.fog_start), "r3_init leaves fog off");
    draw_quad(50.0f, &white, R3_BLEND_OPAQUE);
    CHECK(R(pixel(32, 32)) == LIT_R && G(pixel(32, 32)) == LIT_G && B(pixel(32, 32)) == LIT_B, "no fog: lit white");
    reset(0x0000);
    r3_set_fog(&ctx, FOG, 10.0f, 10.0f);
    draw_quad(50.0f, &white, R3_BLEND_OPAQUE);
    CHECK(R(pixel(32, 32)) == LIT_R && G(pixel(32, 32)) == LIT_G && B(pixel(32, 32)) == LIT_B, "end == start: off");
}

static void test_opaque(void)
{
    r3_texture white = { white_texels, 1, 1, NULL, 0 }, mipped;
    reset(0x0000);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    draw_quad(1.0f, &white, R3_BLEND_OPAQUE);
    CHECK(R(pixel(32, 32)) == LIT_R && B(pixel(32, 32)) == LIT_B, "before the start: no fog, got %04X", pixel(32, 32));

    reset(0x0000);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    draw_quad(12.0f, &white, R3_BLEND_OPAQUE);
    CHECK(pixel(32, 32) == FOG, "past the end: the fog colour, got %04X", pixel(32, 32));
    CHECK(depth[32 * W + 32] > 0, "a fogged surface still writes depth");

    /* halfway: fog from 0 to 8, depth 4 -> amount 128 */
    reset(0x0000);
    r3_set_fog(&ctx, FOG, 0.0f, 8.0f);
    draw_quad(4.0f, &white, R3_BLEND_OPAQUE);
    uint16_t c = pixel(32, 32);
    CHECK(about(R(c), fogged(LIT_R, 0, 128)) && about(G(c), fogged(LIT_G, 0, 128)) && about(B(c), fogged(LIT_B, 31, 128)),
          "halfway: (%d, %d, %d), got (%d, %d, %d)", fogged(LIT_R, 0, 128), fogged(LIT_G, 0, 128),
          fogged(LIT_B, 31, 128), R(c), G(c), B(c));

    /* the same through the mipmapped span */
    r3_texture_build_mips(&mipped, white_texels, NULL, 1, 1, 0);
    reset(0x0000);
    r3_set_fog(&ctx, FOG, 0.0f, 8.0f);
    draw_quad(4.0f, &mipped, R3_BLEND_OPAQUE);
    CHECK(pixel(32, 32) == c, "mipmapped texture fogs the same, got %04X", pixel(32, 32));
}

static void test_blend_modes(void)
{
    r3_texture glow = { white_texels, 1, 1, NULL, 0 }, glass = { white_texels, 1, 1, half_alpha, 0 };
    const uint16_t background = r3_rgb565(80, 80, 80); /* (10, 20, 10) */

    /* ADD past the end adds nothing: it fades out, not into the fog colour */
    reset(background);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    draw_quad(12.0f, &glow, R3_BLEND_ADD);
    CHECK(pixel(32, 32) == background, "additive past the end leaves the background, got %04X", pixel(32, 32));

    /* ADD halfway adds half of itself */
    reset(background);
    r3_set_fog(&ctx, FOG, 0.0f, 8.0f);
    draw_quad(4.0f, &glow, R3_BLEND_ADD);
    CHECK(about(R(pixel(32, 32)), 10 + fogged(LIT_R, 0, 128)) && about(B(pixel(32, 32)), 10 + fogged(LIT_B, 0, 128)),
          "additive halfway adds half, got (%d, %d, %d)", R(pixel(32, 32)), G(pixel(32, 32)), B(pixel(32, 32)));

    /* ALPHA past the end: the fog colour, blended at the texture's alpha (128 -> 129 / 256) */
    reset(background);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    draw_quad(12.0f, &glass, R3_BLEND_ALPHA);
    uint16_t c = pixel(32, 32);
    CHECK(about(R(c), 10 + ((0 - 10) * 129 >> 8)) && about(B(c), 10 + ((31 - 10) * 129 >> 8)),
          "translucent past the end is fog over the background, got (%d, %d, %d)", R(c), G(c), B(c));
}

static void test_sprites(void)
{
    r3_texture white = { white_texels, 1, 1, NULL, 0 };
    const uint16_t background = r3_rgb565(80, 80, 80);
    r3_sprite sprite = { { 0.0f, 0.0f, -12.0f }, 6.0f, 255, 0, 0, 255 }; /* red, big enough to cover the centre */

    reset(background);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    r3_draw_sprites(&ctx, &sprite, 1, &white, R3_BLEND_OPAQUE, 0);
    CHECK(pixel(32, 32) == FOG, "opaque sprite past the end is fog, got %04X", pixel(32, 32));

    reset(background);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    r3_draw_sprites(&ctx, &sprite, 1, &white, R3_BLEND_ADD, 0);
    CHECK(pixel(32, 32) == background, "additive sprite past the end adds nothing, got %04X", pixel(32, 32));

    sprite.position.z = -1.0f;
    sprite.size = 0.5f;
    reset(background);
    r3_set_fog(&ctx, FOG, 2.0f, 10.0f);
    r3_draw_sprites(&ctx, &sprite, 1, &white, R3_BLEND_OPAQUE, 0);
    CHECK(pixel(32, 32) == 0xF800, "sprite before the start keeps its tint, got %04X", pixel(32, 32));
}

/* A wall from (-2, z = -2) on the left screen edge to (2, z = -10) right of the centre: depth changes along every
   row, so the fog is a curve across the screen that each 16-pixel span follows with a straight line. */
static void test_slanted_wall(void)
{
    r3_texture white = { white_texels, 1, 1, NULL, 0 };
    reset(0x0000);
    r3_set_fog(&ctx, FOG, 0.0f, 12.0f);
    r3_vec3 corners[4] = { { -2, -3, -2 }, { 2, -3, -10 }, { 2, 3, -10 }, { -2, 3, -2 } };
    draw_corners(corners, &white, R3_BLEND_OPAQUE);
    int worst = 0, checked = 0;
    for (int x = 0; x < W; x++) {
        /* the wall point (-2 + 4t, -2 - 8t) seen through this pixel's centre: (sx - 32) / 32 = x / -z */
        float k = ((float)x + 0.5f - 32.0f) / 32.0f, t = (2.0f + 2.0f * k) / (4.0f - 8.0f * k);
        if (t < 0.0f || t > 1.0f) continue;
        float w = 2.0f + 8.0f * t;
        int amount = (int)(w / 12.0f * 256.0f);
        int error = abs(R(pixel(x, 32)) - fogged(LIT_R, 0, amount));
        if (error > worst) worst = error;
        checked++;
    }
    CHECK(checked > 32, "the wall covers more than two spans of the row (%d pixels)", checked);
    CHECK(worst <= 1, "fog follows the depth across the wall to one step, worst %d", worst);
}

static void test_ui_unfogged(void)
{
    reset(0x0000);
    r3_set_fog(&ctx, FOG, 0.0f, 1.0f);
    r3_fill_rect(&ctx, 10, 10, 4, 4, 0xF800, 255);
    CHECK(pixel(11, 11) == 0xF800, "2D drawing is not fogged");
}

static void render_picture(const char *out)
{
    enum { PW = 160, PH = 120 };
    static uint16_t pc[PW * PH], pd[PW * PH];
    static r3_clip_vertex ps[64];
    static uint16_t checker[R3_MIP_TEXELS(6, 6)];
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) checker[y * 64 + x] = ((x >> 3) ^ (y >> 3)) & 1 ? 0xFFFF : 0x8410;
    r3_texture texture;
    r3_texture_build_mips(&texture, checker, NULL, 6, 6, 0);
    const uint16_t haze = r3_rgb565(150, 160, 180);
    r3_context c;
    r3_init(&c, PW, PH, pc, pd, NULL, ps, 64);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&c, &view, 1.0f, 0.1f);
    c.ambient = r3_vec3_make(1.0f, 1.0f, 1.0f);
    r3_set_fog(&c, haze, 3.0f, 30.0f);
    r3_clear(&c, haze);
    static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    float corners[4][2] = { { -20, -1 }, { 20, -1 }, { 20, -60 }, { -20, -60 } };
    r3_vertex v[4];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 4; i++) {
        v[i].position = r3_vec3_make(corners[i][0], -1.0f, corners[i][1]);
        v[i].normal = r3_vec3_make(0, 1, 0);
        v[i].u = corners[i][0] / 4.0f;
        v[i].v = corners[i][1] / 4.0f;
    }
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    mesh.texture = &texture;
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(&c, &mesh, &identity);
    char path[512];
    snprintf(path, sizeof path, "%s/fog.bmp", out);
    save_bmp_565(path, pc, PW, PH);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_off_by_default();
    test_opaque();
    test_blend_modes();
    test_sprites();
    test_slanted_wall();
    test_ui_unfogged();
    render_picture(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
