# 8. Post-processing, Slang and hot reload

**Introduces:** `load_effect` for post effects, `renderer.post_effects`, animating effect
parameters, automatically filled members (`resolution`, `time`), `pyvkgame.compilers`
(Slang/HLSL), hot reload and `shader_errors`, `debug_group`.

## Two post effects

After `render()`, `end_frame()` runs the canvas through `renderer.post_effects`, in order,
then scales the result into the window. Ember Crypt has two:

| Effect | File | Parameters |
|--------|------|------------|
| Colour grading | [`grade.frag`](../../examples/ember_crypt/shaders/grade.frag) | `saturation`, `contrast`, `tint`, `flash` |
| Vignette + grain | [`vignette.frag`](../../examples/ember_crypt/shaders/vignette.frag) or [`vignette.frag.slang`](../../examples/ember_crypt/shaders/vignette.frag.slang) | `strength` (+ `resolution`, `time` filled in) |

```glsl
// grade.frag
layout(push_constant) uniform Push {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    float saturation;
    float contrast;
    vec4 tint;
    float flash;         // 0..1: white-gold flash when a crystal is picked up
} pc;

void main() {
    vec3 c = pvk_sample(pc.source, pc.sampler_index, v_uv).rgb;
    const float luma = dot(c, vec3(0.2126, 0.7152, 0.0722));
    c = mix(vec3(luma), c, pc.saturation);
    c = (c - 0.18) * pc.contrast + 0.18;
    c = max(c, 0.0) * pc.tint.rgb;
    c = mix(c, vec3(1.0, 0.85, 0.55), pc.flash * 0.35);
    out_color = vec4(c, 1.0);
}
```

In `setup()`:

```python
        self.grade = r.load_effect(SHADERS / "grade.frag")
        self.grade["saturation"] = 1.15
        self.grade["contrast"] = 1.08
        self.grade["tint"] = (1.04, 1.0, 0.94, 1.0)
        self.grade["flash"] = 0.0
        self.vignette = r.load_effect(SHADERS / vignette_file)
        self.vignette["strength"] = 1.0
        self.apply_post_effects()
```

`effect["name"] = value` stores a parameter (a `KeyError` if the shader has no such member).
Parameters are read at **every** `end_frame()`, so animating them is just assigning. The
pickup flash is set to 1 when a crystal is taken and decays in `update`:

```python
        self.grade["flash"] = max(0.0, self.grade["flash"] - dt * 2.0)
```

The chain is a plain list, rebuilt when the options change:

```python
    def apply_post_effects(self) -> None:
        chain = []
        if self.settings.grading:
            chain.append(self.grade)
        if self.settings.vignette:
            chain.append(self.vignette)
        self.renderer.post_effects = chain  # run in order on the canvas at end_frame()
```

How the chain runs:

- each effect reads the previous result (`source`) and writes the next one, ping-ponging
  between two internal targets of the canvas size;
- effects run at **canvas** resolution (1280×720), before the scaling to the window;
- `post_effects = []` (or `None`) turns the chain off; the canvas goes to the window as is.

Note that the UI is drawn on the canvas, so it goes through the chain too: the vignette
darkens the HUD corners slightly. To keep the UI out of an effect, apply the effect yourself
with `renderer.apply()` to a render target holding the world, before drawing the UI
(chapter 6 does this for lighting).

### Filled-in members

The vignette uses two members PyVkGame fills itself:

```glsl
layout(push_constant) uniform Push {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    vec2 resolution;     // filled in by PyVkGame
    float time;          // filled in by PyVkGame
    float strength;      // 0 = off, 1 = default
} pc;
```

| Member | Type | Value |
|--------|------|-------|
| `source` | `uint` | Index of the input texture. |
| `sampler_index` | `uint` | Sampler matching `effect.filter` (clamp). |
| `source_size` | `vec2` | Input size in texels. |
| `resolution` | `vec2` | Output (target) size in pixels. |
| `time` | `float` | `renderer.time`, seconds. |
| `frame` | `uint` | Frame number. |

