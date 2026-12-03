# Introduction

## What R3D is

R3D is a small software renderer written in C99. It draws textured, lit 3D triangles into a 16-bit colour
buffer that your program owns, and leaves showing that buffer to you. Everything a GPU would do - transforming
vertices, clipping, rasterizing, depth testing, texturing, lighting, blending - happens in plain C on the CPU.

The core needs only the C standard library and five maths functions. It allocates no memory, opens no files and
starts no threads, so the same code runs on a desktop PC, in a browser, on a handheld console or on a
microcontroller with a floating-point unit.

@figure img:hero | A level loaded from a Quake .map file and drawn by R3D at 480 x 270: normal-mapped walls, an alpha-cut grate, glass, an OBJ model, fire, smoke and sparks (examples/showcase.c). | 15

What it can draw:

- perspective-correct textured triangles with a 16-bit depth buffer, clipped against the view
- per-vertex lighting from an ambient term and up to 8 directional or point lights, plus lightmaps
- normal maps on top of the vertex lighting
- mipmaps for textures, normal maps and sprites
- alpha-cut, translucent and additive surfaces
- stencil shadow volumes
- distance fog and a far plane; whole meshes out of view are skipped by their bounding spheres
- camera-facing sprites and particle emitters
- 3D lines, wireframes and 2D lines
- an immediate-mode user interface with a built-in font
- models loaded from Wavefront OBJ, Quake .map and IQM (with skeletal animation)
- one frame drawn by several threads, each in its own band of rows, with the same pixels as one thread

## What it is not

R3D is not a game engine and not a wrapper around a graphics API. It has no scene graph, no window, no input
handling, no file system and no audio. You decide what to draw each frame and in which order, you call the
drawing functions, and you copy the finished buffer to the screen. The optional model loaders are the only part
that allocates memory, and even they read from memory buffers you hand them.

## The files

@dia diagram_modules | How the parts fit together. The arrows point from the code that calls to the code that is called. | 15

| File | What it holds | Needs |
|---|---|---|
| `r3d.h`, `r3d.c` | The renderer: maths, meshes, textures, lights, shadows, fog, sprites, lines | libc, libm |
| `r3d_particles.h`, `.c` | Particle emitters drawn as sprites | `r3d` |
| `r3d_ui.h`, `.c`, `r3d_font.h` | Immediate-mode UI and its 5 x 7 font | `r3d` |
| `r3d_model.h`, `r3d_model.c` | What the loaders share: models, materials, allocation | `r3d` |
| `r3d_obj.c`, `r3d_map.c`, `r3d_iqm.c` | The OBJ, Quake .map and IQM loaders | `r3d_model.c` |
| `support/r3d_bmp.h` | Saving the colour buffer as a BMP file (tests and examples only) | stdio |

## Building

The repository builds with CMake. As a subdirectory of your own project it builds only its libraries:

```cmake
add_subdirectory(r3d)
target_link_libraries(my_game PRIVATE r3d::r3d)      # the renderer, particles and UI
target_link_libraries(my_game PRIVATE r3d::model)    # ... and the model loaders
```

Without CMake, compile the files you need together with your program. The renderer is one file:

```text
cl /O2 my_game.c r3d.c                                   (MSVC)
gcc -std=c99 -O2 my_game.c r3d.c -lm                     (GCC, Clang)
gcc -std=c99 -O2 my_game.c r3d.c r3d_particles.c r3d_ui.c r3d_model.c r3d_obj.c -lm
```

Build with optimisations on: the inner loops are written to be fast in an optimised build, and a debug build
is many times slower.

## License and credit

R3D is free to use in any project, commercial or not, under the BSD 2-Clause License. Keep the copyright notice
with the source, and when you ship a program built with R3D, include this line in its documentation or credits:

```text
R3D render engine - Copyright (c) 2026 PapaiArt
```

# Getting started

## Memory you provide

R3D draws into buffers that you allocate, once, and hands back nothing. A context needs:

- a colour buffer: one `uint16_t` per pixel, RGB565, rows top-down
- a depth buffer: one `uint16_t` per pixel
- a stencil buffer: one `uint8_t` per pixel, only if you draw shadow volumes (otherwise pass `NULL`)
- a scratch array of `r3_clip_vertex`: at least as many as the largest mesh has vertices, twice that for shadow volumes

@snippet buffers | The buffers of every example in this manual.

| Resolution | Colour + depth + stencil | Scratch for 4096 vertices |
|---|---|---|
| 160 x 120 | 94 KB | 304 KB |
| 320 x 240 | 375 KB | 304 KB |
| 640 x 360 | 1.1 MB | 304 KB |
| 1280 x 720 | 4.4 MB | 304 KB |

An `r3_clip_vertex` is 76 bytes (with MSVC on x64), so size the scratch array to your largest mesh rather than
to a round number.

> A mesh with more vertices than the scratch array holds is not drawn at all - quietly. If something is missing from the picture, check `scratch_capacity` first. The loaders report what a model needs in `r3_model.max_vertex_count`.

## The first triangle

Everything is drawn through an `r3_context`. `r3_init` ties it to the buffers and sets defaults: an identity
camera, no lights, no fog, no far plane. Then a frame is: set the camera, clear, draw.

@snippet first_triangle | One textured triangle, lit by full ambient light.

@fig triangle | What the code above draws. The checkerboard comes from the helper below. | 8

