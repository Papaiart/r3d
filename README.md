# R3D

A portable software rasterizer in C99: perspective-correct textured triangles with lightmaps, per-vertex
lighting (8 directional or point lights), a 16-bit depth buffer, stencil shadow volumes, alpha cut, translucent
and additive blending, sprites and particle emitters, drawn into an RGB565 buffer the caller owns. The renderer allocates nothing and does no I/O, so it runs from desktop PCs
to microcontrollers and old consoles ([docs/platforms.md](docs/platforms.md)).

Beside it, optional loaders for **Wavefront OBJ + MTL**, **Quake `.map`** brushes and **IQM** models with
skeletal animation ([r3d_model.h](r3d_model.h)).

It started inside [PapaiArt-Tools](https://github.com/Papaiart/PapaiArt-Tools) and was split out so any
project can take it as a submodule.

## Files

| File | What it is |
|---|---|
| `r3d.h`, `r3d.c` | The renderer (`r3d::r3d`) |
| `r3d_particles.h`, `r3d_particles.c` | Particle emitters drawn as sprites (part of `r3d::r3d`, allocation-free) |
| `r3d_model.h`, `r3d_model.c`, `r3d_obj.c`, `r3d_map.c`, `r3d_iqm.c` | The loaders and skinning (`r3d::model`); `r3d_model_internal.h` is private to them |
| `demo.c` | A benchmark scene: a lightmapped floor, two cubes, shadow volumes; prints ms/frame |
| `tests/test_models.c` | Loader tests, renders and fuzzing; `tests/assets` holds the real exporter files they use |
| `tests/test_effects.c` | Blending, sprite and particle tests with hand-worked pixel values, and a scene render |

No build system is needed: the files can be dropped into any project. CMake is there for convenience.

## Build

```bash
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

The test writes BMP renders to `build/test_output`. To check the IQM conventions against a file the real
exporter wrote, download `mrfixit.iqm` from the [IQM repository](https://github.com/lsalzman/iqm/tree/master/demo)
and configure with `-DR3D_TEST_IQM=path/to/mrfixit.iqm`.

As a submodule:

```cmake
add_subdirectory(r3d)
target_link_libraries(my_game PRIVATE r3d::model)   # or r3d::r3d for the renderer alone
```

## Drawing

```c
static uint16_t color[320 * 240], depth[320 * 240];
static uint8_t stencil[320 * 240];
static r3_clip_vertex scratch[4096];               /* at least the largest mesh's vertex count */

r3_context ctx;
r3_init(&ctx, 320, 240, color, depth, stencil, scratch, 4096);
r3_set_camera(&ctx, &view, 1.0f, 0.1f);
r3_clear(&ctx, r3_rgb565(20, 24, 34));
r3_draw_mesh(&ctx, &mesh, &model_matrix);
/* then copy `color` to the screen */
```

## Transparency

A texture may carry an alpha byte per texel (`r3_texture.alpha`, 255 = solid); a mesh says how it is drawn:

| `r3_mesh` field | Effect |
|---|---|
| `alpha_cut` | Texels with less alpha are not drawn and write no depth: fences, foliage, grates. Stays opaque, so it needs no sorting. |
| `blend = R3_BLEND_ALPHA` | `colour * a + pixel * (1 - a)`: glass, water, smoke |
| `blend = R3_BLEND_ADD` | `pixel + colour * a`, saturating: fire, sparks, glows, lasers |
| `transparency` | Fades an ALPHA or ADD mesh as a whole: 0 = the texture's own alpha, 255 = invisible |

All three are zero by default, so existing meshes draw as before. ALPHA and ADD are depth tested but write no
depth, so the frame goes: opaque and alpha-cut meshes, shadows (`r3_apply_shadows`), then the translucent ones,
ALPHA ones from far to near. Blending rounds against an ordered dither that moves with every translucent draw,
so faint layers stacked on one another keep their colour in 565 instead of drifting to green.

## Sprites and particles

`r3_draw_sprites` draws camera-facing squares (position, size, tint, opacity) with any blend mode. On top of it,
`r3d_particles.h` simulates emitters - rate or bursts, a start box and a launch cone, speed and life ranges,
gravity, drag, size / colour / alpha from birth to death - in arrays the caller provides:

```c
static uint16_t disc_texels[32 * 32];
static uint8_t disc_alpha[32 * 32];
static r3_particle particles[300];
static r3_sprite sprites[300];
r3_texture disc;
r3_particle_disc(&disc, disc_texels, disc_alpha, 5, 0.0f);   /* a soft white dot */

r3_emitter_desc fire = { 0 };
fire.rate = 180;  fire.position = r3_vec3_make(0, 0, 0);  fire.direction = r3_vec3_make(0, 1, 0);
fire.spread = 0.35f;  fire.speed_min = 0.8f;  fire.speed_max = 1.6f;  fire.life_min = 0.5f;  fire.life_max = 1.0f;
fire.size_start = 0.45f;  fire.size_end = 0.08f;  fire.alpha_start = 1;  fire.alpha_end = 0;
fire.color_start = r3_vec3_make(1, 0.85f, 0.35f);  fire.color_end = r3_vec3_make(1, 0.2f, 0);
fire.texture = &disc;  fire.blend = R3_BLEND_ADD;

r3_emitter emitter;
r3_emitter_init(&emitter, &fire, particles, sprites, 300, 1234);
/* each frame */
r3_emitter_update(&emitter, dt);
r3_emitter_draw(&ctx, &emitter);   /* ALPHA emitters are sorted far to near here */
```

Particles are unlit: their colour is their tint. The same seed and time steps give the same particles.

## Loading models

Every loader reads a memory buffer (no NUL terminator needed), reports failures in `r3_load_params.error`
and returns geometry in engine space: Y up, counter-clockwise front faces, texture row 0 at the top.
Textures come from a callback, once per material:

```c
static const r3_texture *resolve(void *user, r3_material *material)
{
    return find_my_texture(material->texture_file ? material->texture_file : material->name);
}

r3_load_params params = { resolve };
r3_model model;
if (r3_load_obj(&model, obj_text, obj_size, mtl_text, mtl_size, &params)) {
    for (int i = 0; i < model.mesh_count; i++) r3_draw_mesh(&ctx, &model.meshes[i], &matrix);
    r3_model_free(&model);
}
```

- **OBJ**: one mesh per material, polygons fanned, negative indices, smooth normals where the file has none.
  `d` / `Tr` below 1 make the material `R3_BLEND_ALPHA`; `map_d` is passed to the resolver as `alpha_file`.
- **Quake `.map`** (`r3_load_map`): Quake, Quake 2/3 and Valve 220 face lines; brushes become polygons by plane
  clipping, grouped per entity and material. `r3_map_value` / `r3_map_point` read entity keys; tool textures
  (`clip`, `trigger`, `nodraw`...) are hidden, and textures named `{...` are alpha cut at 128 (the Half-Life
  convention: give them an alpha from the resolver). One map unit is 1/32 of an engine unit unless `params.scale` says
  otherwise.
- **IQM** (`r3_load_iqm`): joints, animations, four influences per vertex. Each animated copy is an instance:

```c
r3_skin skin;
r3_load_iqm(&skin, data, size, &params);
r3_skin_instance hero;
r3_skin_instance_init(&hero, &skin);

r3_skin_sample(&hero, r3_skin_find_animation(&skin, "idle"), seconds);
r3_skin_apply(&hero);
for (int i = 0; i < skin.model.mesh_count; i++) r3_draw_mesh(&ctx, &hero.meshes[i], &matrix);
```

The resolver may change a material's `blend`, `alpha_cut` and `transparency`; every mesh of it follows.
The loaders allocate through `R3D_REALLOC` / `R3D_FREE` (realloc/free by default); define both when compiling
the loader files to use your own heap.
