/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for mipmaps: the chain size, building the levels (colour, alpha weighting, coverage for alpha cut,
 * normal maps), and which level the rasterizer and the sprites pick.
 *
 *   test_mipmaps <output folder>
 *
 * The level checks draw textures whose levels each have their own colour, so the pixel tells which level was
 * read. The output folder receives a floor running into the distance with and without mipmaps (mipmaps.bmp).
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

/* Camera at the origin looking down -Z with a 90 degree field: a square of half size h at z = -d is 64 h / d
   pixels wide. */
static void reset(uint16_t clear)
{
    r3_init(&ctx, W, W, color, depth, stencil, scratch, 64);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&ctx, &view, PI / 2.0f, 0.1f);
    ctx.ambient = r3_vec3_make(1.0f, 1.0f, 1.0f);
    r3_clear(&ctx, clear);
}

static void draw(const r3_vertex *v, const r3_texture *texture, uint8_t alpha_cut)
{
    static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    mesh.texture = texture;
    mesh.alpha_cut = alpha_cut;
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(&ctx, &mesh, &identity);
}

/* a square facing the camera, u and v 0..1 */
static void draw_quad(float half, float z, const r3_texture *texture, uint8_t alpha_cut)
{
    r3_vertex v[4];
    memset(v, 0, sizeof v);
    float corners[4][4] = { { -1, -1, 0, 1 }, { 1, -1, 1, 1 }, { 1, 1, 1, 0 }, { -1, 1, 0, 0 } };
    for (int i = 0; i < 4; i++) {
        v[i].position = r3_vec3_make(corners[i][0] * half, corners[i][1] * half, z);
        v[i].normal = r3_vec3_make(0, 0, 1);
        v[i].u = corners[i][2];
        v[i].v = corners[i][3];
    }
    draw(v, texture, alpha_cut);
}

/* a floor at y = -1 from z = -1 to z = -9, x from -1 to 1; u 0..repeat_u across, v 0..repeat_v into the distance */
static void draw_floor(const r3_texture *texture, float repeat_u, float repeat_v)
{
    r3_vertex v[4];
    memset(v, 0, sizeof v);
    float corners[4][4] = { { -1, -1, 0, 0 }, { 1, -1, 1, 0 }, { 1, -9, 1, 1 }, { -1, -9, 0, 1 } }; /* x z u v */
    for (int i = 0; i < 4; i++) {
        v[i].position = r3_vec3_make(corners[i][0], -1.0f, corners[i][1]);
        v[i].normal = r3_vec3_make(0, 1, 0);
        v[i].u = corners[i][2] * repeat_u;
        v[i].v = corners[i][3] * repeat_v;
    }
    draw(v, texture, 0);
}

/* ---- a 16 x 16 texture whose five levels are red, green, blue, white and black ---- */

#define LEVELS_SIZE (256 + 64 + 16 + 4 + 1)
static const uint16_t level_colors[5] = { 0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000 };
static uint16_t level_texels[LEVELS_SIZE];
static uint8_t level_alpha[LEVELS_SIZE];

static r3_texture make_level_texture(int mip_levels, int see_through_level)
{
    int offset = 0;
    for (int k = 0; k <= 4; k++) {
        int count = 1 << (2 * (4 - k));
        for (int i = 0; i < count; i++) {
            level_texels[offset + i] = level_colors[k];
            level_alpha[offset + i] = k == see_through_level ? 0 : 255;
        }
        offset += count;
    }
    r3_texture t = { level_texels, 4, 4, see_through_level >= 0 ? level_alpha : NULL, (uint8_t)mip_levels };
    return t;
}

/* which of the five level colours a lit pixel shows; -1 for anything else */
static int level_of(uint16_t c)
{
    int r = R(c) > 20, g = G(c) > 40, b = B(c) > 20, dark = R(c) < 4 && G(c) < 8 && B(c) < 4;
    if (r && !g && !b) return 0;
    if (!r && g && !b) return 1;
    if (!r && !g && b) return 2;
    if (r && g && b) return 3;
    return dark ? 4 : -1;
}