The triangle's texture is a checkerboard. Textures are covered in their own chapter; this helper, used by many of
the examples, fills one in and builds its mipmaps:

@snippet checker | A checkerboard texture.

## Showing the picture

When the drawing calls return, `color` holds the finished frame: `W * H` pixels, row 0 at the top, each pixel
`RRRRRGGGGGGBBBBB`. How it reaches the screen depends on the platform:

- **Windows (GDI):** `StretchDIBits` takes RGB565 directly with `BI_BITFIELDS` and the masks `0xF800`, `0x07E0`, `0x001F`; a negative `biHeight` makes the rows top-down. The Windows demo (`win32_demo/main.c`) does exactly this.
- **SDL:** create a streaming texture with `SDL_PIXELFORMAT_RGB565` and update it from `color` each frame.
- **Embedded displays:** ILI9341 and ST7789 panels take RGB565 natively; most need the two bytes of each pixel swapped over SPI.
- **The web:** convert to RGBA8888 and put it on a canvas.

```c
/* Windows: the whole present step */
struct { BITMAPINFOHEADER header; DWORD masks[3]; } info = { 0 };
info.header.biSize = sizeof info.header;
info.header.biWidth = W;
info.header.biHeight = -H;                     /* top-down rows, like the colour buffer */
info.header.biPlanes = 1;
info.header.biBitCount = 16;
info.header.biCompression = BI_BITFIELDS;
info.masks[0] = 0xF800; info.masks[1] = 0x07E0; info.masks[2] = 0x001F;
StretchDIBits(dc, 0, 0, window_width, window_height, 0, 0, W, H, color,
              (BITMAPINFO *)&info, DIB_RGB_COLORS, SRCCOPY);
```

## A frame, step by step

Opaque surfaces can be drawn in any order: the depth buffer sorts them. Everything else depends on what is
already in the buffers, so a frame keeps this order:

@dia diagram_frame | The order of a frame. | 16

1. `r3_clear` - colour, depth and stencil.
2. Opaque meshes, alpha-cut meshes and opaque lines, in any order.
3. Shadow volumes, then `r3_apply_shadows` - they need the finished depth buffer.
4. Everything see-through: ALPHA meshes and sprites from far to near, then particles and ADD surfaces. These are depth tested but write no depth.
5. The UI, 2D lines and rectangles, which ignore depth.

# Core concepts

## Coordinates and winding

R3D uses a right-handed coordinate system with Y up. The camera looks down its own -Z axis. A triangle faces
the camera - and is drawn - when its corners run counter-clockwise on screen; triangles facing away are skipped
(back-face culling). The model loaders turn every file into this convention.

@dia diagram_coordinates | Axes, the camera's view direction and the winding of a front face. | 16

Texture coordinates run from (0, 0) at the top-left of the image to (1, 1) at the bottom-right, and repeat
outside that range.

## Vectors and matrices

`r3_vec3` is three floats. `r3_mat4` is 16 floats in column-major order: the translation is in `m[12]`,
`m[13]`, `m[14]`, as in OpenGL. A point `p` is transformed as `M * p`, so in `r3_mat4_multiply(&a, &b)` the
matrix `b` acts first:

```c
r3_mat4 move = r3_mat4_translation(0.9f, 0.5f, -0.4f);
r3_mat4 turn = r3_mat4_rotation_y(0.6f);
r3_mat4 model = r3_mat4_multiply(&move, &turn);   /* turn the box first, then move it */
```

| Function | Result |
|---|---|
| `r3_vec3_make(x, y, z)` | A vector |
| `r3_vec3_normalize(v)` | `v` scaled to length 1 (a zero vector stays zero) |
| `r3_mat4_identity()` | The identity |
| `r3_mat4_translation(x, y, z)` | A move |
| `r3_mat4_scale(x, y, z)` | A scale along each axis |
| `r3_mat4_rotation_x / _y / _z(radians)` | A rotation about one axis, counter-clockwise seen from the axis's positive end |
| `r3_mat4_multiply(&a, &b)` | `a * b`: first `b`, then `a` |
| `r3_mat4_look_at(eye, target, up)` | A view matrix: the camera at `eye`, looking at `target` |
| `r3_mat4_inverse_affine(&m)` | The inverse of a rotation, scale and translation |

## The camera

The camera is a view matrix and a projection. `r3_set_camera` takes the view matrix, the vertical field of view
in radians and the near plane; the horizontal field follows from the buffer's aspect ratio.
`r3_set_far_plane` adds a far plane, which is off by default.

```c
r3_mat4 view = r3_mat4_look_at(eye, target, r3_vec3_make(0, 1, 0));
r3_set_camera(&ctx, &view, 60.0f * PI / 180.0f, 0.1f);  /* 60 degrees top to bottom, near plane at 0.1 */
r3_set_far_plane(&ctx, 50.0f);                          /* optional: nothing beyond 50 units */
```

@dia diagram_frustum | The view volume: four side planes, the near plane and the optional far plane. A mesh whose bounding sphere is wholly outside any plane is skipped before its vertices are touched. | 16

Call `r3_set_camera` every frame the camera moves. It keeps the far plane, lights and fog as they were.

## Colours: RGB565

Every pixel is 16 bits: 5 for red, 6 for green, 5 for blue. `r3_rgb565(r, g, b)` packs 0-255 components.
Light colours, the ambient term and particle colours are floats from 0 to 1 instead.

@dia diagram_rgb565 | The bits of an RGB565 pixel. | 15

