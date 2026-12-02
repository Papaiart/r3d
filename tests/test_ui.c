/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
/*
 * Tests for the immediate-mode UI: glyph pixels, clipping, mouse and keyboard / pad behaviour of every widget,
 * and a screenshot (ui_menu.bmp, ui_font.bmp) to read.
 *
 *   test_ui <output folder>
 */
#include "r3d.h"
#include "r3d_font.h"
#include "r3d_ui.h"
#include "test_util.h"

#define W 320
#define H 200

static uint16_t color[W * H], depth[W * H];
static r3_context ctx;
static r3_ui ui;

static void reset_buffer(void)
{
    r3_init(&ctx, W, H, color, depth, NULL, NULL, 0);
    r3_clear(&ctx, 0x0000);
}

static r3_ui_input mouse(int x, int y, int down)
{
    r3_ui_input in;
    memset(&in, 0, sizeof in);
    in.mouse_x = x;
    in.mouse_y = y;
    in.mouse_down = down;
    return in;
}

static r3_ui_input key(int which) /* 0 up, 1 down, 2 left, 3 right, 4 activate */
{
    r3_ui_input in = mouse(-100, -100, 0);
    int *keys[5] = { &in.up, &in.down, &in.left, &in.right, &in.activate };
    *keys[which] = 1;
    return in;
}

static void test_glyphs(void)
{
    reset_buffer();
    r3_ui_init(&ui, &ctx, 1);
    ui.style.text_shadow = 0xFFFF; /* same as the colour below: no shadow */
    r3_ui_text(&ui, 10, 20, 0xFFFF, "A");
    const uint8_t *rows = r3_font_rows['A' - R3_FONT_FIRST];
    int exact = 1;
    for (int y = -1; y < R3_FONT_HEIGHT + 2; y++)
        for (int x = -1; x < 7; x++) {
            int ink = y >= 0 && y < R3_FONT_HEIGHT && x >= 0 && x < 5 && (rows[y] & (0x10 >> x));
            exact &= (color[(20 + y) * W + 10 + x] == 0xFFFF) == (ink != 0);
        }
    CHECK(exact, "'A' drawn exactly as the font says, nothing around it");

    reset_buffer();
    r3_ui_init(&ui, &ctx, 3);
    ui.style.text_shadow = 0xFFFF;
    r3_ui_text(&ui, 0, 0, 0xFFFF, "A");
    int scaled = 1;
    for (int y = 0; y < R3_FONT_HEIGHT * 3; y++)
        for (int x = 0; x < 15; x++) scaled &= (color[y * W + x] == 0xFFFF) == ((rows[y / 3] & (0x10 >> (x / 3))) != 0);
    CHECK(scaled, "scale 3: every font pixel is a 3x3 block");

    CHECK(r3_ui_text_width(&ui, "Hello") == (5 * 6 - 1) * 3, "text width (%d)", r3_ui_text_width(&ui, "Hello"));
    CHECK(r3_ui_text_width(&ui, "Play##level2") == r3_ui_text_width(&ui, "Play"), "## suffix is not shown");
    int missing = 1;
    for (int c = R3_FONT_FIRST + 1; c <= R3_FONT_LAST; c++) {
        int ink = 0;
        for (int r = 0; r < R3_FONT_HEIGHT; r++) ink |= r3_font_rows[c - R3_FONT_FIRST][r];
        if (!ink) missing = 0;
    }
    CHECK(missing, "every printable character has ink");
}

static void test_clipping(void)
{
    reset_buffer();
    r3_ui_init(&ui, &ctx, 2);
    int coords[] = { -2147483647 - 1, -100000, -50, -1, 0, 5, W - 3, W, W + 7, 100000, 2147483647 };
    int n = (int)(sizeof coords / sizeof *coords);
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            r3_ui_text(&ui, coords[i], coords[j], 0xFFFF, "Clip me %d", i);
            r3_fill_rect(&ctx, coords[i], coords[j], coords[(i + j) % n], coords[(i * 3 + j) % n], 0x07E0, (uint8_t)(i * 40));
        }
    r3_ui_input in = mouse(0, 0, 0);
    r3_ui_begin(&ui, &in);
    r3_ui_panel_begin(&ui, "Off the edge", W - 40, H - 30, 200, 0);
    r3_ui_button(&ui, "A button that does not fit");
    r3_ui_slider(&ui, "Slider", &(float){ 0.5f }, 0.0f, 1.0f);
    r3_ui_end(&ui);
    CHECK(1, "drawing past every edge stays inside the buffer (run under AddressSanitizer)");
}

/* A panel with two buttons, a checkbox and a slider, as a game would build it each frame. */
typedef struct { int start, quit, shadows; float volume; int changed_check, changed_slider; } menu_result;
static int shadows_value;
static float volume_value;

