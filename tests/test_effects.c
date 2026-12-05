/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for alpha cut, translucent and additive blending, sprites and particle emitters.
 *
 *   test_effects <output folder>
 *
 * The pixel checks work out the expected RGB565 values by hand from the blending rules; the output folder
 * receives a scene render (effects_scene.bmp) for eyeballing.
 */
#include "r3d.h"
#include "r3d_model.h"
#include "r3d_particles.h"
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
/* blending rounds against an ordered dither, so a blended channel may land one step either side */
static int about(int value, int expected) { return value >= expected - 1 && value <= expected + 1; }
static uint16_t depth_at(int x, int y) { return depth[y * W + x]; }

/* Camera at the origin looking down -Z with a 90 degree field: a square of half size h at z = -h fills the view. */
static void reset(uint16_t clear)
{
    r3_init(&ctx, W, W, color, depth, stencil, scratch, 64);
    r3_mat4 view = r3_mat4_identity();
    r3_set_camera(&ctx, &view, PI / 2.0f, 0.1f);
    ctx.ambient = r3_vec3_make(1.0f, 1.0f, 1.0f); /* full light: a white texel becomes (30, 62, 30) */
    r3_clear(&ctx, clear);
}

static void draw_quad(float half, float z, const r3_texture *texture, r3_blend blend, uint8_t alpha_cut, uint8_t transparency)
{
    r3_vertex v[4];
    static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    memset(v, 0, sizeof v);
    float corners[4][4] = { { -1, -1, 0, 1 }, { 1, -1, 1, 1 }, { 1, 1, 1, 0 }, { -1, 1, 0, 0 } }; /* x y u v: v = 0 on top */
    for (int i = 0; i < 4; i++) {
        v[i].position = r3_vec3_make(corners[i][0] * half, corners[i][1] * half, z);
        v[i].normal = r3_vec3_make(0, 0, 1);
        v[i].u = corners[i][2];
        v[i].v = corners[i][3];
    }
    r3_mesh mesh;
    memset(&mesh, 0, sizeof mesh);
    mesh.vertices = v;
    mesh.indices = indices;
    mesh.vertex_count = 4;
    mesh.triangle_count = 2;
    mesh.texture = texture;
    mesh.blend = blend;
    mesh.alpha_cut = alpha_cut;
    mesh.transparency = transparency;
    r3_mat4 identity = r3_mat4_identity();
    r3_draw_mesh(&ctx, &mesh, &identity);
}

/* 2x2 textures: quadrant (x, y) of the screen shows texel (x / 32, y / 32) */
static uint16_t red_texels[4] = { 0xF800, 0xF800, 0xF800, 0xF800 }, white_texels[4] = { 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF };
static uint16_t green_texels[4] = { 0x07E0, 0x07E0, 0x07E0, 0x07E0 };
static uint8_t checker_alpha[4] = { 255, 0, 0, 255 }, mixed_alpha[4] = { 255, 128, 0, 64 }, quarter_alpha[4] = { 64, 64, 64, 64 };

static void test_alpha_cut(void)
{
    r3_texture cut = { red_texels, 1, 1, checker_alpha, 0 }, green = { green_texels, 1, 1, NULL, 0 };
    reset(0x001F);
    draw_quad(2, -2, &cut, R3_BLEND_OPAQUE, 128, 0);
    CHECK(R(pixel(16, 16)) == 30 && B(pixel(16, 16)) == 0 && depth_at(16, 16) > 0, "kept texel drawn, depth written");
    CHECK(pixel(48, 16) == 0x001F && depth_at(48, 16) == 0, "cut texel: no colour, no depth");
    CHECK(pixel(16, 48) == 0x001F && depth_at(16, 48) == 0, "cut texel (other row)");
    CHECK(R(pixel(48, 48)) == 30, "kept texel (other row)");

    /* a cut hole shows what is drawn behind it later */
    draw_quad(3, -3, &green, R3_BLEND_OPAQUE, 0, 0);
    CHECK(G(pixel(48, 16)) == 62 && R(pixel(48, 16)) == 0, "the far quad shows through the hole");
    CHECK(R(pixel(16, 16)) == 30, "and not through the kept texel");

    /* alpha_cut 0: the alpha is ignored by opaque meshes */
    reset(0x001F);
    draw_quad(2, -2, &cut, R3_BLEND_OPAQUE, 0, 0);
    CHECK(R(pixel(48, 16)) == 30, "no cut without alpha_cut");
}

static void test_alpha_blend(void)
{
    r3_texture white = { white_texels, 1, 1, NULL, 0 }, mixed = { white_texels, 1, 1, mixed_alpha, 0 };
    /* transparency 128 -> opacity 256 - 129 = 127: r 0 + 30*127/256 = 14, g 62*127/256 = 30, b 31 + (30-31)*127/256 = 30 */
    reset(0x001F);
    draw_quad(2, -2, &white, R3_BLEND_ALPHA, 0, 128);
    uint16_t c = pixel(32, 32);
    CHECK(about(R(c), 14) && about(G(c), 30) && about(B(c), 30), "half see-through white over blue (%d %d %d)", R(c), G(c), B(c));
    CHECK(depth_at(32, 32) == 0, "translucent writes no depth");

    /* per-texel alpha: 128 -> 129/256 of 30 = 15; 0 leaves the pixel; 64 -> 7 */
    reset(0x0000);
    draw_quad(2, -2, &mixed, R3_BLEND_ALPHA, 0, 0);
    CHECK(R(pixel(16, 16)) == 30, "alpha 255 is solid");
    CHECK(about(R(pixel(48, 16)), 15), "alpha 128 is half (%d)", R(pixel(48, 16)));
    CHECK(pixel(16, 48) == 0, "alpha 0 leaves the pixel");
    CHECK(about(R(pixel(48, 48)), 7), "alpha 64 is a quarter (%d)", R(pixel(48, 48)));

    /* alpha cut works for translucent meshes too */
    reset(0x0000);
    draw_quad(2, -2, &mixed, R3_BLEND_ALPHA, 100, 0);
    CHECK(about(R(pixel(48, 16)), 15) && pixel(48, 48) == 0, "cut below 100, blend above");

    /* fully transparent draws nothing */
    reset(0x0000);
    draw_quad(2, -2, &white, R3_BLEND_ALPHA, 0, 255);
    CHECK(pixel(32, 32) == 0, "transparency 255 is invisible");
}