565 has 32 levels of red and blue. To keep smooth gradients and stacked translucent layers from banding, the
blending and the fog round with an ordered 4 x 4 dither.

## The depth buffer

The depth buffer stores `65000 * near / w` as a 16-bit integer, where `w` is the distance along the view
direction: larger values are nearer, and `r3_clear` sets 0, which is infinitely far. The precision is therefore
best close to the camera and falls off with distance.

| near plane | depth at 1 unit | at 10 units | at 100 units |
|---|---|---|---|
| 0.05 | 3250 | 325 | 32 |
| 0.1 | 6500 | 650 | 65 |
| 0.5 | 32500 | 3250 | 325 |

> Choose the near plane as far out as your scene allows. Doubling it doubles the depth precision everywhere. Surfaces that flicker through each other in the distance (z-fighting) are the sign of a near plane too close to the camera.

## How a triangle is drawn

Knowing what happens to a mesh helps to understand what is cheap and what is not:

@dia diagram_pipeline | From r3_draw_mesh to pixels. Every step only passes on what can still be seen. | 16

Vertices are transformed once each, but lit only when the first visible triangle needs them, so meshes partly
off screen or facing away cost less. Pixels are filled in spans of 16: texture coordinates are exact at the
ends of each span (one division per 16 pixels) and interpolated in between.

# Meshes

## Vertices and indices

A mesh is an array of vertices and an array of 16-bit indices, three per triangle. Triangles that share a corner
share its vertex, so it is transformed and lit once.

@dia diagram_mesh | A mesh: triangles refer to vertices by their index. | 16

| `r3_vertex` field | Meaning |
|---|---|
| `position` | Position in the mesh's own space |
| `normal` | Unit normal, for lighting |
| `u`, `v` | Texture coordinates (0..1 across the texture, repeating) |
| `lightmap_u`, `lightmap_v` | Lightmap coordinates (only read with a lightmap) |

| `r3_mesh` field | Meaning |
|---|---|
| `vertices`, `vertex_count` | The vertices (at most 65535) |
| `indices`, `triangle_count` | Three indices per triangle, counter-clockwise from the front |
| `texture` | The colour texture; `NULL` draws white |
| `lightmap` | Optional baked light, added to the vertex light |
| `blend`, `alpha_cut`, `transparency` | How the mesh reaches the buffer (section 5.3) |
| `normal_map`, `tangents` | Optional normal mapping (both needed) |
| `adjacency` | The neighbour of each edge, for shadow volumes (`r3_mesh_build_adjacency`) |
| `bounds_center`, `bounds_radius` | Bounding sphere for culling (`r3_mesh_build_bounds`); radius 0 = none |

Every field left zero means "off", so `r3_mesh m = { 0 };` followed by the vertices, indices and a texture is a
complete opaque mesh.

## Building meshes

R3D does not generate shapes: you build them, or load them (chapter 11). The examples use three small
generators. A floor made of many small squares rather than two big triangles matters for per-vertex lighting:
light can only change from one vertex to the next.

@snippet grid | A subdivided floor.

@snippet box | A cube with one normal per face.

@snippet sphere | A UV sphere.

Turning the generated arrays into meshes, with the extra data the renderer can use:

@snippet meshes | The floor and the box of the examples.

## Drawing meshes

`r3_draw_mesh(ctx, mesh, model)` transforms the mesh by `model`, then by the camera, and draws it. The same mesh
can be drawn any number of times with different matrices. Normals are transformed by the model matrix and
renormalised, so they are exact under rotation and even scaling and lean a little under uneven scaling.

@snippet draw_scene | Drawing one floor, one box and one sphere.

@fig scene | The scene drawn by the code above, with the camera and lights of the next chapter. | 11

## Clipping and culling

Triangles that cross the edge of the view are cut along it; triangles wholly outside one of the planes are
dropped. That works for every mesh. A mesh with a bounding sphere is also tested as a whole first: if the sphere,
placed by the model matrix and the camera, is outside any plane, the mesh is skipped before a single vertex is
transformed. `r3_mesh_build_bounds` computes the sphere; the loaders do it for you.

The far plane is off by default. With it, nothing beyond the given distance is drawn, which saves the time those
distant triangles would take:

@snippet far_plane | Nothing further than 12 units.

@figures far_none | Without a far plane ; far_plane | With a far plane at 12 units | The same field of boxes, without and with the far plane. Distant boxes and the far end of the floor are cut off.

Skipping by bounds never changes a pixel: the sphere grows with whatever the model matrix stretches, so a
skipped mesh could not have drawn anything. A mesh whose vertices move (an animated one) needs its bounds
recomputed when they do; `r3_skin_apply` does that for IQM models.

## Prepared meshes

`r3_draw_mesh` is two steps: transform and light the vertices into the context's scratch, then draw the
triangles. `r3_prepare_mesh` does the first step into an array you give it, and `r3_draw_prepared_mesh` the
second. That is useful when several contexts draw the same mesh in the same frame - the threads of chapter 12
- since the vertex work is then done once:

```c
static r3_clip_vertex level_vertices[MAX_VERTICES];      /* one per vertex of the mesh */
r3_prepare_mesh(&ctx, &level, &identity, level_vertices); /* after the camera and lights are set */
r3_draw_prepared_mesh(&ctx, &level, level_vertices);      /* only reads level_vertices */
```

# Textures and surfaces

