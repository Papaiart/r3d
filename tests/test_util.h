#ifndef R3D_TEST_UTIL_H
#define R3D_TEST_UTIL_H

/* Shared by the test programs: checks, file reading and BMP output. Header-only: each test is one program. */

#include "r3d.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;

static void check(int ok, const char *file, int line, const char *format, ...)
{
    checks++;
    if (ok) return;
    failures++;
    va_list args;
    va_start(args, format);
    printf("FAIL %s:%d: ", file, line);
    vprintf(format, args);
    printf("\n");
    va_end(args);
}
#define CHECK(cond, ...) check((cond) != 0, __FILE__, __LINE__, __VA_ARGS__)

static int close_to(float a, float b, float eps) { return fabsf(a - b) <= eps; }
static int vec_close(r3_vec3 a, r3_vec3 b, float eps)
{
    return close_to(a.x, b.x, eps) && close_to(a.y, b.y, eps) && close_to(a.z, b.z, eps);
}

static char *read_file(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    fseek(file, 0, SEEK_END);
    long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    char *data = (char *)malloc((size_t)length + 1);
    if (data && fread(data, 1, (size_t)length, file) != (size_t)length) { free(data); data = NULL; }
    fclose(file);
    if (data) { data[length] = '\0'; *size = (size_t)length; }
    return data;
}

static void rgb_from_565(uint16_t c, uint8_t *out)
{
    out[0] = (uint8_t)((c >> 11) << 3);
    out[1] = (uint8_t)(((c >> 5) & 63) << 2);
    out[2] = (uint8_t)((c & 31) << 3);
}

/* 24-bit BMP from top-down RGB rows. */
static void save_bmp(const char *path, const uint8_t *rgb, int width, int height)
{
    FILE *file = fopen(path, "wb");
    if (!file) return;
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
    fclose(file);
}

#endif