static void test_additive(void)
{
    r3_texture quarter = { white_texels, 1, 1, quarter_alpha, 0 }, white = { white_texels, 1, 1, NULL, 0 };
    /* over r 16: + 30*64/256 = 7 -> 23; g + 62*64/256 = 15; b + 7 */
    reset(r3_rgb565(128, 0, 0));
    draw_quad(2, -2, &quarter, R3_BLEND_ADD, 0, 0);
    uint16_t c = pixel(32, 32);
    CHECK(about(R(c), 23) && about(G(c), 15) && about(B(c), 7), "additive quarter (%d %d %d)", R(c), G(c), B(c));
    CHECK(depth_at(32, 32) == 0, "additive writes no depth");
    draw_quad(2, -2, &white, R3_BLEND_ADD, 0, 0);
    CHECK(pixel(32, 32) == 0xFFFF, "additive saturates instead of wrapping (%04x)", pixel(32, 32));
}

static void test_depth_order(void)
{
    r3_texture red = { red_texels, 1, 1, NULL, 0 }, white = { white_texels, 1, 1, NULL, 0 }, green = { green_texels, 1, 1, NULL, 0 };
    /* translucent behind something opaque is hidden */
    reset(0x0000);
    draw_quad(2, -2, &red, R3_BLEND_OPAQUE, 0, 0);
    draw_quad(3, -3, &white, R3_BLEND_ALPHA, 0, 128);
    CHECK(R(pixel(32, 32)) == 30 && G(pixel(32, 32)) == 0, "translucent behind opaque is depth tested away");
    /* translucent in front blends over the opaque one */
    reset(0x0000);
    draw_quad(3, -3, &green, R3_BLEND_OPAQUE, 0, 0);
    draw_quad(2, -2, &red, R3_BLEND_ALPHA, 0, 128);
    uint16_t c = pixel(32, 32);
    CHECK(about(R(c), 14) && about(G(c), 31), "red half over green (%d %d)", R(c), G(c));
    /* the reason to draw translucent last: it does not hide what comes after */
    reset(0x0000);
    draw_quad(2, -2, &red, R3_BLEND_ALPHA, 0, 128);
    draw_quad(3, -3, &green, R3_BLEND_OPAQUE, 0, 0);
    CHECK(R(pixel(32, 32)) == 0 && G(pixel(32, 32)) == 62, "opaque drawn after translucent covers it");
}

static void test_sprites(void)
{
    r3_sprite s = { { 0.0f, 0.0f, -2.0f }, 2.0f, 255, 0, 0, 255 };
    /* size 2 at distance 2 with a 90 degree view of 64 px: 32 px wide, pixels 16..47 */
    reset(0x0000);
    r3_draw_sprites(&ctx, &s, 1, NULL, R3_BLEND_OPAQUE, 0);
    CHECK(pixel(32, 32) == 0xF800 && depth_at(32, 32) > 0, "opaque sprite: tint and depth");
    CHECK(pixel(16, 32) == 0xF800 && pixel(47, 32) == 0xF800, "sprite edges");
    CHECK(pixel(15, 32) == 0 && pixel(48, 32) == 0 && pixel(32, 15) == 0 && pixel(32, 48) == 0, "nothing outside");

    /* additive at a = 128: unit 129 -> 31*129/256 = 15 */
    reset(0x0000);
    s.a = 128;
    r3_draw_sprites(&ctx, &s, 1, NULL, R3_BLEND_ADD, 0);
    CHECK(about(R(pixel(32, 32)), 15) && depth_at(32, 32) == 0, "additive sprite (%d)", R(pixel(32, 32)));

    /* hidden behind a nearer opaque quad */
    r3_texture green = { green_texels, 1, 1, NULL, 0 };
    reset(0x0000);
    draw_quad(1, -1, &green, R3_BLEND_OPAQUE, 0, 0);
    s.a = 255;
    r3_draw_sprites(&ctx, &s, 1, NULL, R3_BLEND_ADD, 0);
    CHECK(R(pixel(32, 32)) == 0, "sprite behind a wall is hidden");

    /* behind the camera, and one so close it covers everything: no crash, sensible result */
    reset(0x0000);
    r3_sprite behind = { { 0.0f, 0.0f, 2.0f }, 2.0f, 255, 255, 255, 255 };
    r3_sprite huge = { { 0.0f, 0.0f, -0.11f }, 1.0e6f, 0, 255, 0, 255 };
    r3_draw_sprites(&ctx, &behind, 1, NULL, R3_BLEND_OPAQUE, 0);
    CHECK(pixel(32, 32) == 0, "sprite behind the camera");
    r3_draw_sprites(&ctx, &huge, 1, NULL, R3_BLEND_OPAQUE, 0);
    CHECK(pixel(0, 0) == 0x07E0 && pixel(63, 63) == 0x07E0, "huge sprite fills the view");

    /* a hard disc texture with alpha cut: corners stay, centre drawn */
    static uint16_t disc_texels[16 * 16];
    static uint8_t disc_alpha[16 * 16];
    r3_texture disc;
    r3_particle_disc(&disc, disc_texels, disc_alpha, 4, 1.0f);
    CHECK(disc_alpha[8 * 16 + 8] == 255 && disc_alpha[0] == 0, "disc alpha: solid centre, empty corner");
    reset(0x0000);
    r3_draw_sprites(&ctx, &s, 1, &disc, R3_BLEND_OPAQUE, 128);
    CHECK(pixel(32, 32) == 0xF800 && pixel(17, 17) == 0 && depth_at(17, 17) == 0, "disc sprite cut at the corners");
}