## Textures

An `r3_texture` points at RGB565 texels. Its width and height are powers of two, given as exponents:
`width_bits = 6` is 64 texels. Texel rows run top-down, and coordinates outside 0..1 wrap around, so a texture
repeats. Sampling picks the nearest texel.

| `r3_texture` field | Meaning |
|---|---|
| `texels` | `1 << (width_bits + height_bits)` RGB565 texels, then the mipmap levels if any |
| `width_bits`, `height_bits` | log2 of the size |
| `alpha` | Optional coverage per texel, same layout; 255 = solid, `NULL` = all solid |
| `mip_levels` | How many smaller levels follow the base; 0 = none |

```c
static uint16_t texels[64 * 64];
fill_with_my_image(texels);                       /* your pixels, converted to RGB565 */
r3_texture wall = { texels, 6, 6, NULL, 0 };      /* 64 x 64, no alpha, no mipmaps */
```

## Mipmaps

A texture seen from far away covers few pixels with many texels, and nearest-texel sampling then picks a
different texel almost at random every frame: the surface shimmers. Mipmaps are smaller copies of the texture -
each half the size of the one before - and every span of 16 pixels reads the level whose texels come closest to
one per pixel.

`R3_MIP_TEXELS(width_bits, height_bits)` is the room the texture needs with all its levels (about 4/3 of the
base). `r3_texture_build_mips` fills the levels in place and sets up the texture:

```c
static uint16_t texels[R3_MIP_TEXELS(6, 6)];      /* base level first, room for the rest after it */
fill_with_my_image(texels);                       /* only the 64 x 64 base level */
r3_texture wall;
r3_texture_build_mips(&wall, texels, NULL, 6, 6, 0);
```

@snippet mipmaps | The same texture with and without its levels.

@figures mip_off | Without mipmaps: moiré in the distance ; mip_on | With mipmaps | A checkerboard floor running to the horizon.

For textures with alpha, pass the alpha array too, and the `alpha_cut` the texture will be drawn with: the levels
are then rescaled so that the same share of each stays solid, and a grate keeps its bars in the distance.

## Transparency

Three fields of `r3_mesh` decide how its pixels reach the buffer:

| Setting | Effect | Use for |
|---|---|---|
| `alpha_cut = 128` | Texels with alpha below the cut are not drawn and write no depth; the rest are opaque | Fences, grates, foliage |
| `blend = R3_BLEND_ALPHA` | `colour * a + pixel * (1 - a)` | Glass, water, smoke |
| `blend = R3_BLEND_ADD` | `pixel + colour * a`, saturating | Fire, sparks, glows, lasers |
| `transparency` | ALPHA and ADD: fades the mesh as a whole (0 = the texture's alpha, 255 = invisible) | Fading objects in and out |

@snippet grate_texture | A texture with holes.

@snippet blend_modes | One thin box, drawn three ways.

@fig blending | Left to right: alpha cut, ALPHA blending, ADD blending. | 11

> ALPHA and ADD meshes are depth tested but write no depth. Draw them after everything opaque, and ALPHA ones from far to near - otherwise a near pane drawn first hides a far one behind it, or the far one is blended on top of the near one.

## Lightmaps

A lightmap is baked light: an `r3_texture` read with the vertices' second coordinates (`lightmap_u`,
`lightmap_v`), whose colour is added to the vertex lighting before the texture is multiplied by it. Bake it in
any tool, or compute it, as here:

@snippet lightmap | A pool of warm light on the floor.

@fig lightmap | The floor with the lightmap and a dim ambient light; no lights are set. | 11

## Normal maps

A normal map gives every texel its own surface direction, so a flat wall lit from the side shows the relief of
its bricks. R3D's normal mapping rides on the vertex lighting: each vertex works out where its diffuse light
comes from in the surface's own frame, and each pixel tilts that light by its normal. It needs tangents - the
direction of +u on the surface at every vertex - which `r3_mesh_build_tangents` computes from the texture
coordinates.

@snippet normal_map | A height map turned into a normal map.

@figures normal_off | Plain vertex lighting ; normal_on | With the normal map | A brick wall lit by a lamp low on its left.

`r3_normal_map_from_rgb` takes an ordinary normal map image instead (OpenGL / Blender convention, or DirectX with
`green_down = 1`). A flat normal map gives exactly the picture without one; a normal-mapped mesh costs about 1.6
times a plain one per pixel.

# Lighting and shadows

## Lights

Lighting is computed at the vertices and interpolated across each triangle (Gouraud shading). The light at a
vertex is `ambient` plus, for every light, its colour times the cosine between the normal and the direction to
the light; each channel is then capped at 1. A context holds up to `R3_MAX_LIGHTS` (8) lights.

| `r3_light` field | Directional | Point |
|---|---|---|
| `type` | `R3_LIGHT_DIRECTIONAL` | `R3_LIGHT_POINT` |
| `direction` | Where the light travels (normalised) | - |
| `position` | - | Where the lamp is |
| `range` | - | Distance at which it fades to nothing, as `(1 - d / range)^2` |
| `color` | 0..1 or more; brighter colours saturate sooner | same |

@snippet camera_and_lights | The camera and lights of most examples.

@figures3 light_ambient | Ambient only ; light_sun | Ambient and sun ; light_lamp | Ambient and lamp | The same scene under each light.