static void test_chain_size(void)
{
    CHECK(r3_mip_chain_size(0, 0) == 1, "1 x 1: just the base");
    CHECK(r3_mip_chain_size(4, 4) == LEVELS_SIZE, "16 x 16: 341 texels, got %d", r3_mip_chain_size(4, 4));
    CHECK(r3_mip_chain_size(6, 6) == 5461, "64 x 64: 5461 texels");
    CHECK(r3_mip_chain_size(3, 1) == 16 + 4 + 2 + 1, "8 x 2: then 4 x 1, 2 x 1, 1 x 1");
    int same = 1;
    for (int w = 0; w <= 12; w++)
        for (int h = 0; h <= 12; h++) same &= R3_MIP_TEXELS(w, h) == r3_mip_chain_size(w, h);
    CHECK(same, "R3_MIP_TEXELS agrees with r3_mip_chain_size up to 4096 x 4096");
    static uint16_t sized[R3_MIP_TEXELS(6, 2)]; /* a constant expression */
    CHECK(sizeof sized / sizeof *sized == 256 + 64 + 16 + 8 + 4 + 2 + 1, "64 x 4 chain: 351 texels");
}

static void test_build_colors(void)
{
    /* a 4 x 4 checker of single black and white texels averages to mid grey, rounded */
    uint16_t texels[16 + 4 + 1];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) texels[y * 4 + x] = (x ^ y) & 1 ? 0xFFFF : 0x0000;
    r3_texture t;
    memset(&t, 0, sizeof t);
    r3_texture_build_mips(&t, texels, NULL, 2, 2, 0);
    CHECK(t.mip_levels == 2 && t.texels == texels && t.width_bits == 2 && t.height_bits == 2, "4 x 4 gets 2 levels");
    int grey = 1;
    for (int i = 16; i < 21; i++) grey &= R(texels[i]) == 16 && G(texels[i]) == 32 && B(texels[i]) == 16;
    CHECK(grey, "levels 1 and 2 are (16, 32, 16), got (%d, %d, %d)", R(texels[16]), G(texels[16]), B(texels[16]));

    /* 4 x 1: the long side halves, the short one stays */
    uint16_t strip[4 + 2 + 1] = { 0xF800, 0xF800, 0x001F, 0x001F };
    r3_texture_build_mips(&t, strip, NULL, 2, 0, 0);
    CHECK(t.mip_levels == 2 && strip[4] == 0xF800 && strip[5] == 0x001F, "4 x 1 -> 2 x 1 keeps red | blue");
    CHECK(R(strip[6]) == 16 && G(strip[6]) == 0 && B(strip[6]) == 16, "-> 1 x 1 is purple");
}

static void test_build_alpha(void)
{
    /* one solid red texel among three see-through black ones: the colour is red, not a quarter red */
    uint16_t texels[4 + 1] = { 0xF800, 0x0000, 0x0000, 0x0000 };
    uint8_t alpha[4 + 1] = { 255, 0, 0, 0 };
    r3_texture t;
    r3_texture_build_mips(&t, texels, alpha, 1, 1, 0);
    CHECK(texels[4] == 0xF800, "alpha-weighted colour stays red, got %04X", texels[4]);
    CHECK(alpha[4] == 64, "alpha averages to 64, got %d", alpha[4]);
    CHECK(t.alpha == alpha && t.mip_levels == 1, "texture points at the alpha");

    /* all see-through: the plain average, alpha 0 */
    uint16_t clear[4 + 1] = { 0xF800, 0xF800, 0x001F, 0x001F };
    uint8_t none[4 + 1] = { 0, 0, 0, 0 };
    r3_texture_build_mips(&t, clear, none, 1, 1, 0);
    CHECK(R(clear[4]) == 16 && B(clear[4]) == 16 && none[4] == 0, "see-through block keeps its average colour");
}

/* a grate: one solid column in four, so a quarter of it reaches any cut */
static void make_grate(uint16_t *texels, uint8_t *alpha)
{
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            texels[y * 16 + x] = 0xFFFF;
            alpha[y * 16 + x] = x % 4 == 0 ? 255 : 0;
        }
}

static int passing_at(const uint8_t *alpha, int count, int cut)
{
    int n = 0;
    for (int i = 0; i < count; i++) n += alpha[i] >= cut;
    return n;
}