/* Many faint grey layers must converge on grey. Truncating 565 blending stalls red and blue (5 bits) well before
   green (6 bits): this scene ends at r 3, g 19 - visibly green - without the dither. */
static void average_block(int x0, int y0, float *r, float *g, float *b)
{
    *r = *g = *b = 0.0f;
    for (int y = y0; y < y0 + 8; y++)
        for (int x = x0; x < x0 + 8; x++) { *r += (float)R(pixel(x, y)); *g += (float)G(pixel(x, y)); *b += (float)B(pixel(x, y)); }
    *r /= 64.0f; *g /= 64.0f; *b /= 64.0f;
}

static void test_no_hue_drift(void)
{
    static uint16_t grey_texels[4] = { 0x8410, 0x8410, 0x8410, 0x8410 }; /* lit at full light: r 15, g 31, b 15 */
    r3_texture grey = { grey_texels, 1, 1, NULL, 0 };
    float r, g, b;
    reset(0x0000);
    for (int i = 0; i < 80; i++) draw_quad(2, -2, &grey, R3_BLEND_ALPHA, 0, 236); /* opacity 19/256 each */
    average_block(24, 24, &r, &g, &b);
    CHECK(fabsf(2.0f * r - g) < 2.0f && fabsf(r - b) < 0.5f && g > 26.0f, "faint mesh layers stay grey (r %.2f g %.2f b %.2f)", r, g, b);

    reset(0x0000);
    r3_sprite s = { { 0.0f, 0.0f, -2.0f }, 4.0f, 128, 128, 128, 20 };
    for (int i = 0; i < 80; i++) r3_draw_sprites(&ctx, &s, 1, NULL, R3_BLEND_ALPHA, 0);
    average_block(24, 24, &r, &g, &b);
    CHECK(fabsf(2.0f * r - g) < 2.0f && fabsf(r - b) < 0.5f && g > 26.0f, "faint sprite layers stay grey (r %.2f g %.2f b %.2f)", r, g, b);
}

/* Sprites from extreme values: infinities, NaN, huge and tiny sizes, the camera plane. Run under AddressSanitizer
   this proves the clamping keeps every write inside the buffers. */
static void test_sprite_extremes(void)
{
    static const float values[] = { 0.0f, 1e-7f, -1e-7f, 0.1f, -0.1f, 1.0f, -1.0f, 2.0f, -2.0f, 31.9f, -31.9f, 1e4f, -1e4f,
                                    1e30f, -1e30f, INFINITY, -INFINITY, NAN };
    const int n = (int)(sizeof values / sizeof *values);
    static uint16_t disc_texels[8 * 8];
    static uint8_t disc_alpha[8 * 8];
    r3_texture disc;
    r3_particle_disc(&disc, disc_texels, disc_alpha, 3, 0.5f);
    uint32_t state = 77;
    int drawn = 0;
    reset(0x0000);
    for (int i = 0; i < 20000; i++) {
        r3_sprite s;
        float *fields[4] = { &s.position.x, &s.position.y, &s.position.z, &s.size };
        for (int k = 0; k < 4; k++) {
            state ^= state << 13; state ^= state >> 17; state ^= state << 5;
            *fields[k] = values[state % (uint32_t)n];
        }
        s.r = s.g = s.b = 255;
        s.a = (uint8_t)state;
        r3_draw_sprites(&ctx, &s, 1, (i & 1) ? &disc : NULL, (r3_blend)(i % 3), (uint8_t)(i & 128));
        drawn++;
    }
    CHECK(drawn == 20000, "extreme sprites drawn without a crash");
}

/* r3_draw_sprites_lowres: the same sprites at half resolution, then laid over the frame */
static uint16_t lowres_buffer[R3_LOWRES_SPRITE_BUFFER(W, W)];

static int channels_within(uint16_t a, uint16_t b, int steps)
{
    return abs(R(a) - R(b)) <= steps && abs(G(a) - G(b)) <= 2 * steps && abs(B(a) - B(b)) <= steps;
}

