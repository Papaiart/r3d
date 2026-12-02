/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d_ui.h"
#include "r3d_font.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define CELL_WIDTH 6  /* font pixels per character, spacing included */
#define CELL_HEIGHT 9

void r3_ui_init(r3_ui *ui, r3_context *ctx, int scale)
{
    memset(ui, 0, sizeof *ui);
    ui->ctx = ctx;
    ui->scale = scale > 0 ? scale : 1;
    ui->focus = -1;
    r3_ui_style *s = &ui->style;
    s->text = r3_rgb565(230, 232, 238);
    s->text_dim = r3_rgb565(150, 155, 170);
    s->title_text = r3_rgb565(255, 255, 255);
    s->text_shadow = r3_rgb565(0, 0, 0);
    s->panel = r3_rgb565(24, 28, 40);
    s->title = r3_rgb565(52, 72, 120);
    s->border = r3_rgb565(80, 96, 140);
    s->widget = r3_rgb565(48, 56, 78);
    s->widget_hot = r3_rgb565(66, 78, 108);
    s->widget_held = r3_rgb565(36, 42, 60);
    s->accent = r3_rgb565(90, 150, 240);
    s->focus = r3_rgb565(255, 200, 80);
    s->panel_alpha = 220;
    s->padding = 2;
    s->spacing = 2;
}

/* ---- text ---- */

/* The visible part of a label: up to a "##" suffix. */
static size_t visible_length(const char *text)
{
    const char *hash = strstr(text, "##");
    return hash ? (size_t)(hash - text) : strlen(text);
}

int r3_ui_text_width(const r3_ui *ui, const char *text)
{
    size_t length = visible_length(text);
    return length ? (int)length * CELL_WIDTH * ui->scale - ui->scale : 0;
}

int r3_ui_line_height(const r3_ui *ui) { return CELL_HEIGHT * ui->scale; }

/* Draws up to `length` characters, stopping before one would cross max_x. Positions are 64-bit so text placed
   anywhere, however far off screen, cannot overflow; only what can be seen reaches r3_fill_rect. */
static void draw_text(r3_ui *ui, int64_t x, int64_t y, uint16_t color, const char *text, size_t length, int64_t max_x)
{
    const int k = ui->scale;
    if (y >= ui->ctx->height || y + CELL_HEIGHT * k <= 0) return;
    for (size_t i = 0; i < length; i++, x += CELL_WIDTH * k) {
        if (x + R3_FONT_WIDTH * k > max_x || x >= ui->ctx->width) return;
        if (x + CELL_WIDTH * k <= 0) continue;
        unsigned char c = (unsigned char)text[i];
        if (c < R3_FONT_FIRST || c > R3_FONT_LAST) c = '?';
        const uint8_t *rows = r3_font_rows[c - R3_FONT_FIRST];
        for (int row = 0; row < R3_FONT_HEIGHT; row++) {
            uint8_t bits = rows[row];
            for (int column = 0; bits && column < R3_FONT_WIDTH; column++) {
                if (!(bits & (0x10 >> column))) continue;
                /* runs of ink as one rectangle */
                int run = 1;
                while (column + run < R3_FONT_WIDTH && (bits & (0x10 >> (column + run)))) run++;
                r3_fill_rect(ui->ctx, (int)(x + column * k), (int)(y + row * k), run * k, k, color, 255);
                column += run - 1;
            }
        }
    }
}

static void draw_text_shadowed(r3_ui *ui, int64_t x, int64_t y, uint16_t color, const char *text, size_t length, int64_t max_x)
{
    if (ui->style.text_shadow != color) draw_text(ui, x + ui->scale, y + ui->scale, ui->style.text_shadow, text, length, max_x + ui->scale);
    draw_text(ui, x, y, color, text, length, max_x);
}

void r3_ui_text(r3_ui *ui, int x, int y, uint16_t color, const char *format, ...)
{
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    draw_text_shadowed(ui, x, y, color, text, strlen(text), (int64_t)ui->ctx->width + 64 * ui->scale);
}

static void outline(r3_ui *ui, int x, int y, int w, int h, uint16_t color)
{
    int k = ui->scale;
    r3_fill_rect(ui->ctx, x, y, w, k, color, 255);
    r3_fill_rect(ui->ctx, x, y + h - k, w, k, color, 255);
    r3_fill_rect(ui->ctx, x, y + k, k, h - 2 * k, color, 255);
    r3_fill_rect(ui->ctx, x + w - k, y + k, k, h - 2 * k, color, 255);
}

/* ---- frame and widgets ---- */

