"""Overload: a neon bullet-hell built to push PyVkGame to its limits.

Survive endless waves in a 1920x1080 arena. Every system of the engine is loaded at the
same time: tens of thousands of numpy-simulated bullets (two sprites each), GPU particles
moved by a compute shader, lights with ray-traced shadows cast by every enemy and rock
(the ray scene is rebuilt each frame), a trail feedback loop between two render targets,
floating damage numbers, and a post-processing chain. The difficulty never stops rising.

With ``--stress`` the game plays itself and becomes a benchmark: a ladder raises one load
at a time (sprites, particles, draw calls, text, lights, occluders, render-target passes,
post effects, texture churn), measures each level, stops when the frame rate falls under
the threshold (or the engine fails), and writes a report. Capacity probes (bindless
textures, glyph atlas, buffer size) find the hard limits.

    python examples/overload/main.py [options]

Options:
    --stress [DIM ...]    run the stress ladder (default: every dimension; see stress.py)
    --threshold FPS       stress: a level passes while the average FPS stays above (60)
    --to-failure          stress: keep climbing under the threshold until an error or 1 s frames
    --measure N           stress: frames measured per level (120)
    --report-dir DIR      stress: where to write the report (reports/overload/<date>)
    --autoplay            let the game play itself (implied by --stress)
    --god                 the player cannot die (implied by --stress)
    --overdrive N         start with the load multiplier at N (1..10)
    --frames N            quit after N frames
    --screenshot PNG      save the last frame (with --frames)
    --window WxH          window size (default 1600x900; the canvas is always 1920x1080)
    --no-vsync            uncapped frame rate (always off in --stress)
    --no-ray-queries      lights without ray-traced shadows
    --particle-memory M   gpu (default) or shared: where the particle buffer lives
    --validation          turn the Vulkan validation layer on
    --font PATH           HUD font

Controls: move WASD/arrows/left stick, aim with the mouse/right stick, fire with the left
button/Space/RT (or hold nothing: autofire with --autoplay), bomb with the right button/E/(B),
Page Up/Down change the overdrive (load multiplier), F3 stats, F11 fullscreen, Esc quit.
"""

from __future__ import annotations

import argparse
import math
import random
import time
from dataclasses import dataclass
from pathlib import Path

import art
import numpy as np
from bullets import Bullets
from lighting import Lighting
from swarm import Swarm

import pyvkgame as pv
from pyvkgame import ActionMap, BlendMode, Camera, Filter, GamepadAxis, GamepadButton, Wrap, keys
from pyvkgame.actions import Key, Mouse, Pad, Stick

SHADERS = Path(__file__).parent / "shaders"
W, H = CANVAS = (1920, 1080)
CELL = 32  # collision grid
GW, GH = W // CELL + 1, H // CELL + 1


def rgba(r: int, g: int, b: int, a: int = 255) -> int:
    """Packed colour as pyvkgame.pack_color() lays it out (RGBA8, red in the low byte)."""
    return r | (g << 8) | (b << 16) | (a << 24)


PLAYER_SHOT = rgba(140, 240, 255)
BULLET_COLORS = np.array(
    [
        rgba(255, 70, 160),
        rgba(255, 170, 40),
        rgba(150, 255, 60),
        rgba(200, 120, 255),
        rgba(255, 240, 120),
    ],
    np.uint32,
)

# kind: 0 chaser, 1 turret, 2 weaver, 3 boss
KIND_SIZE = np.array([48, 56, 48, 192], np.float32)
KIND_RADIUS = np.array([18, 22, 18, 78], np.float32)
KIND_SPEED = np.array([190, 50, 140, 45], np.float32)
KIND_HP = np.array([3, 10, 5, 400], np.float32)
KIND_SCORE = np.array([10, 40, 25, 2500], np.int64)
KIND_RGB = np.array(
    [(1.0, 0.2, 0.6), (1.0, 0.6, 0.15), (0.6, 1.0, 0.25), (0.75, 0.35, 1.0)], np.float32
)
KIND_BURST = [rgba(255, 60, 150), rgba(255, 160, 40), rgba(160, 255, 60), rgba(190, 110, 255)]


@dataclass
class Knobs:
    """The loads the stress ladder raises. Zero means "only what the game itself does"."""

    bullets: int = 0  # floor of live enemy bullets
    raw_sprites: int = 0  # a static sprite array drawn as-is (engine path only)
    buffer_sprites: int = 0  # static sprites kept in a GPU Buffer (no per-frame copy)
    particles: int = 0  # ambient GPU particles
    draw_calls: int = 0  # 32768 dots drawn in this many alternating-blend batches
    texts: int = 0  # floor of floating damage numbers
    lights: int = 0  # extra lights (each one tested against the ray scene per pixel)
    occluders: int = 0  # extra debris (ray-scene instances rebuilt every frame)
    targets: int = 0  # extra fullscreen render-target passes
    effects: int = 0  # extra post effects
    churn: int = 0  # textures created, drawn and released every frame


class Enemies:
    """Structure of arrays, compacted when enemies die."""

    def __init__(self, capacity: int = 256):
        self.n = 0
        self.capacity = 0
        self._alloc(capacity)

    def _alloc(self, capacity: int) -> None:
        def grow(old, shape, dtype):
            new = np.zeros((capacity, *shape), dtype)
            if old is not None:
                new[: self.n] = old[: self.n]
            return new

        g = getattr
        self.pos = grow(g(self, "pos", None), (2,), np.float32)
        self.vel = grow(g(self, "vel", None), (2,), np.float32)
        self.hp = grow(g(self, "hp", None), (), np.float32)
        self.kind = grow(g(self, "kind", None), (), np.int32)
        self.cd = grow(g(self, "cd", None), (), np.float32)
        self.phase = grow(g(self, "phase", None), (), np.float32)
        self.flash = grow(g(self, "flash", None), (), np.float32)
        self.capacity = capacity

    def spawn(self, kind: int, x: float, y: float, hp_scale: float = 1.0) -> None:
        if self.n >= self.capacity:
            self._alloc(self.capacity * 2)
        i = self.n
        self.pos[i] = (x, y)
        self.vel[i] = 0
        self.kind[i] = kind
        self.hp[i] = KIND_HP[kind] * hp_scale
        self.cd[i] = random.uniform(0.5, 2.0)
        self.phase[i] = random.uniform(0, 6.283)
        self.flash[i] = 0
        self.n += 1

    def keep(self, mask: np.ndarray) -> None:
        k = int(mask.sum())
        if k == self.n:
            return
        for arr in (self.pos, self.vel, self.hp, self.kind, self.cd, self.phase, self.flash):
            arr[:k] = arr[: self.n][mask]
        self.n = k