static void test_lowres_sprites(void)
{
    static uint16_t full[W * W];
    const uint16_t background = r3_rgb565(40, 90, 160);
    r3_sprite s = { { 0.0f, 0.0f, -2.0f }, 2.0f, 255, 120, 0, 128 }; /* pixels 16..47 */

    /* a flat sprite: within a step of r3_draw_sprites, the same pixels covered, the rest untouched */
    for (int blend = R3_BLEND_ALPHA; blend <= R3_BLEND_ADD; blend++) {
        reset(background);
        r3_draw_sprites(&ctx, &s, 1, NULL, (r3_blend)blend, 0);
        memcpy(full, color, sizeof full);
        uint32_t phase = ctx.blend_phase;
        reset(background);
        r3_draw_sprites_lowres(&ctx, &s, 1, NULL, (r3_blend)blend, 0, lowres_buffer);
        int far_off = 0, outside = 0;
        for (int y = 0; y < W; y++)
            for (int x = 0; x < W; x++) {
                int inside = x >= 16 && x < 48 && y >= 16 && y < 48;
                if (inside) far_off += !channels_within(color[y * W + x], full[y * W + x], 1);
                else outside += color[y * W + x] != background;
            }
        CHECK(far_off == 0, "%s lowres sprite: %d pixels more than a step from r3_draw_sprites",
              blend == R3_BLEND_ALPHA ? "ALPHA" : "ADD", far_off);
        CHECK(outside == 0, "lowres sprite: %d pixels outside it changed", outside);
        CHECK(ctx.blend_phase == phase, "lowres sprite counts for the dither as r3_draw_sprites does");
    }

    /* faint layers stay grey: the buffer keeps more than 5 and 6 bits */
    reset(0x0000);
    r3_sprite grey = { { 0.0f, 0.0f, -2.0f }, 4.0f, 128, 128, 128, 20 };
    r3_sprite layers[80];
    for (int i = 0; i < 80; i++) layers[i] = grey;
    r3_draw_sprites_lowres(&ctx, layers, 80, NULL, R3_BLEND_ALPHA, 0, lowres_buffer);
    float r, g, b;
    average_block(24, 24, &r, &g, &b);
    CHECK(fabsf(2.0f * r - g) < 2.0f && fabsf(r - b) < 0.5f && g > 26.0f, "faint lowres layers stay grey (r %.2f g %.2f b %.2f)", r, g, b);

    /* A wall in front, its edges on odd columns and rows so that they cut through 2 x 2 blocks: not a pixel of it
       changes, and the smoke reaches the background right up to it. */
    r3_texture green = { green_texels, 1, 1, NULL, 0 };
    reset(background);
    draw_quad(0.53f, -1.0f, &green, R3_BLEND_OPAQUE, 0, 0); /* pixels 15..48 */
    memcpy(full, color, sizeof full);
    r3_sprite smoke = { { 0.0f, 0.0f, -3.0f }, 20.0f, 255, 255, 255, 200 };
    r3_draw_sprites_lowres(&ctx, &smoke, 1, NULL, R3_BLEND_ALPHA, 0, lowres_buffer);
    int wall_changed = 0, background_kept = 0;
    for (int y = 0; y < W; y++)
        for (int x = 0; x < W; x++) {
            int wall = x >= 15 && x <= 48 && y >= 15 && y <= 48;
            if (wall) wall_changed += color[y * W + x] != full[y * W + x];
            else background_kept += color[y * W + x] == background;
        }
    CHECK(full[15 * W + 15] != background && full[14 * W + 14] == background, "the wall spans pixels 15..48");
    CHECK(wall_changed == 0, "smoke behind a wall: %d of its pixels changed", wall_changed);
    CHECK(background_kept == 0, "smoke behind a wall: %d background pixels around it got none", background_kept);

    /* opaque goes to r3_draw_sprites; nothing on screen changes nothing; extremes stay inside the buffers */
    reset(background);
    r3_sprite solid = { { 0.0f, 0.0f, -2.0f }, 2.0f, 255, 0, 0, 255 };
    r3_draw_sprites(&ctx, &solid, 1, NULL, R3_BLEND_OPAQUE, 0);
    memcpy(full, color, sizeof full);
    reset(background);
    r3_draw_sprites_lowres(&ctx, &solid, 1, NULL, R3_BLEND_OPAQUE, 0, lowres_buffer);
    CHECK(memcmp(full, color, sizeof full) == 0, "an opaque lowres sprite is r3_draw_sprites");
    reset(background);
    r3_sprite away[2] = { { { 0.0f, 0.0f, 2.0f }, 2.0f, 255, 255, 255, 255 }, { { 50.0f, 0.0f, -2.0f }, 2.0f, 255, 255, 255, 255 } };
    r3_draw_sprites_lowres(&ctx, away, 2, NULL, R3_BLEND_ALPHA, 0, lowres_buffer);
    int changed = 0;
    for (int i = 0; i < W * W; i++) changed += color[i] != background;
    CHECK(changed == 0 && ctx.blend_phase == 0, "sprites off screen draw nothing (%d pixels)", changed);

    static const float values[] = { 0.0f, 1e-7f, -1.0f, 2.0f, -2.0f, 31.9f, 1e4f, -1e30f, INFINITY, -INFINITY, NAN };
    const int n = (int)(sizeof values / sizeof *values);
    static uint16_t disc_texels[8 * 8];
    static uint8_t disc_alpha[8 * 8];
    r3_texture disc;
    r3_particle_disc(&disc, disc_texels, disc_alpha, 3, 0.5f);
    uint32_t state = 91;
    r3_sprite many[16];
    for (int i = 0; i < 2000; i++) {
        for (int k = 0; k < 16; k++) {
            float *fields[4] = { &many[k].position.x, &many[k].position.y, &many[k].position.z, &many[k].size };
            for (int f = 0; f < 4; f++) {
                state ^= state << 13; state ^= state >> 17; state ^= state << 5;
                *fields[f] = values[state % (uint32_t)n];
            }
            many[k].r = many[k].g = many[k].b = 255;
            many[k].a = (uint8_t)state;
        }
        r3_draw_sprites_lowres(&ctx, many, 16, (i & 1) ? &disc : NULL, (r3_blend)(1 + i % 2), (uint8_t)(i & 128),
                               lowres_buffer);
    }
    CHECK(1, "extreme lowres sprites drawn without a crash");
}

