"""The stress ladder: raise one load at a time until PyVkGame gives up.

For every dimension, the game runs with the level applied (the rest stays at the game's
own baseline: wave 3, god mode, autopilot), waits a few frames, then measures ``--measure``
frames: frame time, the Python part (game logic + API calls), the time ``begin_frame``
waits for the GPU, and the time ``end_frame`` spends recording and submitting. A level
passes while the average FPS stays at or above ``--threshold``; the first level under it
(or the first error) ends the dimension, unless ``--to-failure`` keeps climbing.

Capacity probes look for hard limits instead of frame rates: how many bindless textures
can exist (and be drawn in one call), how a font atlas copes with ~21,000 glyphs, how large a
single buffer can be.
"""

from __future__ import annotations

import ctypes
import datetime as _dt
import json
import os
import platform
import statistics
import sys
import time
from dataclasses import dataclass
from pathlib import Path

import art
import numpy as np

import pyvkgame as pv


@dataclass(frozen=True)
class Dimension:
    knob: str
    label: str
    unit: str
    levels: tuple[int, ...]


DIMENSIONS: dict[str, Dimension] = {
    "sprites": Dimension(
        "bullets",
        "Enemy bullets simulated in numpy (2 sprites each: core + glow)",
        "bullets",
        (1_000, 5_000, 10_000, 25_000, 50_000, 100_000, 200_000, 400_000, 800_000, 1_600_000),
    ),
    "raw_sprites": Dimension(
        "raw_sprites",
        "Static SPRITE_DTYPE array drawn every frame (engine path only)",
        "sprites",
        (100_000, 250_000, 500_000, 1_000_000, 2_000_000, 4_000_000, 8_000_000, 16_000_000),
    ),
    "buffer_sprites": Dimension(
        "buffer_sprites",
        "Static sprites kept in a GPU Buffer, drawn with draw_sprites(buffer): no copy",
        "sprites",
        (1_000_000, 2_000_000, 4_000_000, 8_000_000, 16_000_000, 32_000_000),
    ),
    "particles": Dimension(
        "particles",
        "GPU particles (compute update + instanced draw, 32 B each)",
        "particles",
        (
            100_000,
            250_000,
            500_000,
            1_000_000,
            2_000_000,
            4_000_000,
            8_000_000,
            16_000_000,
            32_000_000,
        ),
    ),
    "draw_calls": Dimension(
        "draw_calls",
        "32,768 dots split into N batches by alternating the blend mode",
        "batches",
        (1, 16, 64, 256, 1_024, 2_048, 4_096, 8_192, 16_384, 32_768),
    ),
    "text": Dimension(
        "texts",
        "Floating damage numbers (one draw_text call each)",
        "texts",
        (10, 100, 500, 1_000, 2_500, 5_000, 10_000, 20_000, 40_000),
    ),
    "lights": Dimension(
        "lights",
        "Extra lights, each with a ray-query shadow test per pixel",
        "lights",
        (8, 32, 64, 128, 256, 512, 1_024, 2_048, 4_096),
    ),
    "occluders": Dimension(
        "occluders",
        "Extra moving debris: ray-scene instances rebuilt every frame",
        "instances",
        (64, 256, 1_024, 4_096, 16_384, 65_536, 262_144),
    ),
    "targets": Dimension(
        "targets",
        "Extra fullscreen blur passes between two 1920x1080 render targets",
        "passes",
        (2, 8, 16, 32, 64, 128, 256, 512),
    ),
    "effects": Dimension(
        "effects",
        "Extra post effects in renderer.post_effects (one pipeline each)",
        "effects",
        (1, 4, 16, 32, 64, 128, 256, 512),
    ),
    "churn": Dimension(
        "churn",
        "Textures created, drawn and released every frame (32x32 uploads)",
        "textures/frame",
        (1, 4, 16, 64, 128, 256, 512, 1_024, 2_048),
    ),
}
PROBES = ("textures", "glyphs", "buffer")
ALL = (*DIMENSIONS, *PROBES)
WARMUP_FRAMES = 20
STEP_SECONDS = 8.0  # a level is cut short after this much measuring
STRESS_WAVE = 3