Declare any of them, in any order; PyVkGame fills the ones present.

## Slang: one effect, another language

The vignette also exists in Slang. At start-up the game asks `pyvkgame.compilers` which
front ends are installed, and uses the Slang file when it can:

```python
        enabled = pv.compilers.enable(r)  # {".slang": path, ".hlsl": path} for what was found
        vignette_file = "vignette.frag.slang" if ".slang" in enabled else "vignette.frag"
```

`enable(renderer)` looks for `slangc` and `dxc` (in `PYVKGAME_SLANGC`/`PYVKGAME_DXC`, then
`PATH`, then `$VULKAN_SDK/bin`) and registers a compiler for each one found. From then on,
`x.frag.slang` and `x.frag.hlsl` load like GLSL files. The Slang version:

```slang
#include "pyvkgame.slang"

struct Params {
    uint source;         // filled in by PyVkGame
    uint sampler_index;  // filled in by PyVkGame
    float2 resolution;   // filled in by PyVkGame
    float time;          // filled in by PyVkGame
    float strength;      // 0 = off, 1 = default
};
[[vk::push_constant]] ConstantBuffer<Params> pc;

[shader("fragment")]
float4 main([[vk::location(0)]] float2 uv : TEXCOORD0) : SV_Target0 {
    float3 c = pvk_sample(pc.source, pc.sampler_index, uv).rgb;
    ...
}
```

- The stage comes from the name (`.frag.slang`); the entry point is `main`.
- `pyvkgame.slang` (and `pyvkgame.hlsl`) declare the same bindless arrays as
  `pyvkgame.glsl`, and `pvk_sample`. They are on the include path automatically.
- Push constant members are matched by name exactly as in GLSL.

The game prints which file it chose: `shader front ends: GLSL (built in) .slang .hlsl;
vignette: vignette.frag.slang`.

## Hot reload

```python
        r.hot_reload = not self.args.no_hot_reload
```

With `hot_reload` on, PyVkGame checks the shader files of every pipeline and effect every
0.25 s. When a file **or any file it includes** changes, it rebuilds the pipeline in place:
`self.grade`, `self.lighting.effect`, the fireflies' pipelines… keep working, now with the new
code. Pipelines built from a `Shader` loaded with `defines` reload with the same defines.

Try it: run the game, open `examples/ember_crypt/shaders/grade.frag`, change
`pc.saturation` to `pc.saturation * 0.2`, save. The crypt turns grey within a quarter of a
second.

When the new code doesn't compile, the old pipeline keeps running, PyVkGame prints the
compiler's message, and `renderer.shader_errors` lists it until the file compiles again. The
game shows each new error once as a toast:

```python
        # A failed hot reload keeps the previous shader running (PyVkGame prints the full
        # message on the console); show each new error once in the game too.
        errors = r.shader_errors
        for error in errors:
            if error not in self.shader_errors:
                self.toast("shader error: " + error.splitlines()[0][:90])
        self.shader_errors = errors
```

`renderer.reload_shaders()` does the same check on demand and returns how many pipelines it
rebuilt; it's what `hot_reload` calls. For Slang and HLSL files, only the file itself is
watched, not its includes.

## Debug labels

`render()` wraps each phase in `debug_group`:

```python
        with r.debug_group("simulation"):
            ...
        with r.debug_group("scene"):
            ...
        with r.debug_group("lighting"):
            ...
        with r.debug_group("ui"):
            ...
```

In RenderDoc or Nsight Graphics, a captured frame then shows these four groups with their
draws and dispatches inside, instead of a flat list. Validation messages mention the label
too.

## Try it

- Add a third effect, e.g. a CRT look (copy `examples/shaders/crt.frag`), and an option to
  toggle it.
- Set `self.grade.filter = pv.Filter.NEAREST` and look at the vignette's grain.
- Introduce a syntax error in `vignette.frag` while the game runs and watch the toast; fix it
  and the effect comes back.
- Animate `self.vignette["strength"]` with the distance to the nearest torch for a
  claustrophobic feel.
