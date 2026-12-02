/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_UI_H
#define R3D_UI_H

/*
 * Immediate-mode UI for R3D: text, panels, buttons, checkboxes, sliders and progress bars, drawn into the
 * context's colour buffer after the 3D scene with the built-in 5x7 font (r3d_font.h). Nothing is allocated and
 * nothing is kept per widget: the widgets are called every frame and answer at once.
 *
 *   r3_ui_begin(&ui, &input);
 *   r3_ui_panel_begin(&ui, "Options", 20, 20, 160, 0);
 *   if (r3_ui_button(&ui, "Start")) start_game();
 *   r3_ui_checkbox(&ui, "Shadows", &shadows);
 *   r3_ui_slider(&ui, "Volume", &volume, 0.0f, 1.0f);
 *   r3_ui_panel_end(&ui);
 *   r3_ui_text(&ui, 4, 4, r3_rgb565(255, 255, 0), "%d fps", fps);
 *   r3_ui_end(&ui);
 *
 * Mouse and keyboard / gamepad both work: up and down move the focus from widget to widget, activate presses
 * the focused one, left and right change sliders and checkboxes. A widget is known by its label; two widgets
 * with the same text in one panel tell themselves apart with a suffix that is not shown: "Play##level2".
 */

#include "r3d.h"

typedef struct {
    int mouse_x, mouse_y; /* in buffer pixels */
    int mouse_down;       /* the primary button is held */
    /* keyboard or pad: 1 on the frame the key goes down (the platform layer turns repeats into presses) */
    int up, down, left, right, activate, back;
} r3_ui_input;

typedef struct {
    uint16_t text, text_dim, title_text, text_shadow;
    uint16_t panel, title, border;
    uint16_t widget, widget_hot, widget_held, accent, focus;
    uint8_t panel_alpha; /* 255 = solid panels */
    int padding, spacing; /* in font pixels: multiplied by the scale */
} r3_ui_style;

#define R3_UI_MAX_PANELS 16

typedef struct {
    r3_context *ctx;
    r3_ui_style style;
    int scale; /* font pixel size: 1 = 6 x 8 per character */
    r3_ui_input input;
    int mouse_was_down, mouse_pressed, mouse_released;
    uint32_t held;         /* the widget the mouse went down on, until it comes up */
    int focus;             /* keyboard / pad focus: the widget's place in the frame's order, -1 = none */
    int focus_count, last_focus_count;
    int navigating;        /* the focus frame is drawn once keys or the pad were used */
    /* the panel being filled */
    int in_panel;
    uint32_t panel_id;
    int panel_x, panel_y, panel_width, cursor_y;
    struct { uint32_t id; int height; } panel_heights[R3_UI_MAX_PANELS];
} r3_ui;

void r3_ui_init(r3_ui *ui, r3_context *ctx, int scale);
void r3_ui_begin(r3_ui *ui, const r3_ui_input *input);
void r3_ui_end(r3_ui *ui);

/* height 0 fits the panel to what was in it last frame (so the very first frame draws no background). */
void r3_ui_panel_begin(r3_ui *ui, const char *title, int x, int y, int width, int height);
void r3_ui_panel_end(r3_ui *ui);

/* Widgets go into the open panel, one under the other. */
void r3_ui_label(r3_ui *ui, const char *format, ...);
int r3_ui_button(r3_ui *ui, const char *label);                    /* 1 when pressed */
int r3_ui_checkbox(r3_ui *ui, const char *label, int *value);      /* 1 when changed */
int r3_ui_slider(r3_ui *ui, const char *label, float *value, float min, float max); /* 1 when changed */
void r3_ui_progress(r3_ui *ui, float fraction);
void r3_ui_separator(r3_ui *ui);

/* Free text anywhere (HUD), with a one-pixel shadow when style.text_shadow differs from the colour. */
void r3_ui_text(r3_ui *ui, int x, int y, uint16_t color, const char *format, ...);
int r3_ui_text_width(const r3_ui *ui, const char *text);
int r3_ui_line_height(const r3_ui *ui);

#endif