static void test_coverage(void)
{
    uint16_t texels[LEVELS_SIZE];
    uint8_t plain[LEVELS_SIZE], kept[LEVELS_SIZE];
    r3_texture t;
    make_grate(texels, plain);
    r3_texture_build_mips(&t, texels, plain, 4, 4, 0);
    make_grate(texels, kept);
    r3_texture_build_mips(&t, texels, kept, 4, 4, 160);
    /* level 1 (8 x 8 at 256): a bar and its see-through neighbour average to 128, below the cut */
    CHECK(passing_at(plain + 256, 64, 160) == 0, "plain averages lose the bars at the cut");
    CHECK(passing_at(kept + 256, 64, 160) >= 16, "with the cut given, the bars stay (%d of 64 pass)",
          passing_at(kept + 256, 64, 160));
    CHECK(passing_at(kept, 256, 160) == 64, "the base level is left alone");
    /* level 2 (4 x 4 at 320): every texel is one bar and three gaps, all alike, so all pass or none; none is
       nearer to a quarter than all is */
    CHECK(passing_at(kept + 320, 16, 160) == 0, "level 2 does not turn into a solid wall (%d of 16 pass)",
          passing_at(kept + 320, 16, 160));

    /* a half-covered texture keeps half: 2 x 2 blocks of one solid and one see-through column per level */
    uint8_t half[LEVELS_SIZE];
    for (int i = 0; i < 256; i++) half[i] = (i % 16) < 8 ? 255 : 0;
    r3_texture_build_mips(&t, texels, half, 4, 4, 200);
    CHECK(passing_at(half + 256, 64, 200) == 32 && passing_at(half + 320, 16, 200) == 8,
          "half stays half: %d of 64, %d of 16", passing_at(half + 256, 64, 200), passing_at(half + 320, 16, 200));
}

static void test_normal_mips(void)
{
    /* stripes tilted left and right average to straight up */
    int8_t xyz[3 * (4 + 1)];
    for (int i = 0; i < 4; i++) {
        xyz[i * 3] = (int8_t)(i & 1 ? 90 : -90);
        xyz[i * 3 + 1] = 0;
        xyz[i * 3 + 2] = 90;
    }
    r3_normal_map map = { xyz, 1, 1, 0 };
    r3_normal_map_build_mips(&map, xyz);
    CHECK(map.mip_levels == 1, "2 x 2 normal map gets 1 level");
    CHECK(xyz[12] == 0 && xyz[13] == 0 && xyz[14] == 127, "averaged normal is (0, 0, 127), got (%d, %d, %d)",
          xyz[12], xyz[13], xyz[14]);
}

static void test_level_choice(void)
{
    /* 16 texels over 64, 16, 8 and 4 pixels: 1/4, 1, 2 and 4 texels a pixel -> levels 0, 0, 1, 2 */
    static const float distances[4] = { 1.0f, 4.0f, 8.0f, 16.0f };
    static const int expected[4] = { 0, 0, 1, 2 };
    r3_texture levels = make_level_texture(4, -1), flat = make_level_texture(0, -1);
    for (int i = 0; i < 4; i++) {
        reset(0x0000);
        draw_quad(1.0f, -distances[i], &levels, 0);
        int got = level_of(pixel(32, 32));
        CHECK(got == expected[i], "quad at %.0f: level %d, got %d (%04X)", distances[i], expected[i], got, pixel(32, 32));
        reset(0x0000);
        draw_quad(1.0f, -distances[i], &flat, 0);
        CHECK(level_of(pixel(32, 32)) == 0, "without mip levels the base is drawn at %.0f", distances[i]);
    }
    /* mip_levels caps the choice */
    r3_texture capped = make_level_texture(1, -1);
    reset(0x0000);
    draw_quad(1.0f, -16.0f, &capped, 0);
    CHECK(level_of(pixel(32, 32)) == 1, "one level asked for: level 1 at most");

    /* alpha comes from the same level: level 2 is see-through, so the cut drops it there and not up close */
    r3_texture holes = make_level_texture(4, 2);
    reset(0x0000);
    draw_quad(1.0f, -16.0f, &holes, 128);
    CHECK(pixel(32, 32) == 0x0000, "level 2's alpha is used at level 2");
    reset(0x0000);
    draw_quad(1.0f, -4.0f, &holes, 128);
    CHECK(level_of(pixel(32, 32)) == 0, "level 0's alpha up close");
}

/* The pattern stays in place on every level: a 16 x 16 texture, red on the left half and blue on the right, built
   into a chain, drawn at levels 0 to 2 - the left quarter of the quad is red and the right quarter blue. */
static void test_level_placement(void)
{
    static uint16_t texels[LEVELS_SIZE];
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) texels[y * 16 + x] = x < 8 ? 0xF800 : 0x001F;
    r3_texture t;
    r3_texture_build_mips(&t, texels, NULL, 4, 4, 0);
    static const float distances[3] = { 2.0f, 8.0f, 16.0f }; /* 32, 8 and 4 pixels wide */
    for (int i = 0; i < 3; i++) {
        reset(0x0000);
        draw_quad(1.0f, -distances[i], &t, 0);
        int half = (int)(32.0f / distances[i]), left = 32 - half / 2 - 1, right = 32 + half / 2;
        CHECK(level_of(pixel(left, 32)) == 0 && level_of(pixel(right, 32)) == 2,
              "at %.0f: red at x %d (%04X), blue at x %d (%04X)", distances[i], left, pixel(left, 32), right,
              pixel(right, 32));
    }
}