static menu_result run_menu(r3_ui_input in)
{
    menu_result r;
    memset(&r, 0, sizeof r);
    reset_buffer();
    r3_ui_begin(&ui, &in);
    r3_ui_panel_begin(&ui, "Menu", 20, 20, 160, 0);
    r.start = r3_ui_button(&ui, "Start");
    r.quit = r3_ui_button(&ui, "Quit");
    r.changed_check = r3_ui_checkbox(&ui, "Shadows", &shadows_value);
    r.changed_slider = r3_ui_slider(&ui, "Volume", &volume_value, 0.0f, 10.0f);
    r3_ui_panel_end(&ui);
    r3_ui_end(&ui);
    r.shadows = shadows_value;
    r.volume = volume_value;
    return r;
}

/* Rows (scale 1): a cell is 9 high plus 2 padding above and below = 13; the title row, 4 of spacing, then each
   widget 13 high with 2 between, from y = 20 + 13 + 4 = 37. x runs from 22 to 177. ROWn is a row's middle. */
enum { TOP = 37, ROW_STEP = 15, ROW0 = TOP + 6, ROW1 = TOP + ROW_STEP + 6, ROW2 = TOP + 2 * ROW_STEP + 6,
       ROW3 = TOP + 3 * ROW_STEP + 6, LEFT = 22, RIGHT = 177 };

static void test_mouse(void)
{
    r3_ui_init(&ui, &ctx, 1);
    shadows_value = 0;
    volume_value = 5.0f;
    run_menu(mouse(0, 0, 0));
    menu_result r = run_menu(mouse(100, ROW0, 1));
    CHECK(!r.start, "press alone is no click");
    r = run_menu(mouse(101, ROW0, 0));
    CHECK(r.start && !r.quit, "release on the button clicks it");
    r = run_menu(mouse(100, ROW1, 1));
    r = run_menu(mouse(100, ROW0, 0));
    CHECK(!r.start && !r.quit, "released over another button: neither");
    r = run_menu(mouse(5, 5, 1));
    r = run_menu(mouse(100, ROW1, 0));
    CHECK(!r.quit, "pressed outside, released on it: no click");

    r = run_menu(mouse(60, ROW2, 1));
    r = run_menu(mouse(60, ROW2, 0));
    CHECK(r.shadows == 1 && r.changed_check, "checkbox click turns it on");
    r = run_menu(mouse(60, ROW2, 1));
    r = run_menu(mouse(60, ROW2, 0));
    CHECK(r.shadows == 0, "and off");

    r = run_menu(mouse(LEFT, ROW3, 1));
    CHECK(close_to(r.volume, 0.0f, 1e-4f) && r.changed_slider, "slider at its left edge is the minimum (%g)", r.volume);
    r = run_menu(mouse(RIGHT, ROW3, 1));
    CHECK(close_to(r.volume, 10.0f, 1e-4f), "dragged to the right edge: maximum (%g)", r.volume);
    r = run_menu(mouse(300, ROW0, 1));
    CHECK(close_to(r.volume, 10.0f, 1e-4f), "dragging past the end clamps (%g)", r.volume);
    r = run_menu(mouse((LEFT + RIGHT) / 2, ROW3 + 50, 1));
    CHECK(close_to(r.volume, 5.0f, 0.05f), "the slider follows the mouse while held, off its row too (%g)", r.volume);
    r = run_menu(mouse((LEFT + RIGHT) / 2, ROW3, 0));
    r = run_menu(mouse(LEFT, ROW0, 0));
    CHECK(close_to(r.volume, 5.0f, 0.05f), "released: moving the mouse no longer changes it");
}

static void test_keys(void)
{
    r3_ui_init(&ui, &ctx, 1);
    shadows_value = 0;
    volume_value = 5.0f;
    run_menu(mouse(-100, -100, 0)); /* the UI learns there are four focusable widgets */
    run_menu(key(1));               /* focus: Start */
    menu_result r = run_menu(key(1)); /* focus: Quit */
    CHECK(!r.quit, "moving the focus does not press");
    r = run_menu(key(4));
    CHECK(r.quit && !r.start, "activate presses the focused button");
    run_menu(key(1));               /* Shadows */
    r = run_menu(key(3));
    CHECK(r.shadows == 1, "right turns the focused checkbox on");
    r = run_menu(key(2));
    CHECK(r.shadows == 0, "left turns it off");
    run_menu(key(1));               /* Volume */
    r = run_menu(key(3));
    CHECK(close_to(r.volume, 5.5f, 1e-4f), "right on a slider: +5%% of its range (%g)", r.volume);
    run_menu(key(1));               /* wraps to Start */
    r = run_menu(key(4));
    CHECK(r.start, "down from the last widget wraps to the first");
    run_menu(key(0));               /* up from Start wraps to Volume */
    r = run_menu(key(2));
    CHECK(close_to(r.volume, 5.0f, 1e-4f), "up from the first wraps to the last (%g)", r.volume);
    /* the focus frame shows while navigating with keys */
    int frame = 0;
    for (int x = 18; x < 182; x++) frame |= color[(ROW3 - 7) * W + x] == ui.style.focus;
    CHECK(frame, "the focused widget is framed");
}

