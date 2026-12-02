/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_TEST_UTIL_H
#define R3D_TEST_UTIL_H

/* Shared by the test programs: checks and file reading (BMP output is in support/r3d_bmp.h). Header-only:
   each test is one program. */

#include "r3d.h"
#include "../support/r3d_bmp.h"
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

#endif