> Because light is computed per vertex, a big triangle cannot show a pool of light in its middle. Subdivide surfaces that point lights shine on (the grid of the examples, or `subdivide` in the .map loader), or use a lightmap or a normal map.

## Stencil shadows

A shadow volume is the region a mesh hides from a light: R3D extrudes the mesh's silhouette away from the light
and counts, in the stencil buffer, where the volume lies behind the visible surface. `r3_apply_shadows` then
darkens those pixels.

@snippet shadows | Shadows in three steps.

@fig shadows | The box's shadow on the floor. | 11

What shadow volumes need:

- a stencil buffer in `r3_init`
- `r3_mesh_build_adjacency` on every caster, and closed casters (no holes, every edge shared by two triangles)
- scratch for twice the caster's vertex count
- an extrusion long enough to reach every surface the shadow can fall on
- `shadow_brightness`: 0 is black, 256 no shadow; 128 by default

`r3_mesh_build_adjacency` compares every edge with every other one: build it once when loading, not every frame.

# Fog and the far plane

## Distance fog

Fog fades every mesh, sprite and 3D line into a colour between two distances along the view direction. Opaque
and ALPHA surfaces fade to the colour; ADD surfaces fade out instead, so that fire does not light the fog up.
Clear the frame with the same colour so the sky matches.

@snippet fog | Fog from 4 to 18 units.

@fig fog | The field of boxes in fog. | 11

`end <= start` turns fog off, as `r3_init` leaves it. The UI and `r3_fill_rect` are never fogged.

## Fog and the far plane together

Beyond the fog's end everything is fog colour anyway, so a far plane there costs nothing in looks and saves the
time of drawing what cannot be seen:

```c
r3_set_fog(&ctx, haze, 10.0f, 40.0f);
r3_set_far_plane(&ctx, 40.0f);
r3_clear(&ctx, haze);
```

With the frame drawn in the order of section 2.4, the pixels are exactly those without the far plane,
with one exception: shadows no longer darken surfaces beyond it, since those surfaces are not drawn.

# Sprites and particles

## Sprites

A sprite is a square that always faces the camera: a glow, a particle, a distant tree. `r3_draw_sprites` draws
an array of them with one texture and one blend mode. Sprites are unlit: their colour is the texture times their
tint.

| `r3_sprite` field | Meaning |
|---|---|
| `position` | Centre, world space |
| `size` | Full width in world units |
| `r`, `g`, `b` | Tint, 255 = the texture's colour |
| `a` | Opacity, multiplies the texture's alpha |

```c
r3_sprite glow = { { 0, 1.5f, 0 }, 0.8f, 255, 200, 120, 255 };
r3_draw_sprites(&ctx, &glow, 1, &disc, R3_BLEND_ADD, 0);   /* texture, blend, alpha_cut */
```

## Particle emitters

`r3d_particles.h` spawns, moves and draws particles as sprites, in arrays you provide. An emitter is described by
an `r3_emitter_desc`: where particles start, in which directions and how fast they leave, how long they live,
how gravity and drag move them, and how their size, colour and opacity change from birth to death.

@snippet particles | A fire and its smoke, simulated for two and a half seconds.

@snippet particles_draw | Drawing them.

@fig particles | Fire (ADD) and smoke (ALPHA) over a floor lit by a point light at the fire. | 11

`r3_emitter_burst(&emitter, n)` spawns `n` particles at once, for explosions and impacts; set `rate` to 0 for an
emitter that only bursts. The same seed and the same time steps always give the same particles. ALPHA emitters
are sorted far to near when drawn.

# Lines and wireframes

`r3_draw_lines` draws world-space lines, two points per line; `r3_draw_mesh_wireframe` draws the edges of a
mesh's triangles; `r3_draw_line_2d` draws pixel lines over the finished frame. 3D lines are one pixel wide,
unlit, fogged and clipped like meshes.

@snippet lines | A sphere with its wireframe, coordinate axes and two 2D lines.

@fig lines | The wireframe stays on its own surface; the axes, drawn always_visible, show through the sphere. | 11

| `r3_line_style` field | Meaning |
|---|---|
| `color` | RGB565 |
| `blend`, `transparency` | As for meshes; ALPHA and ADD lines write no depth |
| `always_visible` | No depth test and no depth write: gizmos, selections, cursors |
| `back_faces` | Wireframes: also the edges of triangles facing away |

A wireframe drawn over its own mesh stays visible even at grazing angles. Other lines win only a near tie with a
surface: lift a line drawn onto a surface a little, or make it `always_visible`. Give the mesh adjacency so that
an edge two triangles share is drawn once; ALPHA and ADD wireframes otherwise show shared edges brighter.

# The user interface

`r3d_ui.h` is an immediate-mode UI: there are no widget objects. Every frame you call the widgets in order, and
each one draws itself and answers at once - a button returns 1 on the frame it is pressed, a checkbox and a
slider change the value you pass them.

@snippet ui | An options panel and an FPS counter.

@fig ui | The panel over the scene. | 11

The platform layer fills in an `r3_ui_input` every frame:

| `r3_ui_input` field | Meaning |
|---|---|
| `mouse_x`, `mouse_y` | Mouse position in buffer pixels (outside the buffer, e.g. -1, when there is no mouse) |
| `mouse_down` | The primary button is held |
| `up`, `down`, `left`, `right` | 1 on the frame the key or pad direction goes down |
| `activate`, `back` | 1 on the frame your confirm or cancel key (Enter, Escape, a pad button) goes down |

