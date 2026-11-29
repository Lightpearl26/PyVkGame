# Getting started

This page takes you from an empty folder to a window with a moving sprite, and lists every
build and install option.

## 1. Requirements

| What | Version | Notes |
|------|---------|-------|
| Python | ≥ 3.12 | One wheel (`cp312-abi3`) serves 3.12, 3.13 and later. |
| GPU driver | Vulkan **1.3** | NVIDIA, AMD and Intel drivers from 2022 on. On Linux without a GPU, Mesa's lavapipe/llvmpipe works (slowly). |
| Build tools (from source only) | CMake ≥ 3.24, a C++20 compiler | MSVC 2022 or newer (Build Tools are enough), GCC 12+, Clang 15+. Ninja is recommended. |
| Vulkan SDK | optional | Needed only for the **validation layer** (debugging) and for `slangc`/`dxc` (Slang and HLSL shaders). |
| NVIDIA Streamline SDK | optional, Windows | Only for Reflex and DLSS ([guide](guide/streamline.md)). |

The C++ dependencies (Vulkan-Headers, volk, GLFW, VMA, glslang, SPIRV-Reflect, stb_image,
FreeType, Catch2) are pinned and downloaded by CMake: nothing to install by hand.

Check your machine before anything else:

```bash
python -m pyvkgame.info          # after installing; --json for a bug report
```

It lists the Vulkan loader version, the validation layer, and for each GPU whether it meets
the baseline (dynamic rendering, synchronization2, descriptor indexing, buffer device address,
timeline semaphores) and whether it has ray queries.

## 2. Install

From the repository root (branch `v2`), in a virtual environment:

```bash
python -m venv .venv
.venv\Scripts\activate            # Linux/macOS: source .venv/bin/activate
pip install ".[dev]"              # or just "." without the test tools
```

`pip` runs scikit-build-core, which configures CMake, builds the native module
`pyvkgame._core` and installs the package with its type stubs (`_core.pyi`).

On Windows, the compiler must be on the environment. Either use a "Developer Command
Prompt", or call `vcvars64.bat` first:

```bat
call "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
pip install .
```

### Build options

| Option | How | Effect |
|--------|-----|--------|
| Debug build | `pip install . -Ccmake.build-type=Debug` | Assertions, debug symbols, validation **on by default**. |
| Release build | default | Validation off by default (turn it on with `PYVKGAME_VALIDATION=1`). |
| Streamline | `set PYVKGAME_STREAMLINE_SDK=C:\path\to\streamline-sdk` before `pip install` | Builds the Reflex/DLSS bridge. Without it the module is a stub that reports `available = False`. |
| No Streamline even if the variable is set | `pip install . -Ccmake.define.PYVKGAME_STREAMLINE=OFF` | Forces the stub. |
| C++ tests | `cmake -S . -B build/dev -G Ninja -DPYVKGAME_BUILD_TESTS=ON`, `cmake --build build/dev`, `ctest --test-dir build/dev` | Catch2 suite. Without Ninja on Windows: drop `-G Ninja`, add `--config Release` / `-C Release`. |

### Running the tests

```bash
pytest                            # window tests are skipped
tools\test_gui.bat                # Windows: everything, windows open on the desktop
tools/test_gui.sh                 # Linux: everything, inside a private Xvfb server
python tools/run_checks.py        # full report in reports/<date>/ (+ a zip to share)
```

`run_checks.py` accepts `--skip-tests`, `--skip-compilers`, `--skip-bench` and `--frames N`.

## 3. A first window

Two ways to write a game exist. **`App`** owns the loop for you; the **low-level API**
(`Window`, `Renderer`, `begin_frame()`/`end_frame()`) lets you write it yourself. Both are
complete: `App` is about 200 lines of Python on top of the low-level API.

### With `App` (recommended)

```python
import pyvkgame as pv


class Hello(pv.App):
    title = "Hello"
    logical_size = (640, 360)              # draw in 640×360, scaled to any window
    scale_mode = pv.ScaleMode.INTEGER      # whole-number scaling: crisp pixels
    scale_filter = pv.Filter.NEAREST

    def setup(self):
        self.x, self.y = 300.0, 160.0

    def update(self, dt):                  # 60 times per second, whatever the FPS
        dx, dy = self.actions.vector("left", "right", "up", "down")
        self.x += dx * 120 * dt
        self.y += dy * 120 * dt
        if self.actions.pressed("cancel"):  # Esc, Backspace, X or gamepad B
            self.quit()

    def render(self, alpha):               # once per displayed frame
        self.renderer.draw_rect(self.x, self.y, 24, 24, "#ffcf7a")
        self.renderer.draw_circle(320, 180, 60, (0.3, 0.6, 1.0), thickness=3)


Hello().run()
```

Things to notice:

- Every option (`title`, `logical_size`, …) can be a class attribute or a keyword argument:
  `Hello(vsync=False).run()`. The full list is in the [App reference](reference.md#app).
- `self.actions` already knows `up/down/left/right/confirm/cancel/menu` for keyboard and
  gamepad ([default bindings](reference.md#default_actionswindow---actionmap)).
- `update` gets a fixed `dt`; `render` gets `alpha` for interpolation
  ([guide](guide/app-and-loop.md)).

### With the low-level API

```python
import pyvkgame as pv
from pyvkgame import keys

window = pv.Window("Hello", 1280, 720)
with pv.Renderer(window, logical_size=(640, 360)) as renderer:
    x = 300.0
    while not window.should_close:
        window.poll_events()                      # input for this frame
        if window.keyboard.pressed(keys.ESCAPE):
            window.close()
        x += (window.keyboard.down(keys.RIGHT) - window.keyboard.down(keys.LEFT)) * 2
        if renderer.begin_frame():                # False while minimised
            renderer.draw_rect(x, 160, 24, 24, "#ffcf7a")
            renderer.end_frame()
```

The `with` block closes the renderer (waits for the GPU and frees everything) on exit.

## 4. Running the examples

Every example accepts `--frames N` to quit by itself.

| Command | Shows |
|---------|-------|
| `python examples/ember_crypt/main.py` | **The tutorial game**: every feature together ([tutorial](tutorial/README.md)). |
| `python examples/clear_color.py` | Window modes (F11 borderless, F10 exclusive fullscreen, V vsync). |
| `python examples/square.py` | Keyboard, analog gamepad and mouse movement, text input, last device. |
| `python examples/jrpg_bench.py` | ~6,000 tiles, 200 animated characters, a dialog box: the performance bench. |
| `python examples/shader_effect.py [image.png]` | A texture drawn through a custom GLSL effect. |
| `python examples/effects.py` | Compute game of life, colour grading, CRT, hot reload. |
| `python examples/lights2d.py` | Ray-traced 2D shadows (RTX-class GPU). `--dlss --reflex low_latency` for Streamline. |

## 5. Where to go next

- The [tutorial](tutorial/README.md) builds a complete game step by step.
- The [guides](README.md#guides) cover one topic each, with all their options.
- The [API reference](reference.md) lists every class, function and parameter.
