# PyVkGame

PyVkGame est une bibliothèque Python pour le prototypage rapide de jeux, basée sur GLFW et Vulkan.

## Nouvelle organisation du repository (2026)

- `src/pyvkgame/` : code source Python principal
- `include/` : headers + source C++ natif (`include/src/pyvkgame_streamline_native.cpp`)
- `bin/` : DLLs et binaires nécessaires à l’exécution Streamline
- `assets/` : assets externes (polices, images, sons)
- `tools/` : scripts/outils d’installation, build, maintenance
- `tests/` : tests unitaires et d’intégration
- `_TRASH/` : archives temporaires (à vider avant release)
- `build/`, `dist/` : artefacts de build (générés, ignorés par git)

## Gestion des dépendances

- Dépendances Python : gérées par `pyproject.toml` à la racine
- Dépendances natives : gérées par `pyproject.toml` et `setup.py` à la racine
- DLLs : placées dans `bin/` (auto-détection par le backend)

## Bonnes pratiques

- Ne jamais versionner les artefacts de build, DLLs, ou fichiers temporaires
- Utiliser le dossier `tests/` pour tous les futurs tests
- Nettoyer `_TRASH/` avant toute release ou commit majeur

PyVkGame est une bibliothèque Python pour le prototypage rapide de jeux, basée sur GLFW et Vulkan.

## Goals

- Keep the API straightforward for 2D/3D prototypes.
- Let users fully control their own game loop.
- Expose clear modules for video, input, audio, and assets.
- Avoid depending on pygame while keeping a familiar workflow.
- Provide a path toward a full Vulkan backend.

## Current structure

- `Display`: creates and owns the game window + renderer.
- `Clock`: frame delta timing and optional FPS cap.
- `EventQueue`: event pumping (`key_down`, `key_up`, mouse, close).
- `Surface`: CPU-side image buffer similar to `pygame.Surface`.
- `pyvkgame.audio`: basic sound playback.
- `pyvkgame.assets`: centralized cached asset loading.

## Backend

- Vulkan is the only supported backend.
- `DisplayConfig(backend="vulkan")` remains accepted for explicitness, and is now the default.
- The backend boots Vulkan instance, surface, swapchain, clear/present path, and upscaler integration hooks.

## Installation

```bash
pip install -e .
```

## Quick start

```python
import glfw

from pyvkgame import (
    Clock,
    Color,
    Display,
    DisplayConfig,
    EventQueue,
    EventType,
    NOFRAME,
    RESIZABLE,
    Rect,
    SRCALPHA,
    Surface,
    VSYNC,
)

display = Display(
    DisplayConfig(
        title="My Game",
        width=1280,
        height=720,
        backend="vulkan",
        flags=RESIZABLE | NOFRAME | VSYNC,
    )
)
clock = Clock()
events = EventQueue(display.window)

running = True
sprite = Surface(64, 64, flags=SRCALPHA)
sprite.fill(Color(255, 120, 40))

while running and not display.should_close():
    dt = clock.tick(target_fps=60)
    for event in events.pump():
        if event.type == EventType.WINDOW_CLOSE:
            running = False
        if event.type == EventType.KEY_DOWN and event.key == glfw.KEY_ESCAPE:
            running = False

    # update(dt)
    _ = dt

    display.begin_frame()
    display.clear(Color(20, 24, 32))
    display.blit(sprite, Rect(x=100, y=100, width=64, height=64))
    display.end_frame()

display.close()
```

See `demo_pyvkgame_square.py` for a runnable example.

## Flags

- Window flags: `FULLSCREEN`, `NOFRAME`, `RESIZABLE`, `HIDDEN`, `VSYNC`
- Surface flags: `SRCALPHA`

Examples:

```python
from pyvkgame import DisplayConfig, FULLSCREEN, NOFRAME, VSYNC

cfg = DisplayConfig(flags=FULLSCREEN | NOFRAME | VSYNC)
```

For smoother fullscreen pacing, prefer `VSYNC` and avoid a high fixed cap such as `target_fps=240` in the same loop.

```python
from pyvkgame import SRCALPHA, Surface

surface = Surface(256, 256, flags=SRCALPHA)
```

## Asset loading

```python
from pyvkgame import AssetManager, AudioEngine
from pyvkgame import Color

audio = AudioEngine()
assets = AssetManager(audio_engine=audio)

player_tex = assets.image("images/player.png")
main_font = assets.font("fonts/PressStart2P.ttf", 24)
title_text = assets.text("Hello Vulkan", main_font, color=Color(255, 255, 255))
laser = assets.sound("sounds/laser.wav")
laser.play()
```

`assets.image(...)` returns a blit-ready [Surface](src/pyvkgame/video/surface.py) cached by path and flags, while `assets.text(...)` renders a text surface from a font object or font path.

## Custom shaders (Vulkan)

You can register a custom fragment shader and apply it to all `blit` calls for the current renderer.

```python
import pyshader

from pyvkgame import Display, DisplayConfig

display = Display(DisplayConfig(backend="vulkan"))

passthrough_fragment = [
    ("co_entrypoint", "main", "fragment", {}),
    ("co_resource", "in_uv", "input", 0, "vec2"),
    ("co_resource", "out_color", "output", 0, "vec4"),
    ("co_resource", "tex", "texture", 0, "2d rgba8 f32"),
    ("co_resource", "samp", "sampler", 1, "sampler"),
    ("co_load_name", "tex"),
    ("co_load_name", "samp"),
    ("co_load_name", "in_uv"),
    ("co_call", "sample", 3),
    ("co_store_name", "out_color"),
    ("co_func_end",),
]

display.register_fragment_shader("passthrough", passthrough_fragment)
display.use_fragment_shader("passthrough")

# Disable and go back to the default pipeline:
# display.use_fragment_shader(None)
```

Notes:

- This feature requires `DisplayConfig(backend="vulkan")`.
- Shader resources are recreated automatically if the swapchain is recreated.
- If you already have SPIR-V bytes, use `display.register_fragment_shader_spirv(name, spirv)`.

## Roadmap

- Vulkan backend implementation for actual rendering and presentation.
- Sprite/text drawing API and batching.
- Better audio backend for music/streaming support.
- Built-in scene stack and transitions.
- Packaging templates for game projects.

## DLSS Native Module (Build)

To build and install the minimal native DLSS bridge from the repository root:

```powershell
pwsh -File tools/build_streamline_native.ps1
```

This script builds the native extension from `include/src/pyvkgame_streamline_native.cpp` and installs the latest wheel.

## Streamline Runtime DLLs (Auto-install)

You can automatically copy required Streamline runtime DLLs into the repository:

```powershell
PowerShell -File tools/install_streamline_runtime.ps1 -SdkBin "C:\path\to\streamline\bin"
```

This installs DLLs into `bin`.
When this folder exists, the DLSS backend auto-detects it without extra configuration.

Notes:

- Required DLLs: `sl.interposer.dll`, `sl.common.dll`
- Optional DLLs copied when available: `sl.dlss.dll`, `nvngx_dlss.dll`
- SDK/DLL distribution remains subject to NVIDIA licensing terms.