The mouse clicks on release over the widget it went down on. Keys and pads move a focus with up and down,
press with activate, and change sliders and checkboxes with left and right. A widget is known by its label;
two widgets with the same text tell themselves apart with a suffix that is not shown: `"Play##1"`, `"Play##2"`.
Colours, padding and the panel's opacity are in `ui.style`; `r3_ui_init`'s `scale` multiplies the 6 x 8 font.

> A panel with height 0 fits itself to what it held in the previous frame, so on the very first frame it has no background yet. That is why the example runs two frames.

# Loading models

## Common rules

The loaders in `r3d_model.h` share these rules:

- They read a buffer in memory: read the file yourself (or map it, or take it from a pak file) and pass the bytes and their length. No terminating zero is needed.
- They return 1 on success. On failure they return 0 and say why in `params.error`; malformed input never makes them read outside the buffer.
- The result is in engine space: Y up, front faces counter-clockwise, texture row 0 at the top.
- Every mesh gets its bounding sphere; normal-mapped materials get tangents.
- They allocate through `R3D_REALLOC` and `R3D_FREE` (`realloc` and `free` unless you define both when compiling the loader files). Free a model with `r3_model_free`, a map with `r3_map_free`, a skin with `r3_skin_free`.
- A model holds one mesh per material (more when a material passes 65535 vertices). Its scratch needs at least `max_vertex_count` vertices.

## Materials and textures

The loaders know nothing about image files. For every material they call your resolver, which returns the
texture to draw it with, or `NULL` for white. It may also change the material: hide it, make it translucent,
give it a normal map.

@snippet resolver | A resolver that prints what it is asked for.

| `r3_material` field | Meaning |
|---|---|
| `name` | OBJ: the `usemtl` name; MAP: the texture name; IQM: the material string |
| `texture_file` | OBJ: `map_Kd` from the MTL file |
| `alpha_file`, `normal_file` | OBJ: `map_d` and `map_Bump` / `norm` |
| `diffuse` | OBJ: `Kd` |
| `hidden` | Set to 1 to drop the material's geometry (MAP tool textures start hidden) |
| `blend`, `alpha_cut`, `transparency` | Copied to every mesh of the material |
| `normal_map` | Set it to normal-map the material; the loader builds the tangents |

`r3_load_params` also holds `scale` (engine units per file unit), `up_axis` (to override the format's own up
axis) and, for .map files, `subdivide`.

## Wavefront OBJ

`r3_load_obj` reads an OBJ file and optionally its MTL file. Polygons are split into triangles, negative indices
work, and corners without a normal get a smooth one.

@snippet load_obj | Loading and drawing Suzanne.

@fig obj | Blender's Suzanne from tests/assets/suzanne.obj, with the checkerboard as its texture. | 10

## Quake .map

`r3_load_map` reads Quake, Quake 2/3 and Valve 220 maps as written by TrenchBroom and other editors. Brushes
become polygons, grouped per entity and material, and the entities' keys stay readable:

```c
r3_load_params params = { resolve };
params.subdivide = 64;            /* cut faces into 64-unit cells, so vertex lighting has vertices */
r3_map map;
if (r3_load_map(&map, text, size, &params)) {
    for (int e = 0; e < map.entity_count; e++) {
        const r3_map_entity *entity = &map.entities[e];
        r3_vec3 origin;
        if (!strcmp(entity->classname, "light") && r3_map_point(&map, entity, "origin", &origin))
            add_my_light(origin, r3_map_value(entity, "light"));
    }
    /* draw map.model.meshes like any model's */
}
```

One map unit is 1/32 of an engine unit unless `params.scale` says otherwise. Tool textures (`clip`, `trigger`,
`nodraw` and the like) are hidden, and textures whose name starts with `{` are alpha cut, the Half-Life
convention. The picture on the first pages of this manual is a .map level.

## IQM skeletal animation

`r3_load_iqm` reads an IQM model with its skeleton and animations into an `r3_skin`. Every animated copy of it is
an `r3_skin_instance`, with vertices of its own:

```c
r3_skin skin;
r3_load_iqm(&skin, data, size, &params);
r3_skin_instance hero;
r3_skin_instance_init(&hero, &skin);
int walk = r3_skin_find_animation(&skin, "walk");

/* every frame */
r3_skin_sample(&hero, walk, seconds);     /* the pose at this time; looping animations wrap */
r3_skin_apply(&hero);                     /* moves the vertices (and the bounds) */
for (int i = 0; i < skin.model.mesh_count; i++)
    r3_draw_mesh(&ctx, &hero.meshes[i], &hero_matrix);
```

`r3_skin_sample` with a negative animation gives the bind pose.

# Drawing on several threads

R3D starts no threads, but one frame can be drawn by several. Every thread gets a context of its own over the
same buffers and draws the whole frame into a band of rows; `r3_set_band` limits a context to its rows. Every
pixel is worked out the same way whichever band it falls in, so the threads together give exactly the picture
of one.

@dia diagram_bands | A frame on four threads. | 16

@snippet bands | Four bands, drawn one after the other here; on four threads in a real program.

@fig bands | The bands of the code above. The picture is the same as drawn in one go. | 11

The vertex work is better shared out than repeated in every band: prepare each mesh once (any thread, any mesh),
wait for all of them, then let every band draw from the prepared vertices:

