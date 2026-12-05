/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#include "r3d_particles.h"
#include <math.h>
#include <string.h>

#define MAX_STEP (1.0f / 30.0f)
#define PI 3.14159265358979f

static float random_unit(r3_emitter *e) /* [0, 1) */
{
    uint32_t x = e->random;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    e->random = x;
    return (float)(x >> 8) * (1.0f / 16777216.0f);
}

static float mix(float a, float b, float t) { return a + (b - a) * t; }

static r3_vec3 cross3(r3_vec3 a, r3_vec3 b)
{
    return r3_vec3_make(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

void r3_emitter_init(r3_emitter *emitter, const r3_emitter_desc *desc, r3_particle *particles, r3_sprite *sprites,
                     int capacity, uint32_t seed)
{
    memset(emitter, 0, sizeof *emitter);
    emitter->desc = *desc;
    emitter->particles = particles;
    emitter->sprites = sprites;
    emitter->capacity = capacity > 0 ? capacity : 0;
    emitter->emitting = 1;
    emitter->random = seed ? seed : 0x9E3779B9u;
}

static void spawn(r3_emitter *e)
{
    if (e->count >= e->capacity) return;
    const r3_emitter_desc *d = &e->desc;
    r3_particle *p = &e->particles[e->count++];
    p->position = r3_vec3_make(d->position.x + (random_unit(e) * 2.0f - 1.0f) * d->position_spread.x,
                               d->position.y + (random_unit(e) * 2.0f - 1.0f) * d->position_spread.y,
                               d->position.z + (random_unit(e) * 2.0f - 1.0f) * d->position_spread.z);

    /* a direction inside the cone, uniform over its cap of the sphere */
    r3_vec3 axis = r3_vec3_normalize(d->direction);
    if (axis.x == 0.0f && axis.y == 0.0f && axis.z == 0.0f) axis = r3_vec3_make(0.0f, 1.0f, 0.0f);
    r3_vec3 helper = fabsf(axis.y) < 0.99f ? r3_vec3_make(0.0f, 1.0f, 0.0f) : r3_vec3_make(1.0f, 0.0f, 0.0f);
    r3_vec3 tangent = r3_vec3_normalize(cross3(helper, axis)), bitangent = cross3(axis, tangent);
    float cos_max = cosf(d->spread < PI ? (d->spread > 0.0f ? d->spread : 0.0f) : PI);
    float cos_theta = 1.0f - random_unit(e) * (1.0f - cos_max);
    float sin_theta = sqrtf(1.0f - cos_theta * cos_theta > 0.0f ? 1.0f - cos_theta * cos_theta : 0.0f);
    float phi = 2.0f * PI * random_unit(e);
    float c = cosf(phi) * sin_theta, s = sinf(phi) * sin_theta;
    float speed = mix(d->speed_min, d->speed_max, random_unit(e));
    p->velocity = r3_vec3_make((axis.x * cos_theta + tangent.x * c + bitangent.x * s) * speed,
                               (axis.y * cos_theta + tangent.y * c + bitangent.y * s) * speed,
                               (axis.z * cos_theta + tangent.z * c + bitangent.z * s) * speed);
    p->age = 0.0f;
    p->life = mix(d->life_min, d->life_max, random_unit(e));
    p->depth = 0.0f;
    if (!(p->life > 0.0f)) e->count--; /* a particle that never lives */
}

void r3_emitter_burst(r3_emitter *emitter, int count)
{
    for (int i = 0; i < count && emitter->count < emitter->capacity; i++) spawn(emitter);
}

void r3_emitter_update(r3_emitter *emitter, float seconds)
{
    if (!(seconds > 0.0f)) return;
    if (seconds > 10.0f) seconds = 10.0f; /* after a stall: not hours of catching up */
    const r3_emitter_desc *d = &emitter->desc;
    while (seconds > 0.0f) {
        float step = seconds < MAX_STEP ? seconds : MAX_STEP;
        seconds -= step;
        float damping = 1.0f / (1.0f + (d->drag > 0.0f ? d->drag : 0.0f) * step);
        for (int i = 0; i < emitter->count;) {
            r3_particle *p = &emitter->particles[i];
            p->age += step;
            if (p->age >= p->life) { /* unordered pool: the last one takes its place */
                *p = emitter->particles[--emitter->count];
                continue;
            }
            /* semi-implicit Euler: velocity first, then position with the new velocity */
            p->velocity.x = (p->velocity.x + d->gravity.x * step) * damping;
            p->velocity.y = (p->velocity.y + d->gravity.y * step) * damping;
            p->velocity.z = (p->velocity.z + d->gravity.z * step) * damping;
            p->position.x += p->velocity.x * step;
            p->position.y += p->velocity.y * step;
            p->position.z += p->velocity.z * step;
            i++;
        }
        if (emitter->emitting && d->rate > 0.0f) {
            emitter->spawn_debt += d->rate * step;
            while (emitter->spawn_debt >= 1.0f && emitter->count < emitter->capacity) {
                spawn(emitter);
                emitter->spawn_debt -= 1.0f;
            }
            if (emitter->spawn_debt > 1.0f) emitter->spawn_debt = 1.0f; /* full: do not save up a flood */
        }
    }
}

static uint8_t to_byte(float value)
{
    value *= 255.0f;
    return (uint8_t)(value <= 0.0f ? 0 : value >= 255.0f ? 255 : (int)(value + 0.5f));
}

void r3_emitter_prepare(const r3_context *ctx, r3_emitter *emitter)
{
    const r3_emitter_desc *d = &emitter->desc;
    const float *v = ctx->view.m;
    r3_particle *particles = emitter->particles;
    int count = emitter->count;
    if (!count) return;
    if (d->blend == R3_BLEND_ALPHA) {
        for (int i = 0; i < count; i++) {
            r3_vec3 p = particles[i].position;
            particles[i].depth = -(v[2] * p.x + v[6] * p.y + v[10] * p.z + v[14]);
        }
        /* insertion sort, far to near: the order barely changes between frames, so this is close to linear */
        for (int i = 1; i < count; i++) {
            r3_particle item = particles[i];
            int j = i - 1;
            while (j >= 0 && particles[j].depth < item.depth) { particles[j + 1] = particles[j]; j--; }
            particles[j + 1] = item;
        }
    }
    for (int i = 0; i < count; i++) {
        const r3_particle *p = &particles[i];
        float t = p->age / p->life;
        r3_sprite *s = &emitter->sprites[i];
        s->position = p->position;
        s->size = mix(d->size_start, d->size_end, t);
        s->r = to_byte(mix(d->color_start.x, d->color_end.x, t));
        s->g = to_byte(mix(d->color_start.y, d->color_end.y, t));
        s->b = to_byte(mix(d->color_start.z, d->color_end.z, t));
        s->a = to_byte(mix(d->alpha_start, d->alpha_end, t));
    }
}

void r3_emitter_draw_prepared(r3_context *ctx, const r3_emitter *emitter)
{
    const r3_emitter_desc *d = &emitter->desc;
    if (emitter->count) r3_draw_sprites(ctx, emitter->sprites, emitter->count, d->texture, d->blend, d->alpha_cut);
}

void r3_emitter_draw(r3_context *ctx, r3_emitter *emitter)
{
    r3_emitter_prepare(ctx, emitter);
    r3_emitter_draw_prepared(ctx, emitter);
}

void r3_emitter_draw_prepared_lowres(r3_context *ctx, const r3_emitter *emitter, uint16_t *buffer)
{
    const r3_emitter_desc *d = &emitter->desc;
    if (emitter->count)
        r3_draw_sprites_lowres(ctx, emitter->sprites, emitter->count, d->texture, d->blend, d->alpha_cut, buffer);
}

void r3_emitter_draw_lowres(r3_context *ctx, r3_emitter *emitter, uint16_t *buffer)
{
    r3_emitter_prepare(ctx, emitter);
    r3_emitter_draw_prepared_lowres(ctx, emitter, buffer);
}

void r3_particle_disc(r3_texture *texture, uint16_t *texels, uint8_t *alpha, int size_bits, float hardness)
{
    int size = 1 << size_bits;
    float soft = 1.0f - (hardness < 0.0f ? 0.0f : hardness > 1.0f ? 1.0f : hardness);
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            float dx = ((float)x + 0.5f) / (float)size * 2.0f - 1.0f, dy = ((float)y + 0.5f) / (float)size * 2.0f - 1.0f;
            float a = 1.0f - sqrtf(dx * dx + dy * dy);       /* 1 in the centre, 0 at the rim */
            a = soft > 0.0f ? a / soft : (a > 0.0f ? 1.0f : 0.0f);
            a = a <= 0.0f ? 0.0f : a >= 1.0f ? 1.0f : a * a * (3.0f - 2.0f * a);
            texels[y * size + x] = 0xFFFF;
            alpha[y * size + x] = (uint8_t)(a * 255.0f + 0.5f);
        }
    texture->texels = texels;
    texture->alpha = alpha;
    texture->width_bits = texture->height_bits = (uint8_t)size_bits;
    texture->mip_levels = 0;
}