static void test_same_labels(void)
{
    r3_ui_init(&ui, &ctx, 1);
    int got[2] = { 0, 0 };
    for (int f = 0; f < 3; f++) {
        r3_ui_input in = mouse(100, ROW1, f == 1);
        reset_buffer();
        r3_ui_begin(&ui, &in);
        r3_ui_panel_begin(&ui, "Levels", 20, 20, 160, 0);
        got[0] |= r3_ui_button(&ui, "Play##1");
        got[1] |= r3_ui_button(&ui, "Play##2");
        r3_ui_end(&ui);
    }
    CHECK(!got[0] && got[1], "two \"Play\" buttons told apart by their ## suffix");
}

static void test_panel_height(void)
{
    r3_ui_init(&ui, &ctx, 1);
    ui.style.panel_alpha = 255;
    run_menu(mouse(0, 0, 0)); /* first frame: height unknown */
    run_menu(mouse(0, 0, 0));
    /* the slider's row ends at 82 + 13 = 95; with spacing after it and below it the panel ends at 98 */
    CHECK(color[97 * W + 100] == ui.style.panel, "panel background under the last widget");
    CHECK(color[98 * W + 100] == ui.style.border, "border at its measured bottom");
    CHECK(color[99 * W + 100] == 0x0000, "nothing below the panel");
}

/* ---- screenshots ---- */

static void test_screenshots(const char *out)
{
    static uint8_t rgb[W * H * 3];
    char path[512];

    /* every glyph at scale 2 */
    reset_buffer();
    r3_clear(&ctx, r3_rgb565(24, 28, 40));
    r3_ui_init(&ui, &ctx, 2);
    char line[33];
    for (int row = 0; row < 3; row++) {
        int n = 0;
        for (int c = R3_FONT_FIRST + row * 32; c <= R3_FONT_LAST && n < 32; c++) line[n++] = (char)c;
        line[n] = '\0';
        r3_ui_text(&ui, 4, 8 + row * 20, ui.style.text, "%s", line);
    }
    r3_ui_text(&ui, 4, 80, r3_rgb565(255, 220, 120), "The quick brown fox jumps");
    r3_ui_text(&ui, 4, 100, r3_rgb565(140, 220, 255), "over the lazy dog. 0123456789");
    ui.scale = 1;
    r3_ui_text(&ui, 4, 130, ui.style.text, "Scale 1: Sphinx of black quartz, judge my vow! {[(<>)]} #$%%&*+-=/\\|~^_`@");
    ui.scale = 3;
    r3_ui_text(&ui, 4, 150, r3_rgb565(255, 255, 255), "Scale 3: R3D");
    for (int i = 0; i < W * H; i++) rgb_from_565(color[i], rgb + i * 3);
    snprintf(path, sizeof path, "%s/ui_font.bmp", out);
    save_bmp(path, rgb, W, H);

    /* a menu over a 3D-looking background, focus on the slider, HUD text */
    r3_ui_init(&ui, &ctx, 1);
    shadows_value = 1;
    volume_value = 6.5f;
    int keys[] = { -1, 1, 1, 1, 1 };
    for (int f = 0; f < 5; f++) {
        r3_ui_input in = keys[f] < 0 ? mouse(-1, -1, 0) : key(keys[f]);
        for (int y = 0; y < H; y++)
            for (int x = 0; x < W; x++) color[y * W + x] = r3_rgb565(30 + y / 3, 40 + x / 8, 70 + ((x / 16 + y / 16) & 1) * 30);
        r3_ui_begin(&ui, &in);
        r3_ui_panel_begin(&ui, "Options", 20, 20, 170, 0);
        r3_ui_label(&ui, "Graphics");
        r3_ui_button(&ui, "Resume");
        r3_ui_checkbox(&ui, "Shadows", &shadows_value);
        r3_ui_slider(&ui, "Volume", &volume_value, 0.0f, 10.0f);
        r3_ui_separator(&ui);
        r3_ui_label(&ui, "Loading level");
        r3_ui_progress(&ui, 0.62f);
        r3_ui_button(&ui, "Quit");
        r3_ui_panel_end(&ui);
        r3_ui_text(&ui, 220, 6, r3_rgb565(255, 230, 90), "60 fps");
        r3_ui_text(&ui, 220, 18, r3_rgb565(120, 255, 140), "HP 87/100");
        r3_ui_end(&ui);
    }
    for (int i = 0; i < W * H; i++) rgb_from_565(color[i], rgb + i * 3);
    snprintf(path, sizeof path, "%s/ui_menu.bmp", out);
    save_bmp(path, rgb, W, H);
}

int main(int argc, char **argv)
{
    const char *out = argc > 1 ? argv[1] : ".";
    test_glyphs();
    test_clipping();
    test_mouse();
    test_keys();
    test_same_labels();
    test_panel_height();
    test_screenshots(out);
    printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