static r3_emitter_desc base_desc(void)
{
    r3_emitter_desc d;
    memset(&d, 0, sizeof d);
    d.direction = r3_vec3_make(0, 1, 0);
    d.life_min = d.life_max = 10.0f;
    d.size_start = d.size_end = 0.1f;
    d.color_start = d.color_end = r3_vec3_make(1, 1, 1);
    d.alpha_start = d.alpha_end = 1.0f;
    d.blend = R3_BLEND_ADD;
    return d;
}

static void step(r3_emitter *e, float seconds, int steps)
{
    for (int i = 0; i < steps; i++) r3_emitter_update(e, seconds / (float)steps);
}

static void test_particles(void)
{
    static r3_particle particles[2][1024];
    static r3_sprite sprites[1024];
    r3_emitter e, f;
    r3_emitter_desc d = base_desc();

    r3_emitter_init(&e, &d, particles[0], sprites, 64, 1);
    r3_emitter_burst(&e, 100);
    CHECK(e.count == 64, "burst stops at capacity (%d)", e.count);

    /* lifetime: all live through 0.99 s, none survive 1.01 s */
    d.life_min = d.life_max = 1.0f;
    r3_emitter_init(&e, &d, particles[0], sprites, 64, 1);
    r3_emitter_burst(&e, 10);
    step(&e, 0.99f, 33);
    CHECK(e.count == 10, "alive before their life ends (%d)", e.count);
    step(&e, 0.02f, 1);
    CHECK(e.count == 0, "gone after (%d)", e.count);

    /* rate: 100 per second for half a second */
    d = base_desc();
    d.rate = 100.0f;
    r3_emitter_init(&e, &d, particles[0], sprites, 1024, 1);
    step(&e, 0.5f, 30);
    CHECK(e.count >= 49 && e.count <= 51, "rate 100/s for 0.5 s -> 50 (%d)", e.count);
    e.emitting = 0;
    step(&e, 0.5f, 30);
    CHECK(e.count >= 49 && e.count <= 51, "emitting = 0 stops spawning (%d)", e.count);

    /* gravity: from rest, 1 s at -10: 5 m exactly, semi-implicit Euler at 1/30 s gives 5.17 */
    d = base_desc();
    d.gravity = r3_vec3_make(0, -10, 0);
    r3_emitter_init(&e, &d, particles[0], sprites, 4, 1);
    r3_emitter_burst(&e, 1);
    r3_emitter_update(&e, 1.0f); /* one call: split into 1/30 s steps inside */
    CHECK(e.count == 1 && close_to(e.particles[0].position.y, -5.17f, 0.02f), "gravity (y %g)", e.particles[0].position.y);

    /* drag 1/s for 1 s on 10 m/s: 10 * (30/31)^30 = 3.74 */
    d = base_desc();
    d.direction = r3_vec3_make(1, 0, 0);
    d.speed_min = d.speed_max = 10.0f;
    d.drag = 1.0f;
    r3_emitter_init(&e, &d, particles[0], sprites, 4, 1);
    r3_emitter_burst(&e, 1);
    r3_emitter_update(&e, 1.0f);
    CHECK(close_to(e.particles[0].velocity.x, 3.74f, 0.02f), "drag (v %g)", e.particles[0].velocity.x);

    /* cone: spread 0 is exact, 0.3 stays inside, a full sphere goes backwards too */
    float spreads[3] = { 0.0f, 0.3f, PI };
    for (int k = 0; k < 3; k++) {
        d = base_desc();
        d.direction = r3_vec3_make(0, 0, -3); /* not normalized on purpose */
        d.speed_min = d.speed_max = 2.0f;
        d.spread = spreads[k];
        r3_emitter_init(&e, &d, particles[0], sprites, 1000, 7);
        r3_emitter_burst(&e, 1000);
        float min_cos = 1.0f, max_speed_error = 0.0f;
        for (int i = 0; i < e.count; i++) {
            r3_vec3 v = e.particles[i].velocity;
            float speed = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
            float c = -v.z / speed;
            if (c < min_cos) min_cos = c;
            if (fabsf(speed - 2.0f) > max_speed_error) max_speed_error = fabsf(speed - 2.0f);
        }
        CHECK(max_speed_error < 1e-4f, "speed kept (%g)", max_speed_error);
        if (k == 0) CHECK(min_cos > 0.99999f, "spread 0 is the direction itself");
        if (k == 1) CHECK(min_cos >= cosf(0.3f) - 1e-5f && min_cos < cosf(0.25f), "spread 0.3 fills its cone (%g)", acosf(min_cos));
        if (k == 2) CHECK(min_cos < -0.95f, "full sphere includes backwards (%g)", min_cos);
    }

    /* same seed, same steps: the same particles */
    d = base_desc();
    d.rate = 200.0f;
    d.spread = 1.0f;
    d.speed_min = 1.0f; d.speed_max = 3.0f;
    d.life_min = 0.5f; d.life_max = 1.5f;
    d.gravity = r3_vec3_make(0, -3, 0);
    r3_emitter_init(&e, &d, particles[0], sprites, 1024, 99);
    r3_emitter_init(&f, &d, particles[1], sprites, 1024, 99);
    step(&e, 2.0f, 120);
    step(&f, 2.0f, 120);
    int same = e.count == f.count;
    for (int i = 0; same && i < e.count; i++) same = memcmp(&e.particles[i], &f.particles[i], sizeof(r3_particle)) == 0;
    CHECK(same && e.count > 100, "deterministic (%d particles)", e.count);

    /* ALPHA emitters are drawn far to near */
    d.blend = R3_BLEND_ALPHA;
    d.position = r3_vec3_make(0, 0, -5);
    d.position_spread = r3_vec3_make(1, 1, 3);
    r3_emitter_init(&e, &d, particles[0], sprites, 1024, 5);
    r3_emitter_burst(&e, 300);
    reset(0x0000);
    r3_emitter_draw(&ctx, &e);
    int sorted = 1;
    for (int i = 1; i < e.count; i++) sorted &= e.particles[i - 1].depth >= e.particles[i].depth;
    CHECK(sorted, "alpha particles sorted far to near");

    /* the look follows age: half way through, size and alpha are half way */
    d = base_desc();
    d.life_min = d.life_max = 2.0f;
    d.size_start = 1.0f; d.size_end = 0.0f;
    d.alpha_start = 1.0f; d.alpha_end = 0.0f;
    d.position = r3_vec3_make(0, 0, -5);
    r3_emitter_init(&e, &d, particles[0], sprites, 4, 1);
    r3_emitter_burst(&e, 1);
    r3_emitter_update(&e, 1.0f);
    r3_emitter_draw(&ctx, &e);
    CHECK(close_to(e.sprites[0].size, 0.5f, 1e-4f) && e.sprites[0].a >= 127 && e.sprites[0].a <= 128, "half way look (size %g, a %d)",
          e.sprites[0].size, e.sprites[0].a);
}

