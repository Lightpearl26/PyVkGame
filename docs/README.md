# PyVkGame documentation

PyVkGame is a GPU-first library for 2D games in Python: a native C++20 core on Vulkan 1.3,
driven from Python through nanobind. It handles the window, input, 2D rendering, shaders,
compute, ray-traced lighting and NVIDIA Reflex/DLSS. Audio lives in a separate library.

## Start here

| Page | For |
|------|-----|
| [Getting started](getting-started.md) | Install, build options, a first window, the examples. |
| [Tutorial: Ember Crypt](tutorial/README.md) | A complete game built step by step, using every feature. |
| [API reference](reference.md) | Every class, function, parameter, default and enum value. |

## Guides

One topic per page, with all its options and the reasons behind them.

| Guide | Covers |
|-------|--------|
| [The game loop and `App`](guide/app-and-loop.md) | Fixed timestep, interpolation, hooks, options, hitches, writing your own loop. |
| [Window and input](guide/window-and-input.md) | Window modes, DPI, keyboard, mouse, gamepads, events, text input, actions, rebinding, input injection. |
| [2D drawing](guide/drawing-2d.md) | Canvas and scaling, sprites, textures, atlases, numpy batches, shapes, colours, blend modes, draw order, camera, text, render targets. |
| [Shaders, effects and compute](guide/shaders-and-effects.md) | The bindless layout, loading and caching shaders, push constants, pipelines, buffers, compute, storage textures, effects, post-processing, hot reload, Slang/HLSL. |
| [Ray queries](guide/ray-queries.md) | 2D lights and soft shadows, line of sight, geometry, scenes and instances. |
| [NVIDIA Reflex and DLSS](guide/streamline.md) | Optional Streamline module: setup, DLLs, Reflex modes, DLSS quality modes, motion vectors. |
| [Debugging, testing and performance](guide/debugging-and-testing.md) | Validation, diagnostics, GPU debuggers, automated tests, performance rules, environment variables, limitations. |

## How PyVkGame works, in one page

```
Python (your game)                          C++ core                                GPU
─────────────────                           ────────                                ───
App / your loop ── poll_events() ─────────▶ GLFW window, input state, events
                ── draw_sprite / draw_text ▶ 64-byte sprite records in a frame buffer
                ── draw / apply / dispatch ▶ commands in submission order
                ── end_frame() ───────────▶ one command buffer:                    ▶ executes
                                              uploads, acceleration structure builds
                                              passes per target, compute dispatches
                                              post-effect chain, DLSS, present pass
```

- **The canvas.** The game draws into a canvas of a fixed *logical size*, scaled into the
  window at the end of the frame (fit, integer, stretch or DLSS).
- **Bindless.** Every texture is in one array that every shader can index; consecutive
  sprites become one instanced draw call whatever their textures.
- **SPIR-V is the contract.** GLSL is compiled by the built-in glslang; Slang and HLSL go
  through `slangc`/`dxc`; any other tool can be plugged in.
- **Submission order.** Draws, effects and compute dispatches run in the order you queue
  them, with automatic barriers. There is no frame graph that reorders work.
- **Safe lifetimes.** GPU objects are destroyed only once the GPU is done with them, and
  Python handles stay safe after the renderer closes.
- **Colour.** Everything is sRGB on the outside (textures, colours you pass, the window) and
  blended in linear light inside.

## Requirements in short

Python ≥ 3.12, a Vulkan 1.3 driver. Ray queries need an RTX-class GPU; Reflex and DLSS need
Windows, an NVIDIA RTX GPU and the Streamline SDK. Everything optional has a fallback.
