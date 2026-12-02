# Platforms

What decides whether R3D runs well somewhere, and where that puts the old and new machines. The renderer needs
C99, `stdint.h` and five libc functions (`sqrtf`, `sinf`, `cosf`, `tanf`, `ceilf`); it allocates nothing and
does no I/O, so it compiles almost anywhere. Four things decide whether it is usable there.

## What decides it

1. **A floating-point unit.** The per-pixel loop is integer, but everything around it is `float`: the vertex
   transform and lighting, the triangle setup, the edges of every scanline and the perspective divide every
   16 pixels (`shaded_span` in [r3d.c](../r3d.c)). All of it is single precision - there is no `double` in the
   renderer, which suits single-precision FPUs. Without an FPU the same code runs on soft-float and is very
   slow: those machines need a fixed-point setup path.
2. **A 32-bit `int`.** `light_r >> 31` and `y * ctx->width` (76 800 at 320x240) break with a 16-bit `int`,
   which rules out the 8- and 16-bit machines.
3. **Memory: 5 bytes a pixel** (2 colour, 2 depth, 1 stencil) plus 64 bytes of scratch per vertex
   (`r3_clip_vertex`, which carries the normal-mapping values too).

   | Resolution | Memory |
   |---|---|
   | 160x120 | 94 KB |
   | 240x160 | 188 KB |
   | 320x240 | 375 KB |
   | 480x272 | 638 KB |
4. **Pixel format.** The colour buffer is RGB565, written in three places (`r3_rgb565`, `shaded_span`,
   `r3_apply_shadows`). Where the display takes 565 the buffer is copied out as it is; elsewhere it needs a
   conversion pass. The renderer does not depend on byte order, so big-endian CPUs work as they are.

The loaders ([r3d_model.h](../r3d_model.h)) read binary input byte by byte, so files load the same on big-endian
CPUs and on those that fault on unaligned access. The `.map` loader clips brushes in `double`; on a machine
without an FPU that is slow, but it only runs while loading.

**Measured:** 0.94 ms a frame for the demo at 320x240 (MSVC `/O2`, x64, one thread). The demo is a light scene,
a floor and two cubes with shadows. Figures for older machines below are estimates of the order of magnitude,
not measurements.

## 1. Runs as it is: only a way to show the buffer is missing (FPU and enough RAM)

**Current machines**
- Windows, Linux, macOS (x64 and ARM64) through SDL3, or Win32 GDI (`BI_BITFIELDS` shows 565 directly).
- The web through Emscripten/WASM, converted to RGBA8888.
- Android and iOS through SDL.
- Raspberry Pi: the Linux framebuffer is often 16-bit.
- Linux retro handhelds (Anbernic, Miyoo).
- **A libretro core**: one backend reaches everything RetroArch runs on, and `RETRO_PIXEL_FORMAT_RGB565` is the
  renderer's own format.

**Microcontrollers with an FPU**
- **ESP32 with an ILI9341/ST7789 SPI display**: the demo's 320x240 565 is that display's native format (with a
  byte swap over SPI). Without PSRAM the full buffer does not fit.
- **RP2350** (520 KB RAM, M33 FPU): 375 KB fits, a second colour buffer does not.
- STM32F4/F7/H7, Teensy 4.x.
- **Playdate**: 1-bit display, so it needs dithering.

**Homebrew consoles**
- **Dreamcast**: a native 565 framebuffer and a fast SH4 FPU - perhaps the best retro fit.
- **PSP**: native 5650 at 480x272.
- 3DS (400x240, 565), Switch (libnx 565), PS Vita, PS2, the original Xbox (nxdk).
- N64: needs a 5551 conversion, 4 MB RAM, slow.
- Wii/GameCube: through a texture upload.

**Old PCs and Macs**
- **DOS on a Pentium or 486DX**: DJGPP with a VESA 2.0 linear framebuffer in a 16-bit mode (native 565). VGA
  mode 13h needs a conversion to an 8-bit palette.
- **Windows 95/98**: DirectDraw or GDI; some cards are 555, not 565. MSVC 6 knows no C99 and has no `stdint.h`:
  use an older MinGW or Open Watcom, or rewrite a little.
- Classic PowerPC Mac: Retro68, a 1555 conversion.
- Amiga with a 68060, a Vampire or an RTG card; AGA also needs a chunky-to-planar conversion.

## 2. Needs a fixed-point setup path (no FPU)

- **GBA** (16.8 MHz, 240x160, BGR555): where a fixed-point path would matter most, as it has no 3D hardware.
- 386 / 486SX DOS, 68000-68030 without an FPU (Atari Falcon: native 16-bit true colour), Amiga without an FPU.
- RP2040, Cortex-M0/M3, ESP8266.
- PS1, Saturn, 3DO, Jaguar, 32X, NDS. These have 3D hardware or a coprocessor of their own, so software
  rendering there is mostly for its look.

## 3. Not realistic

NES, SNES, Mega Drive, C64, ZX Spectrum, Game Boy and 16-bit real-mode DOS (8086/286): a 16-bit `int`, too little
RAM and no fast multiply.

## Missing pieces

- **A platform layer**: a thin `platform_*.c` per target so `r3d.c` stays platform-free. SDL3 (desktop, web,
  mobile) and libretro give the most for the effort.
- **An `R3D_FIXED` build switch**: fixed-point vertex, triangle and scanline setup. This opens group 2.
- **Strip rendering**: drawing the frame in horizontal bands, so 320x40 bands need about 64 KB. On
  microcontrollers this decides whether it fits.
- **The pixel format as a macro**: 565, 555 and BGR555 chosen in one place instead of three.
- Indices are `uint16_t`, so a mesh holds at most 65 535 vertices; `r3_mesh_build_adjacency` is quadratic, so
  run it offline for large meshes.