/* ---- loaders fill in the blend settings ---- */

static const r3_texture *override_glow(void *user, r3_material *material)
{
    (void)user;
    if (strcmp(material->name, "glow") == 0) material->blend = R3_BLEND_ADD;
    return NULL;
}

static void test_loader_materials(void)
{
    static const char mtl[] =
        "newmtl glass\nKd 0.6 0.8 1\nd 0.5\n"
        "newmtl tinted\nTr 0.25\nmap_d masks/tinted.png\n"
        "newmtl glow\n"
        "newmtl solid\n";
    static const char obj[] =
        "v 0 0 0\nv 1 0 0\nv 1 1 0\n"
        "usemtl glass\nf 1 2 3\nusemtl tinted\nf 1 2 3\nusemtl glow\nf 1 2 3\nusemtl solid\nf 1 2 3\n";
    r3_load_params p;
    memset(&p, 0, sizeof p);
    p.resolve_texture = override_glow;
    r3_model m;
    int ok = r3_load_obj(&m, obj, sizeof obj - 1, mtl, sizeof mtl - 1, &p);
    CHECK(ok, "OBJ with transparency loads: %s", p.error);
    if (ok) {
        CHECK(m.mesh_count == 4, "four meshes");
        for (int i = 0; i < m.mesh_count; i++) {
            const r3_material *mat = &m.materials[m.mesh_material[i]];
            const r3_mesh *mesh = &m.meshes[i];
            if (strcmp(mat->name, "glass") == 0)
                CHECK(mesh->blend == R3_BLEND_ALPHA && mesh->transparency == 128, "d 0.5 -> alpha, transparency 128 (%d)", mesh->transparency);
            if (strcmp(mat->name, "tinted") == 0) {
                CHECK(mesh->blend == R3_BLEND_ALPHA && mesh->transparency == 64, "Tr 0.25 -> transparency 64 (%d)", mesh->transparency);
                CHECK(mat->alpha_file && strcmp(mat->alpha_file, "masks/tinted.png") == 0, "map_d kept");
            }
            if (strcmp(mat->name, "glow") == 0) CHECK(mesh->blend == R3_BLEND_ADD, "resolver can choose the blend");
            if (strcmp(mat->name, "solid") == 0) CHECK(mesh->blend == R3_BLEND_OPAQUE && mesh->transparency == 0, "no d: opaque");
        }
        r3_model_free(&m);
    }

    static const char map[] =
        "{\n\"classname\" \"worldspawn\"\n{\n"
        "( -64 192 80 ) ( -64 -64 80 ) ( -64 -64 64 ) {fence 0 0 0 1 1\n"
        "( -64 -64 64 ) ( -64 -64 80 ) ( 64 -64 80 ) {fence 0 0 0 1 1\n"
        "( 64 192 64 ) ( -64 192 64 ) ( -64 -64 64 ) {fence 0 0 0 1 1\n"
        "( 64 -64 80 ) ( -64 -64 80 ) ( -64 192 80 ) wall 0 0 0 1 1\n"
        "( 64 192 80 ) ( -64 192 80 ) ( -64 192 64 ) {fence 0 0 0 1 1\n"
        "( 64 192 64 ) ( 64 -64 64 ) ( 64 -64 80 ) {fence 0 0 0 1 1\n"
        "}\n}\n";
    r3_map mp;
    memset(&p, 0, sizeof p);
    ok = r3_load_map(&mp, map, sizeof map - 1, &p);
    CHECK(ok, "map loads: %s", p.error);
    if (ok) {
        for (int i = 0; i < mp.model.mesh_count; i++) {
            const char *name = mp.model.materials[mp.model.mesh_material[i]].name;
            if (strcmp(name, "{fence") == 0) CHECK(mp.model.meshes[i].alpha_cut == 128, "{ texture is alpha cut");
            else CHECK(mp.model.meshes[i].alpha_cut == 0, "other textures are not");
        }
        r3_map_free(&mp);
    }
}