```c
/* once per frame, on one thread: camera, lights and fog in ctx; particles sorted */
r3_emitter_prepare(&ctx, &fire);

/* the threads share these out, then wait for each other */
r3_prepare_mesh(&ctx, &level, &identity, level_vertices);

/* on thread i of n */
r3_context band = ctx;                        /* same buffers, camera, lights and fog */
band.scratch = my_scratch[i];                 /* shadow volumes use it */
r3_set_band(&band, height * i / n, height * (i + 1) / n);
r3_clear(&band, sky);
r3_draw_prepared_mesh(&band, &level, level_vertices);
r3_draw_shadow_volume(&band, &crate, &crate_matrix, &band.lights[0], 40.0f);
r3_apply_shadows(&band);
r3_emitter_draw_prepared(&band, &fire);

/* after all threads */
ctx.blend_phase = band.blend_phase;           /* every band ends on the same phase */
```

In the Windows demo, 16 threads on 8 cores draw a frame 3.3 times faster than one at 320 x 180, and 5.4 times
faster at 1920 x 1080.

# Platforms and performance

## What the renderer needs

- **A floating-point unit.** The per-pixel loop is integer, but vertex work, triangle setup and the perspective divide every 16 pixels are single-precision floats. Without an FPU it runs on soft-float, very slowly.
- **A 32-bit `int`**, which rules out 8- and 16-bit machines.
- **Memory:** 5 bytes per pixel and 76 bytes of scratch per vertex.
- **A way to show RGB565**, or a conversion pass where the display wants another format. Byte order does not matter.

The loaders read binary files byte by byte, so they work the same on big-endian CPUs and on CPUs that fault on
unaligned access.

## Making frames faster

- Lower the resolution: the cost of the pixels grows with their number, and many targets scale the picture up for free.
- Give meshes bounds and set a far plane, so that what cannot be seen costs nothing.
- Split big scenes into several meshes, so that bounds can skip the parts out of view.
- Use mipmaps on large textures: the texels then stay in the cache.
- Subdivide only where vertex lighting needs it; every vertex costs its lighting.
- Draw on several threads where there are cores.
- Normal maps cost about 60% more per pixel and fog about 17% on a fogged scene; turn them off where they do not show.

On one core of a desktop CPU, the scene on the first page takes 5 to 8 ms at 480 x 270, depending on the CPU,
and the benchmark scene in `demo.c` under 1 ms at 320 x 240.

# API reference

## r3d.h: setup and frame

| Function | Description |
|---|---|
| `r3_init(ctx, width, height, color, depth, stencil, scratch, capacity)` | Ties a context to its buffers and resets it: identity camera, no lights, no fog, no far plane, shadow brightness 128. `stencil` may be `NULL` |
| `r3_set_camera(ctx, &view, fov_y, near)` | View matrix, vertical field of view in radians, near plane |
| `r3_set_far_plane(ctx, far)` | Nothing beyond `far`; 0, negative, NaN or infinity turn it off |
| `r3_set_fog(ctx, color, start, end)` | Distance fog; `end <= start` turns it off |
| `r3_set_band(ctx, y_begin, y_end)` | Limits all drawing and clearing to these rows |
| `r3_clear(ctx, color)` | Clears colour, depth and stencil (in the band) |
| `r3_rgb565(r, g, b)` | Packs 0..255 components into RGB565 |

Context fields you set directly: `ambient` (`r3_vec3`), `lights[]` and `light_count`, `shadow_brightness`.

## r3d.h: meshes and textures

| Function | Description |
|---|---|
| `r3_draw_mesh(ctx, mesh, &model)` | Transforms, lights and draws a mesh |
| `r3_prepare_mesh(ctx, mesh, &model, vertices)` | The vertex half of `r3_draw_mesh`, into the caller's array |
| `r3_draw_prepared_mesh(ctx, mesh, vertices)` | The drawing half, reading prepared vertices |
| `r3_mesh_build_bounds(mesh)` | Bounding sphere from the vertices |
| `r3_mesh_build_adjacency(mesh, adjacency)` | Edge neighbours, 3 `int32_t` per triangle; needed by shadow volumes |
| `r3_mesh_build_tangents(mesh, tangents)` | 4 floats per vertex, for normal maps |
| `r3_texture_build_mips(tex, texels, alpha, wbits, hbits, cut)` | Builds the mipmap levels in place and fills in `tex` |
| `r3_mip_chain_size(wbits, hbits)` | Texels with all levels (`R3_MIP_TEXELS` as a constant) |
| `r3_normal_map_from_rgb(map, xyz, rgb, wbits, hbits, green_down)` | Normal map from an image |
| `r3_normal_map_from_height(map, xyz, height, wbits, hbits, strength)` | Normal map from a height map |
| `r3_normal_map_build_mips(map, xyz)` | Mipmap levels of a normal map |

## r3d.h: shadows, sprites, lines and 2D

| Function | Description |
|---|---|
| `r3_draw_shadow_volume(ctx, mesh, &model, &light, extrusion)` | Counts a mesh's shadow volume into the stencil |
| `r3_apply_shadows(ctx)` | Darkens the counted pixels and clears the stencil |
| `r3_draw_sprites(ctx, sprites, count, texture, blend, alpha_cut)` | Camera-facing squares |
| `r3_draw_lines(ctx, points, count, &style)` | World-space lines, two points each |
| `r3_draw_mesh_wireframe(ctx, mesh, &model, &style)` | A mesh's edges |
| `r3_draw_prepared_mesh_wireframe(ctx, mesh, vertices, &style)` | The same from prepared vertices |
| `r3_draw_line_2d(ctx, x0, y0, x1, y1, color, alpha)` | A pixel line, both ends included, no depth |
| `r3_fill_rect(ctx, x, y, width, height, color, alpha)` | A pixel rectangle, no depth |

