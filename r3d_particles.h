/*
 * R3D render engine - https://github.com/Papaiart/r3d
 * Copyright (c) 2026 PapaiArt. SPDX-License-Identifier: BSD-2-Clause (see LICENSE)
 */
#ifndef R3D_PARTICLES_H
#define R3D_PARTICLES_H

/*
 * Particle emitters for R3D: spawning, motion and drawing as sprites. Like the renderer it allocates nothing:
 * the caller hands over the particle and sprite arrays. Deterministic for a given seed and sequence of time steps.
 *
 *   static r3_particle fire_particles[256];
 *   static r3_sprite fire_sprites[256];
 *   r3_emitter fire;
 *   r3_emitter_init(&fire, &desc, fire_particles, fire_sprites, 256, 1234);
 *   ...each frame: r3_emitter_update(&fire, dt); ... after the opaque scene: r3_emitter_draw(&ctx, &fire);
 */

#include "r3d.h"

typedef struct {
    r3_vec3 position, velocity;
    float age, life;  /* seconds */
    float depth;      /* view distance, filled in by r3_emitter_draw for sorting */
} r3_particle;

typedef struct {
    /* where and how many */
    float rate;                /* particles per second while emitting; 0 = only r3_emitter_burst */
    r3_vec3 position;          /* emitter centre, world space */
    r3_vec3 position_spread;   /* half size of the box particles start in */
    /* how they leave */
    r3_vec3 direction;         /* main direction (need not be normalized) */
    float spread;              /* cone half angle in radians; 3.1416 or more = every direction */
    float speed_min, speed_max;
    float life_min, life_max;  /* seconds */
    /* how they move */
    r3_vec3 gravity;           /* acceleration, units per second squared */
    float drag;                /* fraction of the speed lost per second (0 = none) */
    /* how they look, from birth to death (linear) */
    float size_start, size_end;      /* world units */
    r3_vec3 color_start, color_end;  /* 0..1 */
    float alpha_start, alpha_end;    /* 0..1 */
    const r3_texture *texture;       /* NULL = solid squares; see r3_particle_disc */
    r3_blend blend;                  /* ADD for fire and sparks, ALPHA for smoke and dust */
    uint8_t alpha_cut;
} r3_emitter_desc;

typedef struct {
    r3_emitter_desc desc;  /* may be changed at any time, e.g. to move the emitter */
    r3_particle *particles;
    r3_sprite *sprites;
    int capacity, count;
    int emitting;          /* 1 after init; 0 stops the continuous rate (bursts still work) */
    float spawn_debt;
    uint32_t random;
} r3_emitter;

void r3_emitter_init(r3_emitter *emitter, const r3_emitter_desc *desc, r3_particle *particles, r3_sprite *sprites,
                     int capacity, uint32_t seed);
/* Spawns up to `count` particles at once (as many as there is room for). */
void r3_emitter_burst(r3_emitter *emitter, int count);
/* Ages, moves and spawns. Large steps are split so motion stays stable. */
void r3_emitter_update(r3_emitter *emitter, float seconds);
/* Draws the living particles; ALPHA emitters are sorted far to near first. */
void r3_emitter_draw(r3_context *ctx, r3_emitter *emitter);
/* r3_emitter_draw in two steps, for drawing in bands on several threads (see r3_set_band): prepare sorts the
   particles (ALPHA) and builds the sprites once per frame, draw_prepared only reads them. */
void r3_emitter_prepare(const r3_context *ctx, r3_emitter *emitter);
void r3_emitter_draw_prepared(r3_context *ctx, const r3_emitter *emitter);
/* The same through r3_draw_sprites_lowres: smoke and dust at half resolution, for a quarter of the pixels. buffer
   holds R3_LOWRES_SPRITE_BUFFER(width, height) uint16_t; with bands, one for each thread. */
void r3_emitter_draw_lowres(r3_context *ctx, r3_emitter *emitter, uint16_t *buffer);
void r3_emitter_draw_prepared_lowres(r3_context *ctx, const r3_emitter *emitter, uint16_t *buffer);

/* Fills a soft round sprite texture: white texels, alpha falling off from the centre (texels and alpha hold
   1 << (2 * size_bits) entries). hardness 0 = smooth to the edge, 1 = a hard disc. */
void r3_particle_disc(r3_texture *texture, uint16_t *texels, uint8_t *alpha, int size_bits, float hardness);

#endif