def process_memory_mb() -> float | None:
    """Resident memory of this process (Windows API, psutil, or /proc)."""
    try:
        import psutil  # type: ignore[import-not-found]

        return psutil.Process().memory_info().rss / 2**20
    except ImportError:
        pass
    if sys.platform == "win32":

        class Counters(ctypes.Structure):
            _fields_ = [
                ("cb", ctypes.c_ulong),
                ("PageFaultCount", ctypes.c_ulong),
                ("PeakWorkingSetSize", ctypes.c_size_t),
                ("WorkingSetSize", ctypes.c_size_t),
                ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPagedPoolUsage", ctypes.c_size_t),
                ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
                ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
                ("PagefileUsage", ctypes.c_size_t),
                ("PeakPagefileUsage", ctypes.c_size_t),
            ]

        c = Counters()
        c.cb = ctypes.sizeof(c)
        kernel32 = ctypes.windll.kernel32
        kernel32.GetCurrentProcess.restype = ctypes.c_void_p  # a pseudo-handle: (HANDLE)-1
        get_info = kernel32.K32GetProcessMemoryInfo
        get_info.argtypes = [ctypes.c_void_p, ctypes.POINTER(Counters), ctypes.c_ulong]
        if get_info(kernel32.GetCurrentProcess(), ctypes.byref(c), c.cb):
            return c.WorkingSetSize / 2**20
        return None
    try:
        with open("/proc/self/statm") as f:
            return int(f.read().split()[1]) * os.sysconf("SC_PAGE_SIZE") / 2**20
    except OSError:
        return None


def free_commit_mb() -> float | None:
    """Memory the system can still commit (RAM + page file), Windows only."""
    if sys.platform != "win32":
        return None

    class Status(ctypes.Structure):
        _fields_ = [
            ("dwLength", ctypes.c_ulong),
            ("dwMemoryLoad", ctypes.c_ulong),
            ("ullTotalPhys", ctypes.c_ulonglong),
            ("ullAvailPhys", ctypes.c_ulonglong),
            ("ullTotalPageFile", ctypes.c_ulonglong),
            ("ullAvailPageFile", ctypes.c_ulonglong),
            ("ullTotalVirtual", ctypes.c_ulonglong),
            ("ullAvailVirtual", ctypes.c_ulonglong),
            ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
        ]

    s = Status()
    s.dwLength = ctypes.sizeof(s)
    if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(s)):
        return s.ullAvailPageFile / 2**20
    return None


def probe_errors(result: dict) -> str:
    errors = [result["error"]] if result.get("error") else []
    return "; ".join(errors + list(result.get("errors", [])))