static uint32_t hash_label(uint32_t seed, const char *text)
{
    uint32_t h = seed ^ 2166136261u;
    for (; *text; text++) h = (h ^ (uint8_t)*text) * 16777619u;
    return h ? h : 1;
}

void r3_ui_begin(r3_ui *ui, const r3_ui_input *input)
{
    ui->input = *input;
    ui->mouse_pressed = input->mouse_down && !ui->mouse_was_down;
    ui->mouse_released = !input->mouse_down && ui->mouse_was_down;
    ui->last_focus_count = ui->focus_count;
    ui->focus_count = 0;
    int count = ui->last_focus_count;
    if (count > 0) {
        if (input->down) { ui->focus = ui->focus < 0 ? 0 : (ui->focus + 1) % count; ui->navigating = 1; }
        if (input->up) { ui->focus = ui->focus <= 0 ? count - 1 : ui->focus - 1; ui->navigating = 1; }
        if (ui->focus >= count) ui->focus = count - 1;
    }
    if (input->left || input->right || input->activate) ui->navigating = 1;
}

void r3_ui_end(r3_ui *ui)
{
    if (ui->mouse_released) ui->held = 0;
    ui->mouse_was_down = ui->input.mouse_down;
    if (ui->in_panel) r3_ui_panel_end(ui);
}

typedef struct { int x, y, w, h, hovered, held, clicked, focused; } widget;

static int row_height(const r3_ui *ui) { return (CELL_HEIGHT + 2 * ui->style.padding) * ui->scale; }

/* Takes the next row of the panel and works out what the mouse and the keys do to it. */
static widget place(r3_ui *ui, uint32_t id, int height, int focusable)
{
    widget w;
    memset(&w, 0, sizeof w);
    int pad = ui->style.padding * ui->scale;
    w.x = ui->panel_x + pad;
    w.y = ui->cursor_y;
    w.w = ui->panel_width - 2 * pad;
    w.h = height;
    ui->cursor_y += height + ui->style.spacing * ui->scale;
    if (!focusable) return w;
    int index = ui->focus_count++;
    w.focused = ui->focus == index;
    const r3_ui_input *in = &ui->input;
    w.hovered = in->mouse_x >= w.x && in->mouse_x < w.x + w.w && in->mouse_y >= w.y && in->mouse_y < w.y + w.h;
    if (w.hovered && ui->mouse_pressed) {
        ui->held = id;
        ui->focus = index;
        ui->navigating = 0;
        w.focused = 1;
    }
    w.held = ui->held == id;
    w.clicked = (w.held && ui->mouse_released && w.hovered) || (w.focused && in->activate);
    return w;
}

static void draw_focus(r3_ui *ui, const widget *w)
{
    if (w->focused && ui->navigating) outline(ui, w->x - ui->scale, w->y - ui->scale, w->w + 2 * ui->scale, w->h + 2 * ui->scale, ui->style.focus);
}

void r3_ui_panel_begin(r3_ui *ui, const char *title, int x, int y, int width, int height)
{
    if (ui->in_panel) r3_ui_panel_end(ui);
    ui->in_panel = 1;
    ui->panel_id = hash_label(0x50414E45u, title);
    ui->panel_x = x;
    ui->panel_y = y;
    ui->panel_width = width;
    if (height <= 0)
        for (int i = 0; i < R3_UI_MAX_PANELS; i++)
            if (ui->panel_heights[i].id == ui->panel_id) height = ui->panel_heights[i].height;
    const r3_ui_style *s = &ui->style;
    int k = ui->scale, title_height = row_height(ui);
    if (height > 0) {
        r3_fill_rect(ui->ctx, x, y, width, height, s->panel, s->panel_alpha);
        outline(ui, x, y, width, height, s->border);
    }
    r3_fill_rect(ui->ctx, x, y, width, title_height, s->title, 255);
    size_t length = visible_length(title);
    draw_text(ui, x + s->padding * 2 * k, y + s->padding * k, s->title_text, title, length, x + width - s->padding * k);
    ui->cursor_y = y + title_height + s->spacing * 2 * k;
}

void r3_ui_panel_end(r3_ui *ui)
{
    if (!ui->in_panel) return;
    ui->in_panel = 0;
    int height = ui->cursor_y - ui->panel_y + ui->style.spacing * ui->scale;
    int slot = -1;
    for (int i = 0; i < R3_UI_MAX_PANELS && slot < 0; i++)
        if (ui->panel_heights[i].id == ui->panel_id) slot = i;
    for (int i = 0; i < R3_UI_MAX_PANELS && slot < 0; i++)
        if (ui->panel_heights[i].id == 0) slot = i;
    if (slot < 0) slot = (int)(ui->panel_id % R3_UI_MAX_PANELS); /* table full: take a slot */
    ui->panel_heights[slot].id = ui->panel_id;
    ui->panel_heights[slot].height = height;
}