## r3d.h: maths

| Function | Description |
|---|---|
| `r3_vec3_make`, `r3_vec3_normalize` | Vectors |
| `r3_mat4_identity`, `_translation`, `_scale`, `_rotation_x/_y/_z` | Matrices |
| `r3_mat4_multiply(&a, &b)` | `a * b`: `b` acts first |
| `r3_mat4_look_at(eye, target, up)` | View matrix |
| `r3_mat4_inverse_affine(&m)` | Inverse of a rigid or scaled transform |

## r3d_particles.h

| Function | Description |
|---|---|
| `r3_emitter_init(e, &desc, particles, sprites, capacity, seed)` | Sets up an emitter over the caller's arrays |
| `r3_emitter_update(e, seconds)` | Ages, moves and spawns; large steps are split |
| `r3_emitter_burst(e, count)` | Spawns up to `count` particles at once |
| `r3_emitter_draw(ctx, e)` | Sorts (ALPHA) and draws |
| `r3_emitter_prepare(ctx, e)`, `r3_emitter_draw_prepared(ctx, e)` | The same in two steps, for bands |
| `r3_particle_disc(tex, texels, alpha, bits, hardness)` | A soft round sprite texture |

| `r3_emitter_desc` field | Meaning |
|---|---|
| `rate` | Particles per second; 0 = bursts only |
| `position`, `position_spread` | Centre and half size of the box they start in |
| `direction`, `spread` | Main direction and cone half angle (radians; π or more = all directions) |
| `speed_min/max`, `life_min/max` | Ranges, chosen per particle |
| `gravity`, `drag` | Acceleration; share of speed lost per second |
| `size_start/end`, `color_start/end`, `alpha_start/end` | From birth to death, linearly |
| `texture`, `blend`, `alpha_cut` | How they are drawn |

## r3d_ui.h

| Function | Description |
|---|---|
| `r3_ui_init(ui, ctx, scale)` | Default style; `scale` multiplies the 6 x 8 font |
| `r3_ui_begin(ui, &input)`, `r3_ui_end(ui)` | Around the widgets of one frame |
| `r3_ui_panel_begin(ui, title, x, y, width, height)`, `r3_ui_panel_end(ui)` | A titled panel; height 0 fits the contents |
| `r3_ui_button(ui, label)` | 1 when pressed |
| `r3_ui_checkbox(ui, label, &value)` | 1 when changed |
| `r3_ui_slider(ui, label, &value, min, max)` | 1 when changed |
| `r3_ui_progress(ui, fraction)`, `r3_ui_separator(ui)`, `r3_ui_label(ui, format, ...)` | Display widgets |
| `r3_ui_text(ui, x, y, color, format, ...)` | Free text anywhere, with a shadow |
| `r3_ui_text_width(ui, text)`, `r3_ui_line_height(ui)` | Measuring text |

## r3d_model.h

| Function | Description |
|---|---|
| `r3_load_obj(model, obj, obj_size, mtl, mtl_size, &params)` | OBJ (+ MTL, may be `NULL`) |
| `r3_model_free(model)` | Frees a model |
| `r3_load_map(map, text, size, &params)`, `r3_map_free(map)` | Quake .map |
| `r3_map_value(entity, key)` | An entity's value, or `NULL` |
| `r3_map_point(map, entity, key, &out)` | An `"x y z"` value in engine space |
| `r3_load_iqm(skin, data, size, &params)`, `r3_skin_free(skin)` | IQM with skeleton and animations |
| `r3_skin_find_animation(skin, name)` | Index of an animation, or -1 |
| `r3_skin_instance_init(instance, skin)`, `r3_skin_instance_free(instance)` | An animated copy |
| `r3_skin_sample(instance, animation, seconds)` | The pose at a time (negative animation: bind pose) |
| `r3_skin_apply(instance)` | Moves the instance's vertices to the pose |

# Common mistakes

| What you see | Why | What to do |
|---|---|---|
| A mesh is not drawn at all | It has more vertices than the scratch array | Raise `scratch_capacity` to `max_vertex_count` (twice for shadows) |
| A mesh is invisible from the front but visible from behind | Its triangles run clockwise | Swap two indices of every triangle |
| A model is on its side | The file uses another up axis | Set `params.up_axis` |
| Distant surfaces shimmer | No mipmaps | `r3_texture_build_mips` |
| Distant surfaces flicker through each other | Depth precision | Move the near plane out |
| A point light does not light the middle of a floor | Lighting is per vertex | Subdivide the floor |
| Glass hides what is behind it | Drawn before the opaque scene, or near before far | Opaque first, translucent far to near |
| No shadows | No stencil, no adjacency, an open mesh, or too short an extrusion | See section 6.2 |
| The background shows through the fog | The clear colour differs from the fog colour | Clear with the fog colour |
| The UI panel has no background in the first frame | Height 0 fits the previous frame | Expected; or give it a height |
| Animated meshes vanish at the edge of the view | Bounds from the bind pose | Call `r3_skin_apply` (it updates them), or recompute with `r3_mesh_build_bounds` |