static void test_floor(void)
{
    /* At depth d the floor (row 32 + 32 / d) has u at 4 texels a unit: d / 8 texels a pixel across; v at 16
       texels a unit: d^2 / 2 texels a pixel down. At d = 4 that is 0.5 across and 8 down, geometric mean 2:
       level 1. Across alone would say level 0, down alone level 3. */
    r3_texture levels = make_level_texture(4, -1);
    reset(0x0000);
    draw_floor(&levels, 0.5f, 8.0f);
    int got = level_of(pixel(32, 40));
    CHECK(got == 1, "floor at depth 4 reads level 1, got %d (%04X)", got, pixel(32, 40));
    CHECK(level_of(pixel(32, 60)) == 0, "near the camera it reads level 0, got %d", level_of(pixel(32, 60)));
}

static void test_sprite_level(void)
{
    /* size 1 at distance 8: 4 pixels wide, 16 texels -> 4 a pixel -> level 2 */
    r3_texture levels = make_level_texture(4, -1);
    r3_sprite sprite = { { 0.0f, 0.0f, -8.0f }, 1.0f, 255, 255, 255, 255 };
    reset(0x0000);
    r3_draw_sprites(&ctx, &sprite, 1, &levels, R3_BLEND_OPAQUE, 0);
    CHECK(level_of(pixel(32, 32)) == 2, "sprite 4 pixels wide reads level 2, got %d", level_of(pixel(32, 32)));
    sprite.position.z = -1.0f;
    reset(0x0000);
    r3_draw_sprites(&ctx, &sprite, 1, &levels, R3_BLEND_OPAQUE, 0);
    CHECK(level_of(pixel(32, 32)) == 0, "sprite up close reads level 0");
}

/* A checkered floor into the distance, without and with mipmaps, side by side. */
static void render_comparison(const char *out)
{
    enum { CW = 160, CH = 120 };
    static uint16_t picture[2 * CW * CH], cbuf[CW * CH], dbuf[CW * CH];
    static r3_clip_vertex cscratch[64];
    static uint16_t checker[(1 << 12) + 2048];
    r3_texture plain, mipped;
    memset(&plain, 0, sizeof plain);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) checker[y * 64 + x] = ((x >> 2) ^ (y >> 2)) & 1 ? 0xFFFF : 0x2104;
    plain.texels = checker;
    plain.width_bits = plain.height_bits = 6;
    r3_texture_build_mips(&mipped, checker, NULL, 6, 6, 0);
    r3_vertex v[4];
    memset(v, 0, sizeof v);
    float corners[4][2] = { { -20, -1 }, { 20, -1 }, { 20, -60 }, { -20, -60 } };
    for (int i = 0; i < 4; i++) {
        v[i].position = r3_vec3_make(corners[i][0], -1.0f, corners[i][1]);
        v[i].normal = r3_vec3_make(0, 1, 0);
        v[i].u = corners[i][0] / 4.0f;
        v[i].v = corners[i][1] / 4.0f;
    }
    for (int side = 0; side < 2; side++) {
        r3_context c;
        r3_init(&c, CW, CH, cbuf, dbuf, NULL, cscratch, 64);
        r3_mat4 view = r3_mat4_identity();
        r3_set_camera(&c, &view, 1.0f, 0.1f);
        c.ambient = r3_vec3_make(1.0f, 1.0f, 1.0f);
        r3_clear(&c, r3_rgb565(40, 50, 70));
        r3_mesh mesh;
        memset(&mesh, 0, sizeof mesh);
        static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
        mesh.vertices = v;
        mesh.indices = indices;
        mesh.vertex_count = 4;
        mesh.triangle_count = 2;
        mesh.texture = side ? &mipped : &plain;
        r3_mat4 identity = r3_mat4_identity();
        r3_draw_mesh(&c, &mesh, &identity);
        for (int y = 0; y < CH; y++) memcpy(picture + y * 2 * CW + side * CW, cbuf + y * CW, CW * sizeof *cbuf);
    }
    char path[512];
    snprintf(path, sizeof path, "%s/mipmaps.bmp", out);
    save_bmp_565(path, picture, 2 * CW, CH);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_chain_size();
    test_build_colors();
    test_build_alpha();
    test_coverage();
    test_normal_mips();
    test_level_choice();
    test_level_placement();
    test_floor();
    test_sprite_level();
    render_comparison(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