void r3_ui_label(r3_ui *ui, const char *format, ...)
{
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    widget w = place(ui, 0, CELL_HEIGHT * ui->scale, 0);
    draw_text(ui, w.x, w.y, ui->style.text, text, strlen(text), w.x + w.w);
}

int r3_ui_button(r3_ui *ui, const char *label)
{
    widget w = place(ui, hash_label(ui->panel_id, label), row_height(ui), 1);
    const r3_ui_style *s = &ui->style;
    uint16_t fill = w.held && w.hovered ? s->widget_held : (w.hovered || w.focused) ? s->widget_hot : s->widget;
    r3_fill_rect(ui->ctx, w.x, w.y, w.w, w.h, fill, 255);
    int text_width = r3_ui_text_width(ui, label);
    int tx = w.x + (w.w - text_width) / 2;
    if (tx < w.x + s->padding * ui->scale) tx = w.x + s->padding * ui->scale;
    draw_text(ui, tx, w.y + s->padding * ui->scale, s->text, label, visible_length(label), w.x + w.w);
    draw_focus(ui, &w);
    return w.clicked;
}

int r3_ui_checkbox(r3_ui *ui, const char *label, int *value)
{
    widget w = place(ui, hash_label(ui->panel_id, label), row_height(ui), 1);
    const r3_ui_style *s = &ui->style;
    int k = ui->scale, before = *value != 0;
    if (w.clicked) *value = !before;
    if (w.focused && ui->input.left) *value = 0;
    if (w.focused && ui->input.right) *value = 1;
    int box = w.h;
    r3_fill_rect(ui->ctx, w.x, w.y, box, box, (w.hovered || w.focused) ? s->widget_hot : s->widget, 255);
    if (*value) r3_fill_rect(ui->ctx, w.x + 3 * k, w.y + 3 * k, box - 6 * k, box - 6 * k, s->accent, 255);
    draw_text(ui, w.x + box + 2 * s->padding * k, w.y + s->padding * k, s->text, label, visible_length(label), w.x + w.w);
    draw_focus(ui, &w);
    return (*value != 0) != before;
}

int r3_ui_slider(r3_ui *ui, const char *label, float *value, float min, float max)
{
    widget w = place(ui, hash_label(ui->panel_id, label), row_height(ui), 1);
    const r3_ui_style *s = &ui->style;
    float before = *value, range = max - min;
    if (w.held && ui->input.mouse_down && w.w > 1) {
        float t = (float)(ui->input.mouse_x - w.x) / (float)(w.w - 1);
        *value = min + (t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t) * range;
    }
    if (w.focused && ui->input.left) *value -= range * 0.05f;
    if (w.focused && ui->input.right) *value += range * 0.05f;
    if (min <= max) *value = *value < min ? min : *value > max ? max : *value;
    float t = range != 0.0f ? (*value - min) / range : 0.0f;
    r3_fill_rect(ui->ctx, w.x, w.y, w.w, w.h, (w.hovered || w.focused) ? s->widget_hot : s->widget, 255);
    r3_fill_rect(ui->ctx, w.x, w.y, (int)((float)w.w * (t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t) + 0.5f), w.h, s->accent, 160);
    char text[128];
    snprintf(text, sizeof text, "%.*s: %.2f", (int)visible_length(label), label, (double)*value);
    draw_text(ui, w.x + s->padding * 2 * ui->scale, w.y + s->padding * ui->scale, s->text, text, strlen(text), w.x + w.w);
    draw_focus(ui, &w);
    return *value != before;
}

void r3_ui_progress(r3_ui *ui, float fraction)
{
    widget w = place(ui, 0, (CELL_HEIGHT / 2 + 2) * ui->scale, 0);
    float t = fraction < 0.0f ? 0.0f : fraction > 1.0f ? 1.0f : fraction;
    if (!(fraction == fraction)) t = 0.0f; /* NaN */
    r3_fill_rect(ui->ctx, w.x, w.y, w.w, w.h, ui->style.widget, 255);
    r3_fill_rect(ui->ctx, w.x, w.y, (int)((float)w.w * t + 0.5f), w.h, ui->style.accent, 255);
}

void r3_ui_separator(r3_ui *ui)
{
    widget w = place(ui, 0, ui->scale, 0);
    r3_fill_rect(ui->ctx, w.x, w.y, w.w, w.h, ui->style.border, 255);
}