def summarise(samples: list[dict]) -> dict:
    frame = [s["frame"] for s in samples]
    mean = statistics.fmean(frame)
    ordered = sorted(frame)
    parts = {k: statistics.fmean(s[k] for s in samples) for k in ("python", "wait", "submit")}
    labels = {"python": "CPU (Python)", "submit": "CPU (engine submit)", "wait": "GPU"}
    return {
        "fps": 1.0 / mean if mean > 0 else 0.0,
        "frame_ms": mean * 1000,
        "p50_ms": ordered[len(ordered) // 2] * 1000,
        "p95_ms": ordered[min(len(ordered) - 1, int(len(ordered) * 0.95))] * 1000,
        "max_ms": ordered[-1] * 1000,
        "python_ms": parts["python"] * 1000,
        "wait_ms": parts["wait"] * 1000,
        "submit_ms": parts["submit"] * 1000,
        "bottleneck": labels[max(parts, key=parts.__getitem__)],
        "sprites": samples[-1]["sprites"],
        "draw_calls": samples[-1]["draw_calls"],
        "passes": samples[-1]["passes"],
        "dispatches": samples[-1]["dispatches"],
        "frames": len(samples),
    }


# ---- capacity probes --------------------------------------------------------------------
class TextureProbe:
    """Fill the bindless table, draw every texture in one call, release, check reuse."""

    name = "textures"

    def __init__(self, game):
        self.game = game
        self.phase = -1
        self.frames = 0
        self.textures: list[pv.Texture] = []
        self.result: dict = {}

    def step(self, stats: dict) -> bool:
        g, r = self.game, self.game.renderer
        if self.phase == -1:
            # Released textures keep their bindless slot until the GPU is done with them:
            # wait for the deletion queue so the whole table is available.
            self.result.setdefault("pending_at_start", r.pending_deletions)
            self.frames += 1
            if r.pending_deletions and self.frames < 240:
                return False
            self.phase, self.frames = 0, 0
        if self.phase == 0:
            start_count = r.texture_count
            pixels = np.full((8, 8, 4), 255, np.uint8)
            t0 = time.perf_counter()
            error = None
            try:
                while r.texture_count < r.max_textures + 8:
                    pixels[..., 0] = len(self.textures) & 255
                    self.textures.append(r.create_texture(pixels))
            except Exception as exc:  # noqa: BLE001
                error = f"{type(exc).__name__}: {exc}"
            elapsed = time.perf_counter() - t0
            self.result.update(
                max_textures=r.max_textures,
                live_before=start_count,
                created=len(self.textures),
                live_at_peak=r.texture_count,
                create_ms_each=elapsed * 1000 / max(len(self.textures), 1),
                error_at_limit=error,
            )
            sprites = pv.sprite_array(len(self.textures))
            sprites["texture"] = np.array([t.index for t in self.textures], np.uint32)
            cols = 256
            idx = np.arange(len(self.textures))
            sprites["pos"] = np.stack([200 + (idx % cols) * 6, 150 + (idx // cols) * 6], 1)
            sprites["size"] = 5
            g.extra_draw = lambda rr: rr.draw_sprites(sprites)
            self.base_calls = None
            self.phase, self.frames = 1, 0
            return False
        if self.phase == 1:  # drawn: every texture in the same batch?
            self.frames += 1
            if self.frames == 5:
                self.result["sprites_in_frame"] = stats["sprites"]
                self.result["draw_calls_with_all_textures"] = stats["draw_calls"]
                g.extra_draw = None
            if self.frames == 7:
                self.result["draw_calls_without"] = stats["draw_calls"]
                for t in self.textures:
                    t.release()
                self.textures.clear()
                self.result["pending_after_release"] = r.pending_deletions
                self.phase, self.frames = 2, 0
            return False
        self.frames += 1  # phase 2: wait for the deletion queue to drain
        if r.pending_deletions == 0 or self.frames > 240:
            self.result["frames_to_drain"] = self.frames
            self.result["live_after_drain"] = r.texture_count
            try:  # a slot must be reusable after the drain
                again = [r.create_texture(np.zeros((4, 4, 4), np.uint8)) for _ in range(256)]
                self.result["reuse_ok"] = True
                for t in again:
                    t.release()
            except Exception as exc:  # noqa: BLE001
                self.result["reuse_ok"] = f"{type(exc).__name__}: {exc}"
            return True
        return False


class GlyphProbe:
    """Rasterise every CJK ideograph (U+4E00..U+9FFF) at 64 px: how many atlas pages it takes."""

    name = "glyphs"
    CHUNK = 400

    def __init__(self, game):
        self.game = game
        self.next = 0x4E00
        self.result: dict = {}
        path = art.find_font(None, art.CJK_FONT_CANDIDATES)
        self.font = game.renderer.load_font(path, 64) if path else None
        self.result["font"] = path
        self.preload_ms: list[float] = []
        self.fps: list[float] = []

    def step(self, stats: dict) -> bool:
        if self.font is None:
            self.result["skipped"] = "no CJK font found"
            return True
        g = self.game
        self.fps.append(g.timing["frame"])
        text = "".join(chr(c) for c in range(self.next, min(self.next + self.CHUNK, 0xA000)))
        if not text:
            self._done(None)
            return True
        t0 = time.perf_counter()
        try:
            self.font.preload(text)
        except Exception as exc:  # noqa: BLE001
            self._done(f"{type(exc).__name__}: {exc}")
            return True
        self.preload_ms.append((time.perf_counter() - t0) * 1000)
        self.next += self.CHUNK
        sample = text[:24]
        font = self.font
        g.extra_draw = lambda rr: rr.draw_text(font, sample, 200, 400, color=(1, 1, 1, 0.8))
        return False

    def _done(self, error: str | None) -> None:
        self.game.extra_draw = None
        f = self.font
        self.result.update(
            glyphs=f.glyph_count,
            pages=f.page_count,
            atlas_size=f.atlas_size,
            error=error,
            preload_ms_per_400=statistics.fmean(self.preload_ms) if self.preload_ms else None,
            worst_preload_ms=max(self.preload_ms) if self.preload_ms else None,
            worst_frame_ms=max(self.fps) * 1000 if self.fps else None,
        )


class BufferProbe:
    """Largest single buffer, one size per frame: SHARED from 64 MiB doubling up to 4 GiB
    (where the engine refuses: see the note on kMaxSharedBuffer), then GPU buffers of 4 and
    8 GiB. Each one is written at its very end and read back."""

    name = "buffer"
    PLAN = [("SHARED", 64 << (20 + i)) for i in range(7)] + [("GPU", 4 << 30), ("GPU", 8 << 30)]

    def __init__(self, game):
        self.game = game
        self.index = 0
        self.result: dict = {"ok": [], "errors": []}

    def step(self, stats: dict) -> bool:
        if self.index >= len(self.PLAN):
            return True
        kind, size = self.PLAN[self.index]
        self.index += 1
        r = self.game.renderer
        t0 = time.perf_counter()
        marker = bytes([0xAB]) * 16
        try:
            buf = r.create_buffer(size, memory=getattr(pv.BufferMemory, kind))
            buf.write(marker, size - 16)
            ok = buf.read(16, size - 16) == marker
            vram = buf.device_local
            buf.release()
        except Exception as exc:  # noqa: BLE001
            self.result["errors"].append(f"{kind} {size >> 20} MiB: {type(exc).__name__}: {exc}")
            return False
        self.result["ok"].append(
            {
                "memory": kind,
                "mib": size >> 20,
                "vram": vram,
                "ms": (time.perf_counter() - t0) * 1000,
                "readback": ok,
                "free_commit_mb": free_commit_mb(),
            }
        )
        return False


PROBE_CLASSES = {"textures": TextureProbe, "glyphs": GlyphProbe, "buffer": BufferProbe}


class StressLadder:
    def __init__(self, game, args):
        self.game = game
        names = args.stress or list(ALL)
        unknown = [n for n in names if n not in ALL]
        if unknown:
            raise SystemExit(f"unknown stress dimension(s) {unknown}; choose from {list(ALL)}")
        self.names = names
        self.threshold = args.threshold
        self.measure = max(10, args.measure)
        self.to_failure = args.to_failure
        stamp = _dt.datetime.now().strftime("%Y-%m-%d_%H%M%S")
        root = Path(__file__).resolve().parents[2]
        self.report_dir = (
            Path(args.report_dir) if args.report_dir else root / "reports" / "overload" / stamp
        )
        self.results: dict[str, dict] = {}
        self.dim_index = -1
        self.level_index = 0
        self.frames = 0
        self.samples: list[dict] = []
        self.measure_start = 0.0
        self.probe = None
        self.done = False
        self.finished = False
        self.started = time.perf_counter()

    # ---- state machine ---------------------------------------------------------------
    @property
    def name(self) -> str:
        return self.names[self.dim_index]

    def _next_dim(self) -> None:
        g = self.game
        for knob in vars(g.knobs):
            setattr(g.knobs, knob, 0)
        g.reset_game()
        g.wave_lock = STRESS_WAVE
        self.dim_index += 1
        if self.dim_index >= len(self.names):
            self.done = True
            g.quit_requested = True
            return
        name = self.name
        print(f"[stress] {name}")
        if name in PROBE_CLASSES:
            self.results[name] = {"kind": "probe"}
            try:
                self.probe = PROBE_CLASSES[name](g)
            except Exception as exc:  # noqa: BLE001
                self.results[name]["result"] = {"error": f"{type(exc).__name__}: {exc}"}
                self.probe = None
                self._next_dim()
            return
        d = DIMENSIONS[name]
        self.results[name] = {
            "kind": "ladder",
            "label": d.label,
            "unit": d.unit,
            "levels": [],
            "limit": None,
            "stopped_by": None,
            "failure": None,
        }
        self.level_index = 0
        self._start_level()

    def _start_level(self) -> None:
        d = DIMENSIONS[self.name]
        setattr(self.game.knobs, d.knob, d.levels[self.level_index])
        self.frames = 0
        self.samples = []

    def on_frame(self, timing: dict, stats: dict) -> None:
        if self.done:
            return
        if self.dim_index < 0:
            self._next_dim()
            return
        if self.probe is not None:
            if self.probe.step(stats):
                self.results[self.name]["result"] = self.probe.result
                print(f"[stress]   {self.probe.result}")
                self.probe = None
                self._next_dim()
            return
        self.frames += 1
        if self.frames <= WARMUP_FRAMES:
            if timing["frame"] > 5.0:  # hopeless: don't wait for the warmup to finish
                self.samples.append({**timing, **stats})
                self._finish_level()
            return
        if self.frames == WARMUP_FRAMES + 1:
            self.measure_start = time.perf_counter()
        self.samples.append({**timing, **stats})
        elapsed = time.perf_counter() - self.measure_start
        if len(self.samples) >= self.measure or (elapsed > STEP_SECONDS and len(self.samples) >= 5):
            self._finish_level()

    def _finish_level(self) -> None:
        d = DIMENSIONS[self.name]
        res = self.results[self.name]
        level = d.levels[self.level_index]
        s = summarise(self.samples)
        s["level"] = level
        s["rss_mb"] = process_memory_mb()
        s["textures"] = self.game.renderer.texture_count
        s["pending_deletions"] = self.game.renderer.pending_deletions
        res["levels"].append(s)
        passed = s["fps"] >= self.threshold
        print(
            f"[stress]   {level:>12,} {d.unit:<14} {s['fps']:8.1f} FPS  "
            f"frame {s['frame_ms']:7.2f} ms "
            f"(p95 {s['p95_ms']:7.2f})  py {s['python_ms']:6.2f}  gpu-wait {s['wait_ms']:6.2f}  "
            f"submit {s['submit_ms']:6.2f}  calls {s['draw_calls']:,}  -> {s['bottleneck']}"
        )
        if passed:
            res["limit"] = level
        if (not passed and not self.to_failure) or s["frame_ms"] > 1000:
            res["stopped_by"] = (
                f"{s['fps']:.1f} FPS < {self.threshold:g}" if not passed else "frame > 1 s"
            )
            self._next_dim()
            return
        self.level_index += 1
        if self.level_index >= len(d.levels):
            res["stopped_by"] = "top of the ladder reached"
            self._next_dim()
            return
        self._start_level()

    def on_error(self, exc: BaseException) -> None:
        msg = f"{type(exc).__name__}: {exc}"
        print(f"[stress]   FAILURE: {msg}")
        if self.done or self.dim_index < 0:
            raise exc
        res = self.results[self.name]
        if self.probe is not None:
            res["result"] = {**self.probe.result, "error": msg}
            self.probe = None
            self.game.extra_draw = None
        else:
            d = DIMENSIONS[self.name]
            res["failure"] = {"level": d.levels[self.level_index], "error": msg}
            res["stopped_by"] = "error"
        if isinstance(exc, pv.PyVkGameError) and "lost" in str(exc).lower():
            self.done = True  # device lost: nothing more can be measured
            self.game.quit_requested = True
            return
        self._next_dim()

    # ---- display and report -----------------------------------------------------------------
    def status_lines(self) -> list[str]:
        if self.done:
            return ["STRESS done: writing the report"]
        if self.dim_index < 0:
            return ["STRESS starting"]
        head = f"STRESS {self.dim_index + 1}/{len(self.names)}: {self.name}"
        if self.probe is not None:
            return [head, "capacity probe running..."]
        d = DIMENSIONS[self.name]
        level = d.levels[self.level_index]
        step = f"({self.level_index + 1}/{len(d.levels)})"
        lines = [head, f"level {level:,} {d.unit}  {step}  threshold {self.threshold:g} FPS"]
        levels = self.results[self.name]["levels"]
        if levels:
            last = levels[-1]
            lines.append(
                f"previous: {last['level']:,} -> {last['fps']:.0f} FPS ({last['bottleneck']})"
            )
        return lines

    def environment(self) -> dict:
        r = self.game.renderer
        dev = r.device
        return {
            "date": _dt.datetime.now().isoformat(timespec="seconds"),
            "gpu": dev.name,
            "driver": f"{dev.driver_name} {dev.driver_info}",
            "vulkan": pv.format_version(dev.api_version),
            "pyvkgame": pv.__version__,
            "build": pv.build_type(),
            "python": platform.python_version(),
            "os": platform.platform(),
            "cpu": platform.processor(),
            "present_mode": r.present_mode,
            "window": list(self.game.window.framebuffer_size),
            "canvas": list(r.logical_size),
            "ray_queries": self.game.lighting.ray_queries,
            "validation": r.validation_enabled,
            "validation_errors": r.validation_errors,
            "threshold_fps": self.threshold,
            "measure_frames": self.measure,
            "to_failure": self.to_failure,
            "duration_s": round(time.perf_counter() - self.started, 1),
        }

    def finish(self) -> None:
        if self.finished or not self.results:
            return
        self.finished = True
        env = self.environment()
        self.report_dir.mkdir(parents=True, exist_ok=True)
        data = {"environment": env, "results": self.results}
        (self.report_dir / "report.json").write_text(json.dumps(data, indent=2), encoding="utf-8")
        (self.report_dir / "report.md").write_text(self.markdown(env), encoding="utf-8")
        print(f"[stress] report written to {self.report_dir}")

    def markdown(self, env: dict) -> str:
        out = ["# Overload stress report", ""]
        out += [f"- **{k}**: {v}" for k, v in env.items()]
        out += [
            "",
            "## Summary",
            "",
            "| Dimension | Highest level ≥ threshold | Stopped by |",
            "|---|---|---|",
        ]
        for name, res in self.results.items():
            if res["kind"] == "ladder":
                limit = f"{res['limit']:,} {res['unit']}" if res["limit"] is not None else "none"
                stop = res["stopped_by"] or "?"
                if res["failure"]:
                    stop += f" at {res['failure']['level']:,}: {res['failure']['error']}"
                out.append(f"| {name} | {limit} | {stop} |")
            else:
                out.append(
                    f"| {name} (probe) | see below | {probe_errors(res.get('result', {}))} |"
                )
        for name, res in self.results.items():
            out += ["", f"## {name}", ""]
            if res["kind"] == "probe":
                out += ["```json", json.dumps(res.get("result", {}), indent=2), "```"]
                continue
            out += [res["label"], ""]
            out += [
                f"| {res['unit']} | FPS | frame ms | p95 ms | Python ms | GPU wait ms | submit ms "
                "| draw calls | sprites | RSS MB | bottleneck |",
                "|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|",
            ]
            for s in res["levels"]:
                rss = f"{s['rss_mb']:.0f}" if s["rss_mb"] is not None else "?"
                out.append(
                    f"| {s['level']:,} | {s['fps']:.1f} | {s['frame_ms']:.2f} | "
                    f"{s['p95_ms']:.2f} | "
                    f"{s['python_ms']:.2f} | {s['wait_ms']:.2f} | {s['submit_ms']:.2f} | "
                    f"{s['draw_calls']:,} | {s['sprites']:,} | {rss} | {s['bottleneck']} |"
                )
            if res["failure"]:
                out += [
                    "",
                    f"**Failure** at {res['failure']['level']:,}: `{res['failure']['error']}`",
                ]
        return "\n".join(out) + "\n"
