# R3D

**A small, portable software renderer in C99** by [PapaiArt](https://github.com/Papaiart).

![A level loaded from a Quake .map: normal-mapped brick walls and floor, an alpha-cut grate, glass, a lit
OBJ model, fire, smoke and sparks](docs/images/hero.png)

*A level loaded from a Quake `.map` file, drawn by R3D at 480 x 270 in RGB565 (shown at 2x): normal-mapped
walls and floor, an alpha-cut grate, a glass pane, Blender's Suzanne from an OBJ, a crate, fire, smoke and
sparks. One frame takes about 3.3 ms on one core of a desktop CPU. Rendered by [examples/showcase.c](examples/showcase.c).*

R3D draws into a 16-bit colour buffer that you own and copy to the screen however your platform does it. It
allocates nothing, does no I/O and needs only the C standard library, so the same code runs on a PC, in a
browser, on a handheld, a microcontroller with an FPU or a homebrew console ([docs/platforms.md](docs/platforms.md)).

## Features

- Perspective-correct textured triangles, a 16-bit depth buffer, near, far and frustum clipping, and meshes out of
  view skipped whole by their bounding spheres
- Mipmaps, chosen per span, also for normal maps and sprites; alpha-cut textures keep their coverage
- Distance fog per pixel, for meshes and sprites in every blend mode
- Drawing one frame on several threads in bands of rows, with the same pixels as one thread
- Per-vertex lighting: ambient plus up to 8 directional or point lights, and lightmaps on top
- Normal maps that ride on the vertex lighting: plain Lambert per pixel for one light, for two multiplies and an add
- Stencil shadow volumes
- Alpha cut, translucent and additive blending, with dithered rounding so stacked layers keep their colour in 565
- Camera-facing sprites and allocation-free particle emitters (fire, smoke, sparks, dust)
- Lines and wireframes: depth-tested, fogged 3D lines, mesh edges that stay on their own surface even at grazing
  angles, and 2D lines
- An immediate-mode UI: panels, buttons, checkboxes, sliders, progress bars and HUD text in a built-in font,
  driven by mouse or by keyboard and gamepad
- Optional loaders: **Wavefront OBJ + MTL**, **Quake `.map`** (Quake, Quake 2/3, Valve 220) and **IQM** with
  skeletal animation; endian- and alignment-safe, and fuzzed

| Normal maps on the vertex lighting | The UI, driven with a gamepad |
|---|---|
| ![The same brick wall without and with normal maps](docs/images/normal_maps.png) | ![A pause menu with buttons, checkboxes, sliders and a progress bar over the scene](docs/images/ui.png) |

## Getting started

The sources can be dropped into any project: add the `.c` files you need and include the headers. CMake is there
for convenience:

```bash
cmake -S . -B build
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
build/Release/r3d_showcase . build      # renders the pictures above into build/
```

As a git submodule of your project:

```cmake
add_subdirectory(r3d)
target_link_libraries(my_game PRIVATE r3d::model)   # renderer, UI, particles and loaders
# or r3d::r3d for everything but the loaders (no allocation anywhere)
```

| Files | What they are |
|---|---|
| `r3d.h`, `r3d.c` | The renderer |
| `r3d_particles.h`, `r3d_particles.c` | Particle emitters drawn as sprites |
| `r3d_ui.h`, `r3d_ui.c`, `r3d_font.h` | The UI and its 5x8 font (`tools/make_font.py` holds the glyph art and writes `r3d_font.h`) |
| `r3d_model.h`, `r3d_model.c`, `r3d_obj.c`, `r3d_map.c`, `r3d_iqm.c` | Loaders and skinning (`r3d_model_internal.h` is private to them) |
| `demo.c` | A benchmark: a lightmapped floor, two cubes and their shadows; prints ms per frame |
| `examples/showcase.c` | The scene in the pictures |
| `tests/` | Eight test programs, run by `ctest`; `tests/assets` holds the exporter files they check against |

## Drawing

```c
static uint16_t color[320 * 240], depth[320 * 240];
static uint8_t stencil[320 * 240];
static r3_clip_vertex scratch[4096];               /* at least the largest mesh's vertex count */

r3_context ctx;
r3_init(&ctx, 320, 240, color, depth, stencil, scratch, 4096);
r3_set_camera(&ctx, &view, 1.0f, 0.1f);            /* view matrix, vertical field of view, near plane */
r3_clear(&ctx, r3_rgb565(20, 24, 34));
r3_draw_mesh(&ctx, &mesh, &model_matrix);
/* then copy `color` to the screen */
```

A frame is drawn in this order: opaque and alpha-cut meshes (and opaque lines), shadow volumes and
`r3_apply_shadows`, then everything see-through (translucent meshes from far to near, particles, translucent and
additive lines), then the UI.

## Transparency

A texture may carry an alpha byte per texel (`r3_texture.alpha`, 255 = solid); a mesh says how it is drawn:

| `r3_mesh` field | Effect |
|---|---|
| `alpha_cut` | Texels with less alpha are not drawn and write no depth: fences, foliage, grates. Stays opaque, so it needs no sorting. |
| `blend = R3_BLEND_ALPHA` | `colour * a + pixel * (1 - a)`: glass, water, smoke |
| `blend = R3_BLEND_ADD` | `pixel + colour * a`, saturating: fire, sparks, glows, lasers |
| `transparency` | Fades an ALPHA or ADD mesh as a whole: 0 = the texture's own alpha, 255 = invisible |

All of them are zero by default, so a mesh is opaque unless it says otherwise. ALPHA and ADD meshes are depth
tested but write no depth.

## Lightmaps

A mesh may carry a lightmap (`r3_mesh.lightmap`, RGB565) addressed by the vertices' second texture coordinates
(`lightmap_u`, `lightmap_v`): its light is added to the vertex lighting before the texture is multiplied by it.
Bake it in any tool and hand it over as an `r3_texture`.

## Mipmaps

A texture may carry smaller copies of itself after the base level, each half the size of the one before. Every
span of 16 pixels then reads the level whose texels come closest to one per pixel, so distant floors and walls
stop shimmering:

![A checkered floor running into the distance, without mipmaps on the left (moire) and with them on the right](docs/images/mipmaps.png)

*Rendered by [tests/test_mipmaps.c](tests/test_mipmaps.c) at 320 x 120, shown at 2x.*

```c
static uint16_t texels[R3_MIP_TEXELS(6, 6)];          /* the 64 x 64 base level first, room for the rest after it */
static uint8_t alpha[R3_MIP_TEXELS(6, 6)];            /* only for textures with alpha */
r3_texture grate;
r3_texture_build_mips(&grate, texels, alpha, 6, 6, 128);   /* 128: the alpha_cut it is drawn with, or 0 */

static int8_t xyz[R3_MIP_TEXELS(6, 6) * 3];
r3_normal_map_from_height(&bumps, xyz, height_pixels, 6, 6, 3.0f);
r3_normal_map_build_mips(&bumps, xyz);
```

The chain takes a third more memory than the base level (`R3_MIP_TEXELS`, or `r3_mip_chain_size` at run time).
Colours are averaged weighted by alpha, so see-through texels do not darken the edges around them. Given the cut,
an alpha-cut texture is rescaled level by level so the same share of it stays solid: plain averages would make
a grate's bars fade below the cut and vanish a few metres away. Sampling stays nearest-texel, so the step from
one level to the next shows as a line across the floor.

Textures without levels draw exactly as before, at the same speed. With levels, choosing them costs about 5 to 8
percent on small textures that fit in the cache anyway (64 x 64 on a desktop CPU), and the frame time stops
growing with the texture size: on the benchmark floor at 320 x 240 a 1024 x 1024 texture draws in 0.90 ms with
mipmaps and 0.94 ms without. On CPUs with small caches (handhelds, microcontrollers) the break-even comes sooner.

## Fog

```c
uint16_t haze = r3_rgb565(150, 160, 180);
r3_set_fog(&ctx, haze, 3.0f, 30.0f);   /* starts 3 units in front of the camera, all fog from 30 on */
r3_clear(&ctx, haze);                  /* the background is the fog too */
```

![A checkered floor fading into a grey-blue haze towards the horizon](docs/images/fog.png)

*Rendered by [tests/test_fog.c](tests/test_fog.c) at 160 x 120, shown at 2x.*

Between the two distances (depth along the view direction) every mesh and sprite fades linearly into the fog
colour, worked out per pixel: exactly at the ends of each 16-pixel span and in a straight line between them, like
the texture coordinates. Opaque and translucent surfaces fade to the colour; additive ones (fire, sparks, glows)
fade out instead, so they do not light the fog up. The blend runs in 32 steps on all three channels at once, and
the ordered dither of the blending rounds the steps so they show no bands. The UI and `r3_fill_rect` are not
fogged. `end <= start` turns fog off, as `r3_init` leaves it; then meshes draw as before, at the same speed. On
the benchmark scene with fog over most of the floor a frame takes about 17 percent longer.

## Far plane and culling

```c
r3_set_far_plane(&ctx, 30.0f);         /* nothing further than 30 units is drawn; 0 = no far plane */
r3_mesh_build_bounds(&mesh);           /* once, for meshes you build yourself; the loaders do it */
```

Every triangle is clipped against the view: one wholly outside a plane is dropped, one across it is cut. The
near plane comes with `r3_set_camera`; the far plane is off unless `r3_set_far_plane` sets it, and then triangles
and lines are cut at it and sprites whose centre is past it are left out. With fog, the fog's end makes a good
far plane: past it everything is fog colour anyway, so with the background cleared to that colour and the frame
drawn in the order above (see-through things from far to near) the pixels stay the same and only the time goes
down. The one difference is shadows: surfaces past the plane are not drawn, so `r3_apply_shadows` no longer
darkens them in the fog. Shadow volumes themselves are not cut at the far plane, so their stencil counts stay
closed.

A mesh with bounds (`bounds_center`, `bounds_radius`) is tested as a whole first: when its sphere, placed by the
model matrix and the camera, is wholly outside the view - beside it, behind the near plane or past the far plane -
none of its vertices is transformed or lit. The sphere grows with whatever the matrix stretches, scale and shear
included, so a skipped mesh would not have drawn a pixel: the frame is byte for byte the one drawn without bounds.
`r3_mesh_build_bounds` fills them in, OBJ, MAP and IQM meshes get them when loaded, and `r3_skin_apply` updates
them for each pose. A mesh with `bounds_radius` 0, as one written before these fields existed, is never skipped.

## Several threads

R3D starts no threads itself, but a frame can be split between threads. The vertex work is shared out first:
`r3_prepare_mesh` transforms and lights a mesh's vertices once, into an array the caller gives it, and any thread
can prepare any mesh. Then every thread draws the whole frame into a band of rows, through a context of its own
over the same buffers (with its own scratch, which shadow volumes use), reading the prepared vertices:

```c
/* once per frame, on one thread: camera, lights and fog in ctx; particles sorted */
r3_emitter_prepare(&ctx, &fire);

/* the threads share these out (any order, any thread), then wait for each other */
r3_prepare_mesh(&ctx, &level, &identity, level_vertices);

/* on thread i of n */
r3_context band = ctx;                           /* same buffers, camera, lights and fog */
band.scratch = my_scratch[i];
r3_set_band(&band, height * i / n, height * (i + 1) / n);
r3_clear(&band, sky);                            /* clears only the band's rows */
r3_draw_prepared_mesh(&band, &level, level_vertices);   /* only reads the vertices */
r3_draw_shadow_volume(&band, &crate, &crate_matrix, &band.lights[0], 40.0f);
r3_apply_shadows(&band);
r3_emitter_draw_prepared(&band, &fire);          /* reads the particles, does not sort them */

/* after all threads: */
ctx.blend_phase = band.blend_phase;              /* every band ends on the same phase */
```

Every pixel is worked out the same way whichever band it is in, so the threads together give byte for byte the
picture of one thread; `tests/test_bands.c` checks it on a scene with every feature, with meshes drawn by every
band and prepared once. (`r3_draw_mesh` works in bands too, but then every band transforms all vertices again.)
In the Windows demo (16 threads, 8 cores) a frame takes 3.3 times less at 320 x 180 and 5.4 times less at
1920 x 1080 than on one thread. Meshes are shared out whole, so the biggest one sets how short the vertex phase can
get. The demo's `main.c` has the whole thing with Win32 threads.

## Normal maps

Normal mapping rides on the per-vertex lighting instead of replacing it. Each vertex splits its light into the
ambient and the diffuse part and works out where the diffuse light comes from in the surface's own frame; each
pixel then scales the diffuse part by `n . L / L.z` for its normal. A flat normal map gives exactly the unmapped
picture, and meshes without a normal map draw as before, at the same speed; a normal-mapped mesh costs about
1.6 times a plain one per pixel.

```c
static int8_t xyz[64 * 64 * 3];
static float tangents[MAX_VERTICES * 4];
r3_normal_map bumps;
r3_normal_map_from_height(&bumps, xyz, height_pixels, 6, 6, 3.0f); /* or r3_normal_map_from_rgb(...) */
r3_mesh_build_tangents(&mesh, tangents);
mesh.normal_map = &bumps;
mesh.tangents = tangents;
```

The normal map is read with the texture's coordinates, at its own size. Its y axis points to the top of the
image (the OpenGL / Blender convention); `r3_normal_map_from_rgb(..., green_down = 1)` takes DirectX-style maps.
Mirrored UVs are handled.

## Sprites and particles

`r3_draw_sprites` draws camera-facing squares (position, size, tint, opacity) with any blend mode. On top of it,
`r3d_particles.h` simulates emitters - rate or bursts, a start box and a launch cone, speed and life ranges,
gravity, drag, size, colour and alpha from birth to death - in arrays the caller provides:

```c
static uint16_t disc_texels[32 * 32];
static uint8_t disc_alpha[32 * 32];
static r3_particle particles[300];
static r3_sprite sprites[300];
r3_texture disc;
r3_particle_disc(&disc, disc_texels, disc_alpha, 5, 0.0f);   /* a soft white dot */

r3_emitter_desc fire = { 0 };
fire.rate = 180;  fire.direction = r3_vec3_make(0, 1, 0);  fire.spread = 0.35f;
fire.speed_min = 0.8f;  fire.speed_max = 1.6f;  fire.life_min = 0.5f;  fire.life_max = 1.0f;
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

Big soft particles - smoke, dust, steam - can be drawn at half resolution: a quarter of the pixels, where dozens of
layers stack up. `r3_draw_sprites_lowres` (and `r3_emitter_draw_lowres`) blends them into a buffer of the caller's,
one pixel per 2 x 2, with more precision than the screen has, then lays it over the frame, dithered once. Pixels in
front of every sprite in their 2 x 2 keep their colour, so walls and grates in front of the smoke stay sharp; the
smoke itself gets a little blockier. In the showcase the frame takes about 16% less time with it.

```c
static uint16_t smoke_buffer[R3_LOWRES_SPRITE_BUFFER(WIDTH, HEIGHT)];
r3_emitter_draw_lowres(&ctx, &smoke, smoke_buffer);
```

## Lines and wireframes

```c
r3_line_style style = { 0 };                                /* opaque, depth tested, writes depth */
style.color = r3_rgb565(90, 255, 160);
r3_draw_mesh(&ctx, &mesh, &model_matrix);
r3_draw_mesh_wireframe(&ctx, &mesh, &model_matrix, &style); /* its edges on top of it */

r3_vec3 axes[6] = { { 0, 0, 0 }, { 1, 0, 0 }, { 0, 0, 0 }, { 0, 1, 0 }, { 0, 0, 0 }, { 0, 0, 1 } };
style.always_visible = 1;                                   /* through everything, writes no depth */
r3_draw_lines(&ctx, axes, 3, &style);                       /* world space, two points per line */

r3_draw_line_2d(&ctx, 10, 10, 200, 40, r3_rgb565(255, 255, 255), 255);   /* pixels, like r3_fill_rect */
```

Lines are one pixel wide and unlit, fade into the fog like meshes, and take the same blend modes (`blend` and
`transparency` in `r3_line_style`; ALPHA and ADD lines write no depth). A 3D line covers one pixel per column (per
row when steeper than 45 degrees) and leaves out the pixel at its far end, so lines that continue one another and
the edges of a polygon draw each corner once.

A wireframe is drawn over its mesh or on its own. Edges of triangles facing away are left out unless
`style.back_faces` is set; on their own, without the mesh, nothing hides the far side's edges that do face the
camera. An edge stays on top of its own surface even at a grazing angle: the fill wrote each pixel's depth at its
centre, up to half a pixel from the line, so each edge is tested against its triangles' depth at that centre, not
its own. Other lines win only a near tie (1/128 of the depth): a line drawn onto a surface seen at a grazing angle
breaks up, so lift it a little or make it `always_visible`. Without adjacency (`r3_mesh_build_adjacency`) an edge
that two triangles share is drawn twice, which shows on ALPHA and ADD wireframes. `r3_draw_prepared_mesh_wireframe`
reads the vertices of `r3_prepare_mesh`, for drawing in bands. In the Windows demo (X key) the wireframe over the
whole level, 11 000 triangles, adds about 1.3 ms to a frame at 320 x 180 on one thread, and 0.6 ms on 16.

## UI

`r3d_ui.h` is an immediate-mode UI drawn after the 3D scene. Widgets are called every frame and answer at once;
nothing is allocated.

```c
r3_ui ui;
r3_ui_init(&ui, &ctx, 2);                       /* font scale 2: 12 x 18 pixels per character */
/* each frame, after drawing the scene: */
r3_ui_begin(&ui, &input);                       /* mouse position and button, up/down/left/right/activate/back */
r3_ui_panel_begin(&ui, "Options", 20, 20, 200, 0);
if (r3_ui_button(&ui, "Resume")) paused = 0;
r3_ui_checkbox(&ui, "Shadows", &shadows);
r3_ui_slider(&ui, "Volume", &volume, 0.0f, 1.0f);
r3_ui_panel_end(&ui);
r3_ui_text(&ui, 4, 4, r3_rgb565(255, 230, 90), "%d fps", fps);
r3_ui_end(&ui);
```

The mouse clicks on release (press and release on the same widget); keys and gamepads move a focus with up and
down, press with activate and change sliders and checkboxes with left and right. Widgets are known by their
label: `"Play##2"` shows "Play" but is a different button from `"Play##1"`. Colours, padding and panel
transparency are in `ui.style`.

## Loading models

Every loader reads a memory buffer, reports failures in `r3_load_params.error` and returns geometry in engine
space: Y up, counter-clockwise front faces, texture row 0 at the top. Textures come from a callback, once per
material, which may also choose the material's blending and normal map:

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

- **OBJ** (`r3_load_obj`): one mesh per material, polygons fanned, negative indices, smooth normals where the
  file has none. `d` / `Tr` below 1 make a material translucent; `map_d` and `map_Bump` reach the resolver as
  `alpha_file` and `normal_file`.
- **Quake `.map`** (`r3_load_map`): brushes become polygons by plane clipping, grouped per entity and material;
  `r3_map_value` and `r3_map_point` read the entities. Tool textures (`clip`, `trigger`, `nodraw`...) are hidden,
  textures named `{...` are alpha cut (the Half-Life convention), and `params.subdivide` cuts faces into cells so
  the vertex lighting has vertices to work with. One map unit is 1/32 of an engine unit unless `params.scale`
  says otherwise.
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

The loaders allocate through `R3D_REALLOC` / `R3D_FREE` (`realloc` and `free` by default); define both when
compiling the loader files to use your own heap. Binary input is read byte by byte, so files load the same on
big-endian CPUs and on those that fault on unaligned access.

## Performance

Version 0.2.0 draws the showcase frame in 3.3 ms instead of 5.25 ms on one core, 37% less, and the Win32 demo
6 to 13% faster on one thread, more at higher resolutions. Four of the five changes keep every pixel the same; the
fifth draws smoke at half resolution (`r3_draw_sprites_lowres`). Eleven ideas from the demoscene and classic
software renderers were tried along the way, each one measured; those that did not pay off were left out.

[<img src="docs/images/performance_0.2.0.jpg" width="420" alt="R3D 0.2.0 performance: the showcase frame 37%
faster step by step, the Win32 demo by resolution, and the eleven ideas tried, kept or dropped">](docs/images/performance_0.2.0.jpg)

## Tests

`ctest` runs nine programs: the loaders against real exporter files plus fuzzing, blending and particles,
normal mapping against plain Lambert, mipmap building and which level each surface reads, fog in every blend mode
and across a slanted wall, the pixels of lines and wireframes with their clipping and depth tests, the far plane
and thousands of meshes under random matrices drawn with and without their bounds, a full scene
drawn in bands against the same scene drawn whole, and every UI widget by mouse and by keys. Their expected values are worked
out by hand, not recorded from the renderer, and each test was checked by breaking the code it guards. To check
the IQM conventions against the IQM project's own sample, download `mrfixit.iqm` from the
[IQM repository](https://github.com/lsalzman/iqm/tree/master/demo) and configure with
`-DR3D_TEST_IQM=path/to/mrfixit.iqm`.

## License and credit

R3D is free to use in any project, commercial or not, under the [BSD 2-Clause License](LICENSE). The one thing it
asks in return is credit: keep the copyright notice with the source, and when you ship a program built with R3D,
include this notice in its documentation, credits or other materials that come with it:

```
R3D render engine - Copyright (c) 2026 PapaiArt
```

The files in `tests/assets` come from other tools and are described in [tests/assets/README.md](tests/assets/README.md).
