# PyVkGame

A GPU-first graphics library for Python games. The core is native C++20 on
Vulkan 1.3; the API is Python (nanobind bindings).

> **Status: v2 rewrite in progress** (branch `v2`). The original pure-Python
> prototype (0.1) is on `main`.

## Goals

- Use the GPU as much as possible: bindless textures, instanced batches, few
  draw calls, and work submitted from C++, not Python.
- Simple 2D rendering for games (sprites, tilemaps, text, render targets,
  resolution-independent scaling).
- A complete shader pipeline for custom effects: **SPIR-V** is the contract.
  GLSL is compiled by the built-in glslang plugin; Slang and HLSL are optional plugins.
- RTX extras when available: DLSS (Streamline) and ray tracing.
- Graphics, window and input only — audio lives in a separate library.

## Requirements

- Python ≥ 3.12
- A Vulkan 1.3 driver (NVIDIA, AMD, Intel, or Mesa lavapipe for software rendering)
- To build from source: CMake ≥ 3.24, a C++20 compiler (MSVC 2022, GCC 12+, Clang 15+), Ninja recommended

Third-party C++ dependencies (Vulkan-Headers, volk, Catch2, and more in later
milestones) are fetched automatically by CMake.

## Build and install

```bash
python -m venv .venv && source .venv/bin/activate   # Windows: .venv\Scripts\activate
pip install ".[dev]"
python -m pyvkgame.info        # Vulkan environment report (add --json for bug reports)
pytest
```

C++ tests:

```bash
cmake -S . -B build/dev -G Ninja -DPYVKGAME_BUILD_TESTS=ON
cmake --build build/dev
ctest --test-dir build/dev --output-on-failure
```

## Layout

```
src/        native core (C++20)
bindings/   nanobind module (pyvkgame._core)
python/     Python package
shaders/    built-in GLSL shaders (compiled to SPIR-V at build time)
tests/      cpp/ (Catch2) and python/ (pytest)
cmake/      dependency pins
```

## Roadmap

| Milestone | Content |
|-----------|---------|
| M0 | Build system, CI, Vulkan environment probe |
| M1 | Window, device, swapchain, frames in flight, resize, fullscreen |
| M2 | Memory (VMA), textures, bindless heap, shader compiler plugins, pipelines |
| M3 | 2D renderer: sprite batch, atlas, text, render targets, logical resolution |
| M4 | Input (gamepad, text, action map), app loop |
| M5 | Frame graph and custom effects with hot reload, Slang and HLSL plugins |
| M6 | DLSS (Streamline) and ray tracing |

## License

MIT