class Overload:
    def __init__(self, args: argparse.Namespace):
        self.args = args
        self.stress_mode = args.stress is not None
        win_w, win_h = (int(v) for v in args.window.lower().split("x"))
        self.window = pv.Window("Overload — PyVkGame stress test", win_w, win_h)
        vsync = not (args.no_vsync or self.stress_mode)
        self.renderer = r = pv.Renderer(
            self.window,
            vsync=vsync,
            logical_size=CANVAS,
            validation=True if args.validation else None,
            app_name="Overload",
        )
        r.clear_color = (0, 0, 0)
        self.actions = self._create_actions()
        print(f"GPU: {r.device.name} | {r.present_mode} | ray queries: {r.ray_query_supported}")

        # Textures.
        self.tex_ship = r.create_texture(art.ship())
        self.tex_kind = [
            r.create_texture(img)
            for img in (art.diamond(), art.hexagon(), art.weaver(), art.boss())
        ]
        self.tex_debris = [r.create_texture(art.debris(48, seed)) for seed in range(4)]
        self.tex_grid = r.create_texture(art.grid_tile())
        self.noise_pool = [art.noise_texture(32, seed) for seed in range(16)]

        font_path = art.find_font(args.font)
        if font_path is None:
            raise SystemExit("No font found: pass --font path/to/font.ttf")
        self.font = r.load_font(font_path, 26)
        self.font_small = r.load_font(font_path, 18)
        self.font_big = r.load_font(font_path, 84)
        self.font_dmg = r.load_font(font_path, 22)
        self.font_dmg.preload("0123456789+-x!")

        # Render targets and effects.
        self.scene_rt = r.create_render_target(W, H)
        self.trail = [r.create_render_target(W, H), r.create_render_target(W, H)]
        self.stress_rt: list[pv.Texture] = []
        self.fade = r.load_effect(SHADERS / "fade.frag", name="fade")
        self.blur = r.load_effect(SHADERS / "blur.frag", name="blur")
        self.bloom = r.load_effect(SHADERS / "bloom.frag", name="bloom")
        self.bloom["strength"] = 0.9
        self.bloom["threshold"] = 0.55
        self.crt = r.load_effect(SHADERS / "crt.frag", name="crt")
        self.extra_effects: list[pv.Effect] = []
        self._effect_chain_len = -1

        self.lighting = Lighting(r, ray_queries=not args.no_ray_queries)
        memory = {"gpu": pv.BufferMemory.GPU, "shared": pv.BufferMemory.SHARED}
        self.swarm = Swarm(r, memory=memory[args.particle_memory])
        self.enemy_shots = Bullets(8192)
        self.player_shots = Bullets(2048)
        self.enemies = Enemies()
        self.knobs = Knobs()
        self.overdrive = max(1, min(10, args.overdrive))
        self.show_stats = self.stress_mode
        self.autoplay = args.autoplay or self.stress_mode
        self.god = args.god or self.stress_mode
        self.raw_field: np.ndarray | None = None
        self.sprite_buffer: pv.Buffer | None = None
        self.dot_field: np.ndarray | None = None
        self.churn_live: list[pv.Texture] = []
        self.extra_draw = None  # callable(renderer) used by capacity probes
        self.timing = {"frame": 0.0, "python": 0.0, "wait": 0.0, "submit": 0.0}
        self.fps = 0.0
        self.quit_requested = False
        self.ladder = None
        if self.stress_mode:
            from stress import StressLadder

            self.ladder = StressLadder(self, args)
        self.reset_game()

    # ---- setup ------------------------------------------------------------------------
    def _create_actions(self) -> ActionMap:
        a = ActionMap(self.window)
        a.bind(
            "left",
            keys.A,
            keys.LEFT,
            Pad(GamepadButton.DPAD_LEFT),
            Stick(GamepadAxis.LEFT_X, -1, 0.1),
        )
        a.bind(
            "right",
            keys.D,
            keys.RIGHT,
            Pad(GamepadButton.DPAD_RIGHT),
            Stick(GamepadAxis.LEFT_X, 1, 0.1),
        )
        a.bind(
            "up", keys.W, keys.UP, Pad(GamepadButton.DPAD_UP), Stick(GamepadAxis.LEFT_Y, -1, 0.1)
        )
        a.bind(
            "down",
            keys.S,
            keys.DOWN,
            Pad(GamepadButton.DPAD_DOWN),
            Stick(GamepadAxis.LEFT_Y, 1, 0.1),
        )
        a.bind(
            "fire",
            Mouse(pv.MouseButton.LEFT),
            Key(keys.SPACE),
            Stick(GamepadAxis.RIGHT_TRIGGER, 1, 0.3),
        )
        a.bind(
            "bomb",
            Mouse(pv.MouseButton.RIGHT),
            Key(keys.E),
            Pad(GamepadButton.B),
            Pad(GamepadButton.LEFT_BUMPER),
        )
        a.bind("confirm", keys.ENTER, keys.SPACE, Pad(GamepadButton.A), Pad(GamepadButton.START))
        return a

    def reset_game(self) -> None:
        self.player = np.array([W / 2, H / 2], np.float32)
        self.player_vel = np.zeros(2, np.float32)
        self.aim = 0.0
        self.lives = 3
        self.bombs = 3
        self.score = 0
        self.wave = 0
        self.wave_lock: int | None = None
        self.spawn_queue: list[tuple[float, int]] = []
        self.wave_timer = 1.0
        self.banner = ("", 0.0)
        self.invulnerable = 2.0
        self.fire_cd = 0.0
        self.time = 0.0
        self.shake = 0.0
        self.hit_flash = 0.0
        self.game_over = False
        self.enemy_shots.clear()
        self.player_shots.clear()
        self.enemies.n = 0
        self.texts: list[list] = []  # [x, y, text, age, rgb]
        self.flashes: list[list] = []  # explosion lights: [x, y, age, rgb, reach]
        self.camera_prev = (0.0, 0.0)
        self.camera_xy = (0.0, 0.0)
        self._set_debris(24)

    def _set_debris(self, n: int) -> None:
        rng = np.random.default_rng(5)
        self.debris_pos = rng.uniform((0, 0), (W, H), (n, 2)).astype(np.float32)
        self.debris_vel = rng.uniform(-25, 25, (n, 2)).astype(np.float32)
        self.debris_size = rng.uniform(22, 56, n).astype(np.float32)
        self.debris_rot = rng.uniform(0, 6.283, n).astype(np.float32)
        self.debris_spin = rng.uniform(-0.8, 0.8, n).astype(np.float32)
        self.debris_tex = rng.integers(0, 4, n)
        self.debris_sprites = pv.sprite_array(n, texture=self.tex_debris[0])
        self.debris_sprites["texture"] = np.array([t.index for t in self.tex_debris], np.uint32)[
            self.debris_tex
        ]
        self.debris_sprites["origin"] = 0.5
        self.debris_sprites["size"] = self.debris_size[:, None]

    @property
    def load(self) -> float:
        """Overdrive multiplies everything the game spawns."""
        return float(self.overdrive)

    # ---- waves ------------------------------------------------------------------------
    def start_wave(self) -> None:
        self.wave += 1
        w = self.wave
        count = int((6 + 5 * w) * self.load)
        kinds = [0] * count
        for i in range(count):
            roll = random.random()
            if w >= 2 and roll < 0.25:
                kinds[i] = 1
            elif w >= 3 and roll < 0.5:
                kinds[i] = 2
        if w % 5 == 0:
            kinds.append(3)
        span = 4.0 + w * 0.5
        self.spawn_queue = sorted((random.uniform(0, span), k) for k in kinds)
        self.spawn_clock = 0.0
        self.banner = (f"WAVE {w}" + ("  —  BOSS" if w % 5 == 0 else ""), 2.5)

    def _spawn_from_edge(self, kind: int) -> None:
        side = random.randrange(4)
        t = random.random()
        x, y = [(t * W, -60), (W + 60, t * H), (t * W, H + 60), (-60, t * H)][side]
        if kind == 3:
            x, y = W / 2, -150
        self.enemies.spawn(kind, x, y, hp_scale=1.0 + 0.15 * self.wave)

    # ---- update -----------------------------------------------------------------------
    def update(self, dt: float) -> None:
        self.time += dt
        a = self.actions
        if self.game_over:
            if a.pressed("confirm"):
                self.reset_game()
            self._update_world(dt, player_alive=False)
            return

        # Player movement and aim.
        if self.autoplay:
            move, aim, firing, bomb = self._autopilot()
        else:
            move = np.array(a.vector("left", "right", "up", "down"), np.float32)
            mx, my = self.renderer.window_to_logical(*self.window.mouse.position)
            pad = self.window.gamepad(0)
            rs = pad.right_stick if pad.connected else (0.0, 0.0)
            if rs[0] * rs[0] + rs[1] * rs[1] > 0.2:
                aim = math.atan2(rs[1], rs[0])
                firing = True
            else:
                aim = math.atan2(my - self.player[1], mx - self.player[0])
                firing = a.held("fire")
            bomb = a.pressed("bomb")
        self.aim = aim
        self.player_vel = self.player_vel * 0.75 + move * 620.0 * 0.25
        self.player += self.player_vel * dt
        np.clip(self.player, (20, 20), (W - 20, H - 20), out=self.player)

        self.fire_cd -= dt
        if firing and self.fire_cd <= 0:
            self.fire_cd = 0.055
            spread = np.array([-0.08, 0.0, 0.08]) + random.uniform(-0.02, 0.02)
            ang = aim + spread
            vel = np.stack([np.cos(ang), np.sin(ang)], 1) * 1500.0
            pos = self.player + np.stack([np.cos(ang), np.sin(ang)], 1) * 26
            self.player_shots.spawn(pos, vel, PLAYER_SHOT, 5.0)
        if bomb and self.bombs > 0:
            self.bombs -= 1
            self._bomb()
        self.invulnerable = max(0.0, self.invulnerable - dt)
        self._update_world(dt, player_alive=True)

    def _autopilot(self):
        """A simple bot: orbit the centre, dodge nearby bullets, aim at the closest enemy."""
        t = self.time
        target = np.array(
            [W / 2 + math.cos(t * 0.4) * 520, H / 2 + math.sin(t * 0.7) * 300], np.float32
        )
        move = target - self.player
        n = self.enemy_shots.n
        if n:
            d = self.enemy_shots.pos[:n] - self.player
            near = (d * d).sum(1) < 140 * 140
            if near.any():
                move -= d[near].mean(0) * 6.0
        norm = float(np.hypot(*move))
        move = move / norm if norm > 1 else move * 0
        aim = self.aim + 0.03
        if self.enemies.n:
            d = self.enemies.pos[: self.enemies.n] - self.player
            i = int(np.argmin((d * d).sum(1)))
            aim = math.atan2(d[i, 1], d[i, 0])
        bomb = self.enemy_shots.n > 4000 and self.bombs > 0 and not self.stress_mode
        return move.astype(np.float32), aim, True, bomb

    def _bomb(self) -> None:
        n = self.enemy_shots.n
        if n:
            idx = np.random.default_rng().choice(n, min(n, 120), replace=False)
            for x, y in self.enemy_shots.pos[idx].tolist():
                self.swarm.burst(x, y, 24, rgba(255, 255, 255, 180), 260, 2.0)
        self.enemy_shots.clear()
        self.swarm.burst(
            float(self.player[0]), float(self.player[1]), 6000, rgba(150, 230, 255), 1600, 3.5
        )
        self.flashes.append(
            [float(self.player[0]), float(self.player[1]), 0.0, (0.6, 0.9, 1.0), 1400]
        )
        e = self.enemies
        e.hp[: e.n] -= 25
        self.shake = 30.0

    def _update_world(self, dt: float, player_alive: bool) -> None:
        e = self.enemies
        k = self.knobs

        # Waves (locked to one level while stress-testing, so the baseline stays constant).
        if self.wave_lock is not None:
            if self.wave != self.wave_lock:
                self.wave = self.wave_lock - 1
                self.start_wave()
            if e.n + len(self.spawn_queue) < int((6 + 5 * self.wave) * self.load) // 2:
                self.spawn_queue.append((self.spawn_clock + 0.2, random.choice((0, 0, 1, 2))))
        elif e.n == 0 and not self.spawn_queue:
            self.wave_timer -= dt
            if self.wave_timer <= 0:
                self.start_wave()
                self.wave_timer = 1.5
        if self.spawn_queue:
            self.spawn_clock += dt
            while self.spawn_queue and self.spawn_queue[0][0] <= self.spawn_clock:
                self._spawn_from_edge(self.spawn_queue.pop(0)[1])

        n = e.n
        if n:
            pos, vel, kind = e.pos[:n], e.vel[:n], e.kind[:n]
            to = self.player - pos
            dist = np.maximum(np.hypot(to[:, 0], to[:, 1]), 1.0)
            dirn = to / dist[:, None]
            e.phase[:n] += dt
            weave = np.where(kind == 2, np.sin(e.phase[:n] * 2.5) * 1.1, 0.0)
            c, s = np.cos(weave), np.sin(weave)
            desired = np.stack(
                [dirn[:, 0] * c - dirn[:, 1] * s, dirn[:, 0] * s + dirn[:, 1] * c], 1
            )
            # Turrets and the boss keep their distance.
            far = np.where(kind == 3, 380.0, 330.0)
            back = ((kind == 1) | (kind == 3)) & (dist < far)
            desired[back] *= -0.4
            desired *= KIND_SPEED[kind][:, None]
            vel += (desired - vel) * min(1.0, 2.5 * dt)
            pos += vel * dt
            # Keep turrets and the boss on screen once they arrived.
            inside = (kind == 1) | (kind == 3)
            pos[inside] = (
                np.clip(pos[inside], (40, 40), (W - 40, H - 40)) * 0.02 + pos[inside] * 0.98
            )
            e.flash[:n] = np.maximum(e.flash[:n] - dt * 6, 0)
            self._enemy_fire(dt)

        self.player_shots.update(dt, W, H)
        self.enemy_shots.update(dt, W, H)
        if k.bullets > self.enemy_shots.n:
            self._fill_bullets(k.bullets - self.enemy_shots.n)
        self._collide(player_alive)

        # Debris drift and wrap around.
        if len(self.debris_pos) != 24 + k.occluders:
            self._set_debris(24 + k.occluders)
        self.debris_pos += self.debris_vel * dt
        self.debris_pos %= (W, H)
        self.debris_rot += self.debris_spin * dt

        # Damage numbers rise and fade; the stress floor keeps a minimum on screen.
        texts = self.texts
        for t in texts:
            t[1] -= 50 * dt
            t[3] += dt
        self.texts = [t for t in texts if t[3] < 0.9]
        missing = k.texts - len(self.texts)
        if missing > 0:
            xs = np.random.uniform(40, W - 80, missing)
            ys = np.random.uniform(60, H - 40, missing)
            vals = np.random.randint(1, 9999, missing)
            ages = np.random.uniform(0, 0.85, missing)
            cols = zip(xs.tolist(), ys.tolist(), vals.tolist(), ages.tolist(), strict=True)
            self.texts.extend([x, y, str(v), a, (1.0, 0.9, 0.4)] for x, y, v, a in cols)
        for f in self.flashes:
            f[2] += dt
        self.flashes = [f for f in self.flashes if f[2] < 0.6]
        self.shake = max(0.0, self.shake - 60 * dt)
        self.hit_flash = max(0.0, self.hit_flash - 2.5 * dt)
        self.banner = (self.banner[0], self.banner[1] - dt)

    def _enemy_fire(self, dt: float) -> None:
        e = self.enemies
        n = e.n
        e.cd[:n] -= dt
        ready = e.cd[:n] <= 0
        on_screen = (
            (e.pos[:n, 0] > 0) & (e.pos[:n, 0] < W) & (e.pos[:n, 1] > 0) & (e.pos[:n, 1] < H)
        )
        ready &= on_screen
        kind = e.kind[:n]
        w = max(self.wave, 1)
        # Turrets: rings.
        idx = np.nonzero(ready & (kind == 1))[0]
        if len(idx):
            count = int(min(10 + 2 * w, 72) * min(self.load, 3))
            ang = np.linspace(0, 2 * np.pi, count, endpoint=False)[None, :] + e.phase[idx][:, None]
            dirs = np.stack([np.cos(ang), np.sin(ang)], -1).reshape(-1, 2)
            pos = np.repeat(e.pos[idx], count, axis=0)
            self.enemy_shots.spawn(pos, dirs * (190 + 6 * w), BULLET_COLORS[1], 7.0)
            e.cd[idx] = max(0.6, 2.0 - 0.06 * w)
        # Weavers: aimed triple shots.
        idx = np.nonzero(ready & (kind == 2))[0]
        if len(idx):
            to = self.player - e.pos[idx]
            base = np.arctan2(to[:, 1], to[:, 0])
            ang = (base[:, None] + np.array([-0.2, 0.0, 0.2])[None, :]).ravel()
            pos = np.repeat(e.pos[idx], 3, axis=0)
            self.enemy_shots.spawn(
                pos, np.stack([np.cos(ang), np.sin(ang)], 1) * 330, BULLET_COLORS[2], 6.0
            )
            e.cd[idx] = max(0.5, 1.4 - 0.04 * w)
        # Boss: a rotating spiral every 50 ms plus a dense ring every 2 s.
        idx = np.nonzero(kind == 3)[0]
        for i in idx.tolist():
            arms = int(6 * min(self.load, 4))
            ang = np.linspace(0, 2 * np.pi, arms, endpoint=False) + self.time * 1.7
            dirs = np.stack([np.cos(ang), np.sin(ang)], 1)
            if int(self.time / 0.05) != int((self.time - dt) / 0.05):
                self.enemy_shots.spawn(e.pos[i] + dirs * 60, dirs * 260, BULLET_COLORS[3], 8.0)
            if e.cd[i] <= 0:
                ring = int(96 * min(self.load, 4))
                ang = np.linspace(0, 2 * np.pi, ring, endpoint=False)
                d = np.stack([np.cos(ang), np.sin(ang)], 1)
                self.enemy_shots.spawn(
                    np.repeat(e.pos[i : i + 1], ring, 0), d * 170, BULLET_COLORS[4], 9.0
                )
                e.cd[i] = 2.0

    def _fill_bullets(self, missing: int) -> None:
        """Stress floor: spawn rings from random points until enough bullets are alive."""
        per_ring = 64
        rings = (missing + per_ring - 1) // per_ring
        centres = np.random.uniform((100, 100), (W - 100, H - 100), (rings, 2)).astype(np.float32)
        ang = np.linspace(0, 2 * np.pi, per_ring, endpoint=False)
        dirs = np.stack([np.cos(ang), np.sin(ang)], 1).astype(np.float32)
        speed = np.random.uniform(60, 260, (rings, 1, 1)).astype(np.float32)
        vel = (dirs[None] * speed).reshape(-1, 2)[:missing]
        pos = np.repeat(centres, per_ring, 0)[:missing] + vel * np.random.uniform(
            0, 2.5, (missing, 1)
        ).astype(np.float32)
        colors = BULLET_COLORS[np.random.randint(0, len(BULLET_COLORS), missing)]
        self.enemy_shots.spawn(pos, vel, colors, 6.0)

    def _collide(self, player_alive: bool) -> None:
        e = self.enemies
        n = e.n
        shots = self.player_shots
        if n and shots.n:
            # Rasterise enemy ids into a coarse grid, then each shot looks up its cell: O(n).
            grid = np.full((GH, GW), -1, np.int32)
            cx = (e.pos[:n, 0] // CELL).astype(np.int32)
            cy = (e.pos[:n, 1] // CELL).astype(np.int32)
            ids = np.arange(n, dtype=np.int32)
            for reach, sel in ((1, e.kind[:n] != 3), (3, e.kind[:n] == 3)):
                for dy in range(-reach, reach + 1):
                    for dx in range(-reach, reach + 1):
                        gx, gy = cx[sel] + dx, cy[sel] + dy
                        ok = (gx >= 0) & (gx < GW) & (gy >= 0) & (gy < GH)
                        grid[gy[ok], gx[ok]] = ids[sel][ok]
            sp = shots.pos[: shots.n]
            sx = np.clip((sp[:, 0] // CELL).astype(np.int32), 0, GW - 1)
            sy = np.clip((sp[:, 1] // CELL).astype(np.int32), 0, GH - 1)
            hit_id = grid[sy, sx]
            cand = hit_id >= 0
            if cand.any():
                d = sp[cand] - e.pos[hit_id[cand]]
                close = (d * d).sum(1) < (KIND_RADIUS[e.kind[hit_id[cand]]] + 5) ** 2
                hits = np.zeros(shots.n, bool)
                hits[np.nonzero(cand)[0][close]] = True
                if hits.any():
                    victims = hit_id[hits]
                    np.subtract.at(e.hp, victims, 1.0)  # handles several hits on one enemy
                    e.flash[victims] = 1.0
                    for x, y in sp[hits][:6].tolist():
                        self.texts.append(
                            [x + random.uniform(-8, 8), y - 10, "1", 0.0, (1.0, 1.0, 1.0)]
                        )
                    shots.keep(~hits)
        # Deaths.
        if n:
            dead = e.hp[:n] <= 0
            if dead.any():
                for i in np.nonzero(dead)[0].tolist():
                    kind = int(e.kind[i])
                    x, y = e.pos[i].tolist()
                    big = kind == 3
                    self.swarm.burst(
                        x,
                        y,
                        4000 if big else int(160 * min(self.load, 4)),
                        KIND_BURST[kind],
                        900 if big else 420,
                    )
                    self.flashes.append([x, y, 0.0, tuple(KIND_RGB[kind]), 900 if big else 260])
                    self.score += int(KIND_SCORE[kind]) * max(self.wave, 1)
                    self.texts.append(
                        [
                            x,
                            y - 20,
                            f"+{int(KIND_SCORE[kind]) * max(self.wave, 1)}",
                            0.0,
                            (1.0, 0.85, 0.3),
                        ]
                    )
                    self.shake = max(self.shake, 26 if big else 5)
                e.keep(~dead)
        if not player_alive:
            return
        # Player hit by bullets or enemies.
        hit = False
        bs = self.enemy_shots
        if bs.n:
            d = bs.pos[: bs.n] - self.player
            touch = (d * d).sum(1) < (bs.radius[: bs.n] + 7) ** 2
            if touch.any():
                hit = True
                bs.keep(~touch)
        if e.n:
            d = e.pos[: e.n] - self.player
            if ((d * d).sum(1) < (KIND_RADIUS[e.kind[: e.n]] + 10) ** 2).any():
                hit = True
        if hit and self.invulnerable <= 0 and not self.god:
            self.lives -= 1
            self.invulnerable = 2.5
            self.hit_flash = 1.0
            self.shake = 40.0
            self.swarm.burst(
                float(self.player[0]), float(self.player[1]), 3000, rgba(140, 240, 255), 900, 3.0
            )
            self.enemy_shots.clear()
            if self.lives < 0:
                self.game_over = True
                self.banner = ("GAME OVER", 1e9)
        elif hit and self.god:
            self.hit_flash = max(self.hit_flash, 0.3)

    # ---- render -----------------------------------------------------------------------
    def render(self, frame_dt: float) -> None:
        r = self.renderer
        k = self.knobs
        sx = random.uniform(-1, 1) * self.shake
        sy = random.uniform(-1, 1) * self.shake
        self.camera_prev, self.camera_xy = self.camera_xy, (sx, sy)
        cam = Camera(sx, sy)
        px, py = float(self.player[0]), float(self.player[1])

        if self.swarm.ambient != k.particles:
            self.swarm.set_ambient(k.particles)
        self.swarm.update(min(frame_dt, 0.05), self.time, (px, py))  # compute dispatch

        core_e, glow_e = self.enemy_shots.sprites()
        core_p, glow_p = self.player_shots.sprites(glow_scale=3.0, glow_alpha=0x70)

        with r.debug_group("floor"):
            r.set_target(self.scene_rt)
            r.camera = cam
            pad = 192
            r.draw_sprite(
                self.tex_grid,
                -pad,
                -pad,
                W + 2 * pad,
                H + 2 * pad,
                src=(0, 0, W + 2 * pad, H + 2 * pad),
                wrap=Wrap.REPEAT,
                filter=Filter.NEAREST,
            )

        with r.debug_group("trails"):
            prev, cur = self.trail
            r.set_target(cur)
            dx, dy = sx - self.camera_prev[0], sy - self.camera_prev[1]
            r.apply(self.fade, prev, {"keep": 0.86, "offset": (dx, dy)})
            r.camera = cam
            r.sprite_blend = BlendMode.ADDITIVE
            r.draw_sprites(glow_e)
            r.draw_sprites(glow_p)
            self.trail = [cur, prev]

        with r.debug_group("lighting"):
            self._build_lights(px, py)
            self._build_occluders()
            r.set_target(None)
            self.lighting.apply(self.scene_rt, (sx, sy), shadows=True)

        if k.targets:
            self._stress_targets(cur)

        r.camera = cam
        r.sprite_blend = BlendMode.ALPHA
        # Debris.
        ds = self.debris_sprites
        ds["pos"] = self.debris_pos
        ds["rotation"] = self.debris_rot
        r.draw_sprites(ds)
        # Trails (already in screen space).
        r.camera = None
        r.sprite_blend = BlendMode.ADDITIVE
        r.draw_sprite(cur, 0, 0, W, H)
        r.camera = cam

        if k.raw_sprites:
            self._draw_raw(k.raw_sprites)
        if k.buffer_sprites:
            self._draw_buffer_sprites(k.buffer_sprites)
        if k.draw_calls:
            self._draw_fragmented(k.draw_calls)

        # Particles (custom pipeline, additive).
        self.swarm.draw((sx, sy), CANVAS)

        # Enemies.
        e = self.enemies
        if e.n:
            spr = pv.sprite_array(e.n)
            spr["texture"] = np.array([t.index for t in self.tex_kind], np.uint32)[e.kind[: e.n]]
            spr["pos"] = e.pos[: e.n]
            spr["size"] = KIND_SIZE[e.kind[: e.n]][:, None]
            spr["origin"] = 0.5
            spr["rotation"] = e.phase[: e.n] * np.where(e.kind[: e.n] == 1, 0.6, 1.5)
            # A hit flashes the enemy red: lower green and blue of the white tint.
            gb = np.uint32(255) - (e.flash[: e.n] * 180).astype(np.uint32)
            spr["color"] = np.uint32(0xFF0000FF) | (gb << np.uint32(8)) | (gb << np.uint32(16))
            r.sprite_blend = BlendMode.ALPHA
            r.draw_sprites(spr)

        r.sprite_blend = BlendMode.ALPHA
        r.draw_sprites(core_p)
        r.draw_sprites(core_e)

        if not self.game_over:
            blink = self.invulnerable > 0 and int(self.time * 20) % 2 == 0
            if not blink:
                r.draw_sprite(self.tex_ship, px, py, 56, 56, rotation=self.aim, origin=(0.5, 0.5))
                r.sprite_blend = BlendMode.ADDITIVE
                r.draw_circle(px, py, 6, (1.0, 1.0, 1.0, 0.9))

        if k.churn:
            self._churn(k.churn)
        if self.extra_draw is not None:
            self.extra_draw(r)

        r.camera = None
        r.sprite_blend = BlendMode.ALPHA
        self._draw_texts()
        self._draw_hud()

        self._update_post_effects()
        self.crt["aberration"] = 1.2 + self.hit_flash * 14.0

    def _build_lights(self, px: float, py: float) -> None:
        L = self.lighting
        L.begin()
        L.add(px, py, 520, (0.55, 0.85, 1.0), 1.6)
        for x, y, age, rgb, reach in self.flashes:
            L.add(x, y, reach, rgb, 2.5 * (1.0 - age / 0.6))
        e = self.enemies
        if e.n:
            L.add_many(e.pos[: e.n], KIND_SIZE[e.kind[: e.n]] * 2.2, KIND_RGB[e.kind[: e.n]], 0.5)
        extra = self.knobs.lights
        if extra:
            n = self.enemy_shots.n
            if n:  # lights ride on bullets
                idx = np.linspace(0, n - 1, min(extra, n)).astype(np.int64)
                xy = self.enemy_shots.pos[idx]
            else:
                xy = np.zeros((0, 2), np.float32)
            if len(xy) < extra:  # not enough bullets: orbiting lights
                m = extra - len(xy)
                a = np.arange(m) * 2.399 + self.time * 0.5
                rad = 80 + (np.arange(m) % 23) * 38
                orbit = np.stack([W / 2 + np.cos(a) * rad * 1.6, H / 2 + np.sin(a) * rad], 1)
                xy = np.concatenate([xy, orbit.astype(np.float32)])
            cols = np.array(
                [(1.0, 0.3, 0.7), (1.0, 0.7, 0.2), (0.4, 1.0, 0.4), (0.6, 0.5, 1.0)], np.float32
            )
            L.add_many(xy, 170.0, cols[np.arange(extra) % 4], 0.35)

    def _build_occluders(self) -> None:
        e = self.enemies
        xy = np.concatenate([self.debris_pos, e.pos[: e.n]])
        sizes = np.concatenate([self.debris_size * 0.8, KIND_SIZE[e.kind[: e.n]] * 0.55])
        self.lighting.set_occluders(xy, sizes)

    def _stress_targets(self, source: pv.Texture) -> None:
        """Extra fullscreen passes: ping-pong blur between two render targets."""
        r = self.renderer
        if not self.stress_rt:
            self.stress_rt = [r.create_render_target(W, H), r.create_render_target(W, H)]
        a, b = self.stress_rt
        src = source
        for i in range(self.knobs.targets):
            dst = a if i % 2 == 0 else b
            r.set_target(dst)
            r.apply(self.blur, src, {"direction": (1.0, 0.0) if i % 2 == 0 else (0.0, 1.0)})
            src = dst
        r.set_target(None)
        r.camera = None
        r.sprite_blend = BlendMode.ADDITIVE
        r.draw_sprite(src, 0, 0, W, H, color=(1.0, 1.0, 1.0, 0.6))

    def _draw_buffer_sprites(self, count: int) -> None:
        """Static sprites uploaded once into a GPU buffer, then drawn with no copy."""
        buf = self.sprite_buffer
        if buf is None or buf.size < count * pv.SPRITE_DTYPE.itemsize:
            if buf is not None:
                buf.release()
            buf = self.renderer.create_buffer(
                count * pv.SPRITE_DTYPE.itemsize, memory=pv.BufferMemory.GPU
            )
            rng = np.random.default_rng(1)
            chunk = 1 << 20
            for start in range(0, count, chunk):  # build and upload 1M sprites at a time
                n = min(chunk, count - start)
                f = pv.sprite_array(n, texture=pv.WHITE_TEXTURE)
                f["pos"] = rng.uniform((0, 0), (W, H), (n, 2))
                f["size"] = 2.0
                f["color"] = rgba(255, 190, 120, 90)
                buf.write(f, start * pv.SPRITE_DTYPE.itemsize)
            self.sprite_buffer = buf
        self.renderer.sprite_blend = BlendMode.ALPHA
        self.renderer.draw_sprites(buf, count=count)

    def _draw_raw(self, count: int) -> None:
        if self.raw_field is None or len(self.raw_field) != count:
            rng = np.random.default_rng(1)
            f = pv.sprite_array(count, texture=pv.WHITE_TEXTURE)
            f["pos"] = rng.uniform((0, 0), (W, H), (count, 2))
            f["size"] = 2.0
            f["color"] = rgba(120, 160, 255, 90)
            self.raw_field = f
        self.renderer.sprite_blend = BlendMode.ALPHA
        self.renderer.draw_sprites(self.raw_field)

    def _draw_fragmented(self, batches: int) -> None:
        """32768 dots, split into ``batches`` draws by alternating the blend mode."""
        total = 32768
        if self.dot_field is None:
            rng = np.random.default_rng(2)
            f = pv.sprite_array(total, texture=pv.WHITE_TEXTURE)
            f["sampler"] = pv.sprite_sampler(shape=1)
            f["pos"] = rng.uniform((0, 0), (W, H), (total, 2))
            f["size"] = 5.0
            f["color"] = rgba(255, 255, 255, 60)
            self.dot_field = f
        r = self.renderer
        step = max(1, total // batches)
        modes = (BlendMode.ALPHA, BlendMode.ADDITIVE)
        field = self.dot_field
        for i, start in enumerate(range(0, step * batches, step)):
            r.sprite_blend = modes[i & 1]
            r.draw_sprites(field[start % total : start % total + step])
        r.sprite_blend = BlendMode.ALPHA

    def _churn(self, count: int) -> None:
        """Create, draw and release ``count`` textures this frame (deletion queue, uploads)."""
        r = self.renderer
        pool = self.noise_pool
        for i in range(count):
            tex = r.create_texture(pool[i % len(pool)])
            r.draw_sprite(tex, (i * 37) % (W - 32), 60 + (i * 53) % (H - 120), 32, 32)
            tex.release()

    def _draw_texts(self) -> None:
        r = self.renderer
        font = self.font_dmg
        for x, y, text, age, rgb in self.texts:
            alpha = 1.0 - age / 0.9
            r.draw_text(font, text, x, y, color=(rgb[0], rgb[1], rgb[2], alpha))

    def _draw_hud(self) -> None:
        r = self.renderer
        f = self.font
        r.draw_text(f, f"SCORE {self.score:,}", 30, 24, color=(1.0, 1.0, 1.0))
        r.draw_text(f, f"WAVE {self.wave}", W / 2 - 60, 24, color=(0.7, 0.85, 1.0))
        lives = str(max(self.lives, 0)) if not self.god else "GOD"
        r.draw_text(
            f,
            f"LIVES {lives}   BOMBS {self.bombs}   OVERDRIVE x{self.overdrive}",
            W - 620,
            24,
            color=(1.0, 0.8, 0.5),
        )
        title, left = self.banner
        if left > 0 and title:
            alpha = min(1.0, left)
            w, _ = self.font_big.measure(title)
            r.draw_text(
                self.font_big, title, (W - w) / 2, H / 2 - 160, color=(1.0, 1.0, 1.0, alpha)
            )
            if self.game_over:
                msg = "Press Enter / (A) to restart"
                w2, _ = f.measure(msg)
                r.draw_text(f, msg, (W - w2) / 2, H / 2 - 40, color=(0.8, 0.9, 1.0))
        if self.show_stats:
            self._draw_stats()
        if self.ladder is not None:
            y = H - 40 - 30 * len(self.ladder.status_lines())
            r.draw_rect(20, y - 16, 1100, H - y, (0.0, 0.0, 0.0, 0.6))
            for line in self.ladder.status_lines():
                r.draw_text(f, line, 36, y, color=(0.5, 1.0, 0.7))
                y += 30

    def _draw_stats(self) -> None:
        r = self.renderer
        s = r.frame_stats
        t = self.timing
        ms = {k: v * 1000 for k, v in t.items()}
        bullets = self.enemy_shots.n + self.player_shots.n
        swarm_mb = self.swarm.memory_bytes / 2**20
        lines = [
            f"{self.fps:6.0f} FPS   frame {ms['frame']:6.2f} ms   python {ms['python']:6.2f}   "
            f"wait(GPU) {ms['wait']:6.2f}   submit {ms['submit']:6.2f}",
            f"sprites {s['sprites']:,}   draw calls {s['draw_calls']:,}   "
            f"passes {s['passes']}   dispatches {s['dispatches']}",
            f"bullets {bullets:,}   enemies {self.enemies.n}   "
            f"particles {self.swarm.count:,} ({swarm_mb:.0f} MB)   lights {self.lighting.count}   "
            f"occluders {self.lighting.occluder_count:,}",
            f"textures {r.texture_count}/{r.max_textures}   buffers {r.buffer_count}   "
            f"pipelines {r.pipeline_count}   pending deletions {r.pending_deletions}   "
            f"texts {len(self.texts):,}   {r.present_mode}",
        ]
        r.draw_rect(20, 64, 1180, 30 * len(lines) + 16, (0.0, 0.0, 0.0, 0.55))
        for i, line in enumerate(lines):
            r.draw_text(self.font_small, line, 32, 72 + 30 * i, color=(0.85, 1.0, 0.85))

    def _update_post_effects(self) -> None:
        n = self.knobs.effects
        if n == self._effect_chain_len:
            return
        r = self.renderer
        while len(self.extra_effects) < n:  # one pipeline per extra effect
            fx = r.load_effect(SHADERS / "passthrough.frag", name=f"pass{len(self.extra_effects)}")
            fx["gain"] = 1.0
            self.extra_effects.append(fx)
        r.post_effects = [self.bloom, self.crt, *self.extra_effects[:n]]
        self._effect_chain_len = n

    # ---- loop -------------------------------------------------------------------------
    def handle_events(self) -> None:
        kb = self.window.keyboard
        if kb.pressed(keys.ESCAPE):
            self.quit_requested = True
        if kb.pressed(keys.F3):
            self.show_stats = not self.show_stats
        if kb.pressed(keys.F11):
            self.window.mode = (
                pv.WindowMode.WINDOWED
                if self.window.mode == pv.WindowMode.BORDERLESS
                else pv.WindowMode.BORDERLESS
            )
        if kb.pressed(keys.PAGE_UP):
            self.overdrive = min(10, self.overdrive + 1)
            self.banner = (f"OVERDRIVE x{self.overdrive}", 1.5)
        if kb.pressed(keys.PAGE_DOWN):
            self.overdrive = max(1, self.overdrive - 1)
            self.banner = (f"OVERDRIVE x{self.overdrive}", 1.5)
        if kb.pressed(keys.F2):
            self.autoplay = not self.autoplay

    def run(self) -> None:
        r = self.renderer
        args = self.args
        last = started = time.perf_counter()
        fps_frames, fps_start = 0, last
        try:
            while not self.quit_requested:
                t0 = time.perf_counter()
                dt = t0 - last
                last = t0
                self.window.poll_events()
                if self.window.should_close:
                    break
                self.handle_events()
                self.actions.update(dt)
                try:
                    self.update(min(dt, 1 / 30))
                    self.actions.end_step()
                    t1 = time.perf_counter()
                    if not r.begin_frame():
                        time.sleep(0.01)
                        continue
                    t2 = time.perf_counter()
                    self.render(dt)
                    t3 = time.perf_counter()
                    last_frame = bool(args.frames) and r.frame_count + 1 >= args.frames
                    pixels = r.end_frame(capture=bool(args.screenshot) and last_frame)
                    t4 = time.perf_counter()
                except Exception as exc:  # noqa: BLE001 - the stress ladder records failures
                    if self.ladder is None:
                        raise
                    if r.in_frame:
                        try:
                            r.end_frame()
                        except Exception:  # noqa: BLE001
                            pass
                    self.ladder.on_error(exc)
                    continue
                if pixels is not None:
                    art.write_png(args.screenshot, pixels)
                    print(f"screenshot saved to {args.screenshot}")
                self.timing = {
                    "frame": t4 - t0,
                    "python": (t1 - t0) + (t3 - t2),
                    "wait": t2 - t1,
                    "submit": t4 - t3,
                }
                fps_frames += 1
                if t4 - fps_start >= 0.5:
                    self.fps = fps_frames / (t4 - fps_start)
                    fps_frames, fps_start = 0, t4
                if self.ladder is not None:
                    self.ladder.on_frame(self.timing, r.frame_stats)
                if args.frames and r.frame_count >= args.frames:
                    break
        finally:
            if self.ladder is not None:
                self.ladder.finish()
            elapsed = max(time.perf_counter() - started, 1e-9)
            print(
                f"{r.frame_count} frames in {elapsed:.1f} s "
                f"({r.frame_count / elapsed:.0f} FPS avg) | "
                f"wave {self.wave} | score {self.score:,} | validation errors {r.validation_errors}"
            )
            r.close()


def main() -> None:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--stress", nargs="*", metavar="DIM")
    parser.add_argument("--threshold", type=float, default=60.0)
    parser.add_argument("--to-failure", action="store_true")
    parser.add_argument("--measure", type=int, default=120)
    parser.add_argument("--report-dir")
    parser.add_argument("--autoplay", action="store_true")
    parser.add_argument("--god", action="store_true")
    parser.add_argument("--overdrive", type=int, default=1)
    parser.add_argument("--frames", type=int, default=0)
    parser.add_argument("--screenshot")
    parser.add_argument("--window", default="1600x900")
    parser.add_argument("--no-vsync", action="store_true")
    parser.add_argument("--no-ray-queries", action="store_true")
    parser.add_argument("--particle-memory", choices=("gpu", "shared"), default="gpu")
    parser.add_argument("--validation", action="store_true")
    parser.add_argument("--font")
    args = parser.parse_args()
    if args.screenshot and not args.frames:
        args.frames = 300
    Overload(args).run()


if __name__ == "__main__":
    main()
