#ifndef R3D_H
#define R3D_H

#include <stdint.h>

#define R3_MAX_LIGHTS 8
#define R3_SPAN_LENGTH 16

typedef struct { float x, y, z; } r3_vec3;
typedef struct { float m[16]; } r3_mat4;

typedef struct {
    const uint16_t *texels;
    uint8_t width_bits, height_bits;
} r3_texture;

typedef struct {
    r3_vec3 position, normal;
    float u, v, lightmap_u, lightmap_v;
} r3_vertex;

typedef struct {
    const r3_vertex *vertices;
    const uint16_t *indices;
    int32_t *adjacency;
    int vertex_count, triangle_count;
    const r3_texture *texture, *lightmap;
} r3_mesh;

typedef enum { R3_LIGHT_DIRECTIONAL, R3_LIGHT_POINT } r3_light_type;

typedef struct {
    r3_light_type type;
    r3_vec3 position, direction, color;
    float range;
} r3_light;

typedef struct {
    float x, y, w, u, v, lightmap_u, lightmap_v, r, g, b;
    uint8_t outcode;
} r3_clip_vertex;

typedef struct {
    int width, height;
    float half_width, half_height;
    uint16_t *color;
    uint16_t *depth;
    uint8_t *stencil;
    r3_clip_vertex *scratch;
    int scratch_capacity;
    r3_mat4 view;
    float projection_x, projection_y, near_plane, depth_scale;
    r3_vec3 ambient;
    r3_light lights[R3_MAX_LIGHTS];
    int light_count;
    int shadow_brightness;
} r3_context;

r3_vec3 r3_vec3_make(float x, float y, float z);
r3_vec3 r3_vec3_normalize(r3_vec3 v);

r3_mat4 r3_mat4_identity(void);
r3_mat4 r3_mat4_multiply(const r3_mat4 *a, const r3_mat4 *b);
r3_mat4 r3_mat4_translation(float x, float y, float z);
r3_mat4 r3_mat4_scale(float x, float y, float z);
r3_mat4 r3_mat4_rotation_x(float radians);
r3_mat4 r3_mat4_rotation_y(float radians);
r3_mat4 r3_mat4_rotation_z(float radians);
r3_mat4 r3_mat4_look_at(r3_vec3 eye, r3_vec3 target, r3_vec3 up);
r3_mat4 r3_mat4_inverse_affine(const r3_mat4 *m);

uint16_t r3_rgb565(int r, int g, int b);

void r3_init(r3_context *ctx, int width, int height, uint16_t *color, uint16_t *depth, uint8_t *stencil,
             r3_clip_vertex *scratch, int scratch_capacity);
void r3_set_camera(r3_context *ctx, const r3_mat4 *view, float vertical_fov_radians, float near_plane);
void r3_clear(r3_context *ctx, uint16_t clear_color);

void r3_mesh_build_adjacency(r3_mesh *mesh, int32_t *adjacency);
void r3_draw_mesh(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model);
void r3_draw_shadow_volume(r3_context *ctx, const r3_mesh *mesh, const r3_mat4 *model, const r3_light *light, float extrusion);
void r3_apply_shadows(r3_context *ctx);

#endif
