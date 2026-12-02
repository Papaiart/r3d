/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_BMP_H
#define R3D_BMP_H

/* Header-only helpers for the tests and examples: turning RGB565 into 24-bit BMP files. Not part of the engine,
   which does no I/O. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static void rgb_from_565(uint16_t c, uint8_t *out)
{
    out[0] = (uint8_t)((c >> 11) << 3);
    out[1] = (uint8_t)(((c >> 5) & 63) << 2);
    out[2] = (uint8_t)((c & 31) << 3);
}

/* 24-bit BMP from top-down RGB rows. Returns 0 when the file cannot be written. */
static int save_bmp(const char *path, const uint8_t *rgb, int width, int height)
{
    FILE *file = fopen(path, "wb");
    if (!file) return 0;
    int row = (width * 3 + 3) & ~3;
    uint32_t size = 54u + (uint32_t)row * (uint32_t)height;
    uint8_t header[54] = { 'B', 'M' };
    header[2] = (uint8_t)size; header[3] = (uint8_t)(size >> 8); header[4] = (uint8_t)(size >> 16); header[5] = (uint8_t)(size >> 24);
    header[10] = 54; header[14] = 40;
    header[18] = (uint8_t)width; header[19] = (uint8_t)(width >> 8);
    header[22] = (uint8_t)height; header[23] = (uint8_t)(height >> 8);
    header[26] = 1; header[28] = 24;
    fwrite(header, 1, 54, file);
    uint8_t *line = (uint8_t *)calloc((size_t)row, 1);
    for (int y = height - 1; y >= 0; y--) {
        for (int x = 0; x < width; x++) {
            const uint8_t *p = rgb + ((size_t)y * width + x) * 3;
            line[x * 3] = p[2]; line[x * 3 + 1] = p[1]; line[x * 3 + 2] = p[0];
        }
        fwrite(line, 1, (size_t)row, file);
    }
    free(line);
    return fclose(file) == 0;
}

/* Writes a whole RGB565 buffer as a BMP. */
static int save_bmp_565(const char *path, const uint16_t *pixels, int width, int height)
{
    uint8_t *rgb = (uint8_t *)malloc((size_t)width * height * 3);
    if (!rgb) return 0;
    for (int i = 0; i < width * height; i++) rgb_from_565(pixels[i], rgb + (size_t)i * 3);
    int ok = save_bmp(path, rgb, width, height);
    free(rgb);
    return ok;
}

#endif