/* ---- a scene to look at: alpha-cut fence, glass, fire, sparks and smoke ---- */

#define SW 320
#define SH 240

static void fill_checker(uint16_t *texels, int bits, uint16_t a, uint16_t b, int cell)
{
    int n = 1 << bits;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) texels[y * n + x] = ((x / cell) ^ (y / cell)) & 1 ? a : b;
}

static void make_wall(r3_vertex *v, r3_vec3 a, r3_vec3 b, float height, float repeat_u, float repeat_v)
{
    r3_vec3 normal = r3_vec3_normalize(r3_vec3_make(-(b.z - a.z), 0.0f, b.x - a.x));
    float corners[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int i = 0; i < 4; i++) {
        float t = corners[i][0], h = corners[i][1];
        v[i].position = r3_vec3_make(a.x + (b.x - a.x) * t, a.y + height * h, a.z + (b.z - a.z) * t);
        v[i].normal = normal;
        v[i].u = t * repeat_u;
        v[i].v = (1.0f - h) * repeat_v;
        v[i].lightmap_u = v[i].lightmap_v = 0.0f;
    }
}

static void test_scene(const char *out)
{
    static uint16_t scene_color[SW * SH], scene_depth[SW * SH];
    static uint8_t scene_stencil[SW * SH];
    static r3_clip_vertex scene_scratch[64];
    static uint16_t floor_texels[64 * 64], fence_texels[32 * 32], glass_texels[4], disc_texels[32 * 32];
    static uint8_t fence_alpha[32 * 32], disc_alpha[32 * 32];
    static const uint16_t indices[6] = { 0, 1, 2, 0, 2, 3 };

    fill_checker(floor_texels, 6, r3_rgb565(150, 145, 135), r3_rgb565(95, 90, 85), 8);
    for (int y = 0; y < 32; y++)
        for (int x = 0; x < 32; x++) {
            int bar = (x % 8) < 2 || (y % 16) < 2;
            fence_texels[y * 32 + x] = r3_rgb565(120 + (x * 7 % 30), 80, 45);
            fence_alpha[y * 32 + x] = bar ? 255 : 0;
        }
    for (int i = 0; i < 4; i++) glass_texels[i] = r3_rgb565(150, 210, 255);
    r3_texture floor_texture = { floor_texels, 6, 6, NULL, 0 }, fence_texture = { fence_texels, 5, 5, fence_alpha, 0 };
    r3_texture glass_texture = { glass_texels, 1, 1, NULL, 0 }, disc;
    r3_particle_disc(&disc, disc_texels, disc_alpha, 5, 0.0f);

    r3_vertex floor_v[4], fence_v[4], glass_v[4];
    float floor_corners[4][2] = { { -6, 6 }, { 6, 6 }, { 6, -6 }, { -6, -6 } };
    for (int i = 0; i < 4; i++) {
        memset(&floor_v[i], 0, sizeof floor_v[i]);
        floor_v[i].position = r3_vec3_make(floor_corners[i][0], 0.0f, floor_corners[i][1]);
        floor_v[i].normal = r3_vec3_make(0, 1, 0);
        floor_v[i].u = floor_corners[i][0] * 0.5f;
        floor_v[i].v = floor_corners[i][1] * 0.5f;
    }
    make_wall(fence_v, r3_vec3_make(-3.0f, 0.0f, -1.5f), r3_vec3_make(3.0f, 0.0f, -1.5f), 1.5f, 6.0f, 1.5f);
    make_wall(glass_v, r3_vec3_make(0.3f, 0.0f, 1.2f), r3_vec3_make(2.3f, 0.0f, 1.6f), 1.8f, 1.0f, 1.0f);
    r3_mesh floor_mesh = { floor_v, indices, NULL, 4, 2, &floor_texture, NULL, R3_BLEND_OPAQUE, 0, 0 };
    r3_mesh fence_mesh = { fence_v, indices, NULL, 4, 2, &fence_texture, NULL, R3_BLEND_OPAQUE, 128, 0 };
    r3_mesh glass_mesh = { glass_v, indices, NULL, 4, 2, &glass_texture, NULL, R3_BLEND_ALPHA, 0, 170 };

    static r3_particle fire_p[400], smoke_p[400], spark_p[200];
    static r3_sprite fire_s[400], smoke_s[400], spark_s[200];
    r3_emitter fire, smoke, sparks;
    r3_emitter_desc d = base_desc();
    d.rate = 180.0f;
    d.position = r3_vec3_make(-1.0f, 0.1f, 0.0f);
    d.position_spread = r3_vec3_make(0.15f, 0.0f, 0.15f);
    d.spread = 0.35f; d.speed_min = 0.8f; d.speed_max = 1.6f;
    d.life_min = 0.5f; d.life_max = 1.0f;
    d.gravity = r3_vec3_make(0, 0.6f, 0); d.drag = 0.8f;
    d.size_start = 0.45f; d.size_end = 0.08f;
    d.color_start = r3_vec3_make(1.0f, 0.85f, 0.35f); d.color_end = r3_vec3_make(1.0f, 0.2f, 0.0f);
    d.alpha_start = 1.0f; d.alpha_end = 0.0f;
    d.texture = &disc; d.blend = R3_BLEND_ADD;
    r3_emitter_init(&fire, &d, fire_p, fire_s, 400, 11);

    d.rate = 40.0f;
    d.position = r3_vec3_make(-1.0f, 1.0f, 0.0f);
    d.position_spread = r3_vec3_make(0.1f, 0.05f, 0.1f);
    d.spread = 0.4f; d.speed_min = 0.3f; d.speed_max = 0.6f;
    d.life_min = 2.0f; d.life_max = 3.0f;
    d.gravity = r3_vec3_make(0.15f, 0.1f, 0); d.drag = 0.3f;
    d.size_start = 0.3f; d.size_end = 1.4f;
    d.color_start = r3_vec3_make(0.35f, 0.33f, 0.32f); d.color_end = r3_vec3_make(0.55f, 0.55f, 0.55f);
    d.alpha_start = 0.6f; d.alpha_end = 0.0f;
    d.blend = R3_BLEND_ALPHA;
    r3_emitter_init(&smoke, &d, smoke_p, smoke_s, 400, 12);

    d = base_desc();
    d.position = r3_vec3_make(1.2f, 0.3f, -0.6f);
    d.spread = 0.9f; d.speed_min = 2.0f; d.speed_max = 4.0f;
    d.life_min = 0.7f; d.life_max = 1.3f;
    d.gravity = r3_vec3_make(0, -9.8f, 0);
    d.size_start = 0.07f; d.size_end = 0.03f;
    d.color_start = r3_vec3_make(1.0f, 1.0f, 0.6f); d.color_end = r3_vec3_make(1.0f, 0.5f, 0.1f);
    d.alpha_start = 1.0f; d.alpha_end = 0.3f;
    d.blend = R3_BLEND_ADD;
    r3_emitter_init(&sparks, &d, spark_p, spark_s, 200, 13);

    uint8_t *rgb = (uint8_t *)calloc((size_t)SW * 3 * SH * 3, 1);
    float t = 0.0f, shots[3] = { 1.0f, 1.6f, 2.4f };
    for (int shot = 0; shot < 3; shot++) {
        while (t < shots[shot]) {
            if (t < 1e-6f || (t > 1.2f && t < 1.2f + 1.0f / 60.0f)) r3_emitter_burst(&sparks, 120);
            r3_emitter_update(&fire, 1.0f / 60.0f);
            r3_emitter_update(&smoke, 1.0f / 60.0f);
            r3_emitter_update(&sparks, 1.0f / 60.0f);
            t += 1.0f / 60.0f;
        }
        r3_context c;
        r3_init(&c, SW, SH, scene_color, scene_depth, scene_stencil, scene_scratch, 64);
        r3_mat4 view = r3_mat4_look_at(r3_vec3_make(0.4f, 1.7f, 4.6f), r3_vec3_make(-0.2f, 0.7f, 0.0f), r3_vec3_make(0, 1, 0));
        r3_set_camera(&c, &view, 0.95f, 0.05f);
        c.ambient = r3_vec3_make(0.3f, 0.3f, 0.35f);
        c.light_count = 2;
        c.lights[0].type = R3_LIGHT_DIRECTIONAL;
        c.lights[0].direction = r3_vec3_normalize(r3_vec3_make(-0.3f, -1.0f, -0.5f));
        c.lights[0].color = r3_vec3_make(0.45f, 0.45f, 0.5f);
        c.lights[1].type = R3_LIGHT_POINT; /* the fire lights its surroundings */
        c.lights[1].position = r3_vec3_make(-1.0f, 0.5f, 0.0f);
        c.lights[1].color = r3_vec3_make(1.0f, 0.55f, 0.2f);
        c.lights[1].range = 4.0f;
        r3_clear(&c, r3_rgb565(18, 20, 30));
        r3_mat4 identity = r3_mat4_identity();
        r3_draw_mesh(&c, &floor_mesh, &identity);
        r3_draw_mesh(&c, &fence_mesh, &identity);   /* alpha cut: opaque, writes depth where solid */
        r3_emitter_draw(&c, &fire);                 /* additive: order does not matter */
        r3_emitter_draw(&c, &sparks);
        r3_emitter_draw(&c, &smoke);                /* alpha, sorted, behind the glass */
        r3_draw_mesh(&c, &glass_mesh, &identity);   /* nearest translucent last */
        for (int y = 0; y < SH; y++)
            for (int x = 0; x < SW; x++) rgb_from_565(scene_color[y * SW + x], rgb + ((size_t)y * SW * 3 + (size_t)shot * SW + x) * 3);
    }
    char path[512];
    snprintf(path, sizeof path, "%s/effects_scene.bmp", out);
    save_bmp(path, rgb, SW * 3, SH);
    free(rgb);
    printf("  scene: fire %d, smoke %d, sparks %d particles\n", fire.count, smoke.count, sparks.count);
    CHECK(fire.count > 50 && smoke.count > 30, "the scene has particles");
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_alpha_cut();
    test_alpha_blend();
    test_additive();
    test_depth_order();
    test_no_hue_drift();
    test_sprites();
    test_sprite_extremes();
    test_lowres_sprites();
    test_particles();
    test_loader_materials();
    test_scene(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
