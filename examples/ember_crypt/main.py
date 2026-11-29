"""Ember Crypt: the PyVkGame tutorial game.

Find the five ember crystals hidden in the crypt, talk to the spirit, and take the stairs
down once the sealed door has opened. Every feature of PyVkGame is used somewhere; the
tutorial in docs/tutorial/ walks through this code chapter by chapter.

    python examples/ember_crypt/main.py [options]

Options:
    --window WxH          window size (default 1280x720; the canvas is always 1280x720)
    --font PATH           TTF/OTF font (default: a system font)
    --frames N            quit after N frames
    --screenshot PNG      run --frames frames (default 240) with a fixed clock, save the last
    --autoplay            drive the game with injected input and a virtual gamepad
    --no-ray-queries      light the crypt without ray-traced shadows
    --no-hot-reload       don't watch the shader files
    --fresh               ignore (and don't overwrite) the saved settings
    --dlss                NVIDIA DLSS: 1280x720 canvas upscaled into a 1920x1080 window
    --reflex MODE         NVIDIA Reflex: off, low_latency or boost
    --validation          turn the Vulkan validation layer on

Controls (rebindable from Options): move with arrows/WASD/d-pad/left stick, run with Shift
/ RB / RT, interact with E/Enter/(A), Tab or (Y) for the big map, Esc/P/Start to pause,
F3 debug overlay, F11 fullscreen, mouse wheel to zoom. Drop a PNG on the window to change
the spirit's portrait.
"""

from __future__ import annotations

import argparse
import math
import struct
import time
import zlib
from dataclasses import dataclass
from pathlib import Path

import art
import numpy as np
from lighting import Lighting
from minimap import Minimap
from particles import Fireflies
from settings import Settings, create_actions, settings_path
from ui import DIM, GOLD, TEXT, Dialog, Fonts, Menu, binding_label, find_font, key_label, panel
from world import build_layers, load_world

import pyvkgame as pv
from pyvkgame import BlendMode, EventType, Filter, GamepadAxis, GamepadButton, keys

SHADERS = Path(__file__).parent / "shaders"
CANVAS = (1280, 720)
PLAYER_SPEED = 110.0  # world pixels per second
CRYSTALS_FOR_DOOR = 3

INTRO = [
    "Ah... a living soul, at last. Welcome to the Ember Crypt.",
    "Five ember crystals still glow somewhere in these halls. Bring me three and the "
    "sealed door to the south will open. Find all five, and the stairs below will let "
    "you leave.",
    "Mind the dark. Your lantern only reaches so far, and walls cast long shadows here.",
]


@dataclass
class Crystal:
    pos: tuple[float, float]
    taken: bool = False


@dataclass
class Flight:
    """A picked-up crystal flying to its HUD slot."""

    start: tuple[float, float]
    slot: int
    t: float = 0.0


class EmberCrypt(pv.App):
    # App options as class attributes (each can also be passed to __init__).
    title = "Ember Crypt — a PyVkGame tutorial"
    size = (1280, 720)
    logical_size = CANVAS  # the game always draws in 1280×720, scaled to the window
    clear_color = (0.0, 0.0, 0.0)
    fixed_dt = 1 / 60

    def __init__(self, args: argparse.Namespace, **options: object) -> None:
        # setup() runs inside App.__init__, so everything it needs is stored first.
        self.args = args
        self.settings_file = settings_path()
        self.settings = Settings() if args.fresh else Settings.load(self.settings_file)
        options.setdefault("scale_mode", pv.ScaleMode[self.settings.scale_mode])
        options.setdefault("mode", pv.WindowMode[self.settings.window_mode])
        options.setdefault("vsync", self.settings.vsync)
        super().__init__(**options)

    # ---- App hooks ------------------------------------------------------------------
    def create_actions(self) -> pv.ActionMap:
        actions = create_actions(self.window)
        if self.settings.bindings:
            actions.load_dict(self.settings.bindings)  # the player's own key bindings
        return actions

    def setup(self) -> None:
        r = self.renderer
        print(f"PyVkGame {pv.__version__} ({pv.build_type()}) on {r.device.name}")
        print(f"  ray queries: {r.ray_query_supported}, storage textures: "
              f"{r.storage_textures_supported}, validation: {r.validation_enabled}")  # fmt: skip
        if not r.storage_textures_supported:
            raise SystemExit("This GPU has no storage image support (needed for the minimap).")
        r.letterbox_color = (0, 0, 0)
        r.hot_reload = not self.args.no_hot_reload

        # Textures. A real game would load_texture("tiles.png"); see art.py.
        self.tiles = pv.Atlas.grid(r.create_texture(art.make_tileset()), art.TILE)
        self.hero = pv.Atlas.grid(r.create_texture(art.make_hero()), art.TILE)
        self.crystal = r.create_texture(art.make_crystal())
        self.spirit_tex = r.create_texture(art.make_spirit())
        self.glow = r.create_texture(art.make_glow())
        self.ui = pv.Atlas(r.create_texture(art.make_ui()),
                           {"crystal": (0, 0, 16, 16), "empty": (16, 0, 16, 16),
                            "arrow": (32, 4, 12, 8)})  # fmt: skip
        self.flame_frames = art.make_flame_frames()
        self.flame = r.create_texture(self.flame_frames[0])
        self.portrait: pv.Texture = self.spirit_tex

        self.fonts = Fonts(r, find_font(self.args.font))

        # The world, its tile layers and the GPU systems built on top of it.
        self.world = load_world()
        self.ground, self.door_layer = build_layers(self.world, self.tiles)
        self.door_base = self.door_layer.copy()
        self.scene_target = r.create_render_target(*CANVAS)
        self.lighting = Lighting(r, self.world, ray_queries=not self.args.no_ray_queries)
        print(f"  shadows: {'ray-traced' if self.lighting.ray_queries else 'off'}")
        self.minimap = Minimap(r, self.world, self.lighting.scene)
        homes = [*self.world.runes, self.world.spirit]
        self.fireflies = Fireflies(r, homes, per_home=24)

        # Post effects. The vignette has a Slang version, used when slangc is installed.
        enabled = pv.compilers.enable(r)  # {".slang": path, ".hlsl": path} for what was found
        vignette_file = "vignette.frag.slang" if ".slang" in enabled else "vignette.frag"
        print(f"  shader front ends: GLSL (built in) {' '.join(enabled)}; vignette: "
              f"{vignette_file}")  # fmt: skip
        self.grade = r.load_effect(SHADERS / "grade.frag")
        self.grade["saturation"] = 1.15
        self.grade["contrast"] = 1.08
        self.grade["tint"] = (1.04, 1.0, 0.94, 1.0)
        self.grade["flash"] = 0.0
        self.vignette = r.load_effect(SHADERS / vignette_file)
        self.vignette["strength"] = 1.0
        self.apply_post_effects()

        self.camera = pv.Camera(zoom=2.0)
        r.motion_camera = self.camera  # DLSS: motion vectors follow the world camera

        self.state = "title"
        self.player_name = ""
        self.debug = self.args.autoplay
        self.big_map = False
        self.toasts: list[list] = []
        self.menu: Menu | None = None
        self.dialog: Dialog | None = None
        self.state_before_menu = "play"
        self.shader_errors: list[str] = []
        self.swallow_input = False
        self.reset_game()

    def reset_game(self) -> None:
        self.player = list(self.world.player_start)
        self.previous = tuple(self.player)
        self.facing, self.flip, self.walk = "down", False, 0.0
        self.crystals = [Crystal(p) for p in self.world.crystals]
        self.found = 0
        self.flying: list[Flight] = []
        self.door = 0.0  # 0 closed → 1 open
        self.world.door_open = False
        self.door_layer[:] = self.door_base
        self.lighting.set_door(0.0)
        self.minimap.reset = True
        self.minimap.dirty = True
        self.play_time = 0.0
        self.renderer.dlss_reset()  # a scene cut: drop DLSS history

    def on_event(self, event: pv.Event) -> None:
        """Every input/window event, once, in order (before the frame's updates)."""
        t = event.type
        if t == EventType.SCROLL and self.state == "play":
            self.camera.zoom = min(3.0, max(1.0, self.camera.zoom + event.dy * 0.25))
        elif t == EventType.DROP:
            for path in event.paths:
                try:
                    self.portrait = self.renderer.load_texture(path)
                    self.toast(f"New portrait: {Path(path).name}")
                except pv.PyVkGameError as error:
                    self.toast(f"Can't load {Path(path).name}: {error}")
        elif t == EventType.GAMEPAD_CONNECTED:
            self.toast(f"Gamepad connected: {self.window.gamepad(event.gamepad).name}")
        elif t == EventType.GAMEPAD_DISCONNECTED:
            self.toast("Gamepad disconnected")
        elif t == EventType.FOCUS and not event.focused and self.state == "play":
            self.open_pause()  # Alt+Tab pauses the game
        elif self.state == "title":
            self.title_event(event)
        elif self.state == "rebind" and t == EventType.KEY_DOWN:
            self.finish_rebind(event.key)

    def on_close(self) -> bool:
        """The window's close button / Alt+F4: ask first, unless we're on the title."""
        if self.state in ("title", "quit"):
            return True
        self.state_before_menu = self.state if self.state != "pause" else "play"
        self.state = "quit"
        self.menu = Menu("Quit Ember Crypt?", ["Keep playing", "Quit"])
        return False  # keep the window open

    def shutdown(self) -> None:
        """Called once when the loop ends, before the renderer closes."""
        r = self.renderer
        if not self.args.fresh:
            self.save_settings()
        print(f"{self.frame} frames, {self.fps:.0f} FPS at the end, validation errors: "
              f"{r.validation_errors}, crystals found: {self.found}")  # fmt: skip
        if r.streamline_active:
            print(f"DLSS: active={r.dlss_active} quality={r.dlss_quality} {r.dlss_status}")
            print(f"Reflex {r.reflex_mode.name}: {r.latency_report()}")
        elif self.streamline:  # asked for, but not available
            print(f"Streamline unavailable: {r.streamline_error}")

    # ---- update -------------------------------------------------------------------------
    def update(self, dt: float) -> None:
        a = self.actions
        if self.swallow_input:
            # The Enter press (a TEXT/KEY event) that started the game is also a latched
            # "confirm" action: skip one step so it doesn't skip the first dialog page.
            self.swallow_input = False
            return
        if self.args.autoplay:
            self.autoplay()
        if a.pressed("debug"):
            self.debug = not self.debug
        if a.pressed("fullscreen"):
            borderless = self.window.mode == pv.WindowMode.WINDOWED
            self.window.mode = pv.WindowMode.BORDERLESS if borderless else pv.WindowMode.WINDOWED
        for toast in self.toasts:
            toast[1] -= dt
        self.toasts = [t for t in self.toasts if t[1] > 0]
        self.grade["flash"] = max(0.0, self.grade["flash"] - dt * 2.0)
        self.update_crystal_flights(dt)
        self.previous = tuple(self.player)

        if self.state == "play":
            self.update_play(dt)
        elif self.state == "dialog":
            assert self.dialog is not None
            self.dialog.update(dt, fast=a.held("confirm") or a.held("interact"))
            if a.pressed("confirm") or a.pressed("interact"):
                if not self.dialog.advance(self.fonts.body, 820):
                    self.dialog = None
                    self.state = "play"
        elif self.state in ("pause", "options", "quit", "victory"):
            self.update_menu()

    def update_play(self, dt: float) -> None:
        a = self.actions
        self.play_time += dt
        if a.pressed("pause"):
            self.open_pause()
            return
        if a.pressed("menu"):
            self.big_map = not self.big_map
        dx, dy = a.vector("left", "right", "up", "down")  # analog on sticks, length ≤ 1
        speed = PLAYER_SPEED * (1.7 if a.held("run") else 1.0)
        x, y = self.player
        if not self.world.blocked(x + dx * speed * dt, y, 9):  # one axis at a time: slide
            x += dx * speed * dt
        if not self.world.blocked(x, y + dy * speed * dt, 9):
            y += dy * speed * dt
        self.player = [x, y]
        if abs(dx) > 0.1 or abs(dy) > 0.1:
            self.walk += dt * 8 * (speed / PLAYER_SPEED)
            if abs(dx) > abs(dy):
                self.facing, self.flip = "side", dx > 0
            else:
                self.facing = "down" if dy > 0 else "up"
        else:
            self.walk = 0.0

        for crystal in self.crystals:
            cx, cy = crystal.pos
            if not crystal.taken and math.hypot(cx - x, cy - y) < 22:
                crystal.taken = True
                self.found += 1
                self.flying.append(Flight(self.world_to_screen(cx, cy - 10), self.found - 1))
                self.grade["flash"] = 1.0
                if self.found == CRYSTALS_FOR_DOOR:
                    self.toast("Somewhere to the south, a door grinds open...")
                elif self.found == len(self.crystals):
                    self.toast("All five crystals! The stairs await.")

        if self.found >= CRYSTALS_FOR_DOOR and self.door < 1.0:
            self.door = min(1.0, self.door + dt / 1.5)
            self.set_door(self.door)

        sx, sy = self.world.spirit
        if math.hypot(sx - x, sy - y) < 56 and a.pressed("interact"):
            self.talk()
        ex, ey = self.world.exit
        if math.hypot(ex - x, ey - y) < 20:
            if self.found == len(self.crystals):
                self.state = "victory"
                minutes, seconds = divmod(int(self.play_time), 60)
                self.menu = Menu(f"Well done, {self.player_name}! Time {minutes}:{seconds:02d}",
                                 ["Play again", "Back to title"])  # fmt: skip
            elif not self.toasts:
                self.toast(f"The stairs are sealed: {len(self.crystals) - self.found} "
                           "crystal(s) left.")  # fmt: skip

    def set_door(self, k: float) -> None:
        """The door sinks into the floor: edit its sprites' numpy records in place."""
        base = self.door_base
        self.door_layer["pos"][:, 1] = base["pos"][:, 1] + art.TILE * k
        self.door_layer["size"][:, 1] = art.TILE * (1 - k)
        v0, v1 = base["uv"][:, 1], base["uv"][:, 3]
        self.door_layer["uv"][:, 3] = v0 + (v1 - v0) * (1 - k)
        self.lighting.set_door(k)
        if k >= 1.0 and not self.world.door_open:
            self.world.door_open = True
            self.minimap.dirty = True

    def talk(self) -> None:
        if self.found == 0:
            pages = INTRO
        elif self.found < CRYSTALS_FOR_DOOR:
            pages = [f"{self.found} crystal(s)... {CRYSTALS_FOR_DOOR - self.found} more "
                     "and the southern door will yield."]  # fmt: skip
        elif self.found < len(self.crystals):
            pages = ["The door is open. One crystal waits beyond it, near the stairs."]
        else:
            pages = ["You have them all. Go now, the stairs are in the far south-east."]
        self.dialog = Dialog("Spirit of the Crypt", pages)
        self.dialog.layout(self.fonts.body, 820)
        self.state = "dialog"

    # ---- menus -------------------------------------------------------------------------
    def open_pause(self) -> None:
        self.state = "pause"
        self.menu = Menu("Paused", ["Resume", "Options", "Back to title", "Quit"])

    def options_items(self) -> list[str]:
        r, s = self.renderer, self.settings
        rays = str(s.shadow_rays) if self.lighting.ray_queries else "n/a (no ray queries)"
        return [
            f"Scaling: {r.scale_mode.name}",
            f"Window: {self.window.mode.name}",
            f"VSync: {'on' if r.vsync else 'off'}",
            f"Colour grading: {'on' if s.grading else 'off'}",
            f"Vignette: {'on' if s.vignette else 'off'}",
            f"Shadow rays per light: {rays}",
            f"Interact key: {self.key_label('interact')}",
            "Back",
        ]

    def key_label(self, action: str) -> str:
        keys_ = [key_label(b.code) for b in self.actions.bindings(action) if isinstance(b, pv.Key)]
        return ", ".join(keys_) or "none"

    def update_menu(self) -> None:
        assert self.menu is not None
        clicked = self.actions.pressed("click")  # latched: never lost between fixed steps
        choice = self.menu.navigate(self.actions, self.mouse_position, clicked)
        back = self.actions.pressed("cancel") or self.actions.pressed("pause")
        item = self.menu.items[self.menu.selected]
        if self.state == "pause":
            if back or (choice == 2 and item == "Resume"):
                self.state = "play"
            elif choice == 2 and item == "Options":
                self.state = "options"
                self.menu = Menu("Options", self.options_items())
            elif choice == 2 and item == "Back to title":
                self.state = "title"
            elif choice == 2 and item == "Quit":
                self.quit()
        elif self.state == "options":
            if back or (choice == 2 and item == "Back"):
                self.save_settings()
                self.open_pause()
                return
            if choice != 0:
                self.change_option(self.menu.selected, -1 if choice == -1 else 1)
                self.menu.items = self.options_items()
        elif self.state == "quit":
            if back or (choice == 2 and item == "Keep playing"):
                self.state = self.state_before_menu
            elif choice == 2:
                self.quit()
        elif self.state == "victory" and choice == 2:
            self.reset_game()
            self.state = "play" if item == "Play again" else "title"

    def change_option(self, index: int, step: int) -> None:
        r, s = self.renderer, self.settings
        if index == 0:
            modes = [pv.ScaleMode.FIT, pv.ScaleMode.INTEGER, pv.ScaleMode.STRETCH]
            if r.dlss_available:
                modes.append(pv.ScaleMode.DLSS)
            current = modes.index(r.scale_mode) if r.scale_mode in modes else 0
            r.scale_mode = modes[(current + step) % len(modes)]
            s.scale_mode = r.scale_mode.name
        elif index == 1:
            window_modes = list(pv.WindowMode)
            current = window_modes.index(self.window.mode)
            self.window.mode = window_modes[(current + step) % len(window_modes)]
            s.window_mode = self.window.mode.name
        elif index == 2:
            r.vsync = s.vsync = not r.vsync
        elif index == 3:
            s.grading = not s.grading
        elif index == 4:
            s.vignette = not s.vignette
        elif index == 5:
            s.shadow_rays = (s.shadow_rays - 1 + step) % 8 + 1
        elif index == 6 and step == 1:
            self.state = "rebind"  # the next key pressed (on_event) becomes the binding
        self.apply_post_effects()

    def finish_rebind(self, key: int) -> None:
        if key != keys.ESCAPE:
            others = [b for b in self.actions.bindings("interact") if not isinstance(b, pv.Key)]
            self.actions.unbind("interact")
            self.actions.bind("interact", key, *others)
            self.toast(f"Interact is now {self.key_label('interact')}")
        self.state = "options"
        assert self.menu is not None
        self.menu.items = self.options_items()

    def apply_post_effects(self) -> None:
        chain = []
        if self.settings.grading:
            chain.append(self.grade)
        if self.settings.vignette:
            chain.append(self.vignette)
        self.renderer.post_effects = chain  # run in order on the canvas at end_frame()

    def save_settings(self) -> None:
        if self.args.fresh:
            return
        self.settings.bindings = self.actions.to_dict()
        self.settings.save(self.settings_file)

    # ---- title screen: text input -------------------------------------------------------
    def title_event(self, event: pv.Event) -> None:
        t = event.type
        if t == EventType.TEXT:  # typed characters, with the keyboard layout and accents
            self.player_name = (self.player_name + event.text)[:16]
        elif t in (EventType.KEY_DOWN, EventType.KEY_REPEAT):
            if event.key == keys.BACKSPACE:
                self.player_name = self.player_name[:-1]
            elif event.key == keys.V and event.mods & pv.MOD_CONTROL:
                self.player_name = (self.player_name + self.window.clipboard.strip())[:16]
            elif event.key == keys.ENTER and t == EventType.KEY_DOWN:
                self.start_game()
            elif event.key == keys.ESCAPE:
                self.quit()
        elif t == EventType.MOUSE_DOWN and event.button == pv.MouseButton.LEFT:
            self.start_game()

    def start_game(self) -> None:
        self.player_name = self.player_name.strip() or "Wanderer"
        self.window.title = f"Ember Crypt — {self.player_name}"
        self.reset_game()
        self.state = "play"
        self.talk()  # the spirit greets the player
        self.swallow_input = True

    # ---- helpers -----------------------------------------------------------------------
    def toast(self, text: str) -> None:
        self.toasts.append([text, 3.0])

    def world_to_screen(self, x: float, y: float) -> tuple[float, float]:
        """The sprite camera's transform: screen = (world - camera - centre) * zoom + centre."""
        c = self.camera
        cx, cy = CANVAS[0] / 2, CANVAS[1] / 2
        return (x - c.x - cx) * c.zoom + cx, (y - c.y - cy) * c.zoom + cy

    def update_crystal_flights(self, dt: float) -> None:
        for flight in self.flying:
            flight.t += dt / 0.8
        self.flying = [f for f in self.flying if f.t < 1.0]

    def autoplay(self) -> None:
        """Drive the game like a test would: injected keys/text and a virtual gamepad."""
        w, t = self.window, self.time
        if self.state == "title" and t > 0.5:
            if not self.player_name:
                w.inject_text("Autopilot")
            else:
                w.inject_key(keys.ENTER, True)
                w.inject_key(keys.ENTER, False)
        pad = 3  # slot 3, so a real gamepad in slot 0 keeps working
        buttons: list[int] = []
        axes = [0.0] * 6
        if self.state == "dialog" and int(t * 4) % 2 == 0:
            buttons.append(GamepadButton.A)
        elif self.state == "play":
            angle = int(t / 1.5) * 2.4  # a new direction every 1.5 s
            axes[GamepadAxis.LEFT_X], axes[GamepadAxis.LEFT_Y] = math.cos(angle), math.sin(angle)
        w.set_virtual_gamepad(pad, buttons, axes)

    # ---- render -------------------------------------------------------------------------
    def render(self, alpha: float) -> None:
        r = self.renderer
        t = r.time
        # Interpolate between the last two fixed updates for smooth motion at any FPS.
        px = self.previous[0] + (self.player[0] - self.previous[0]) * alpha
        py = self.previous[1] + (self.player[1] - self.previous[1]) * alpha
        if self.state == "title":  # a slow pan through the crypt behind the title
            px = 760 + 420 * math.sin(t * 0.07)
            py = 470 + 220 * math.sin(t * 0.05)
        cam = self.camera
        zoom = cam.zoom
        # Centre the camera on the player, snapped to whole screen pixels (no shimmer).
        cam.x = round((px - CANVAS[0] / 2) * zoom) / zoom
        cam.y = round((py - CANVAS[1] / 2) * zoom) / zoom

        # Torch flames: CPU-made pixels, re-uploaded with the next frame.
        self.flame.update(self.flame_frames[int(t * 12) % len(self.flame_frames)])

        with r.debug_group("simulation"):  # compute work, in submission order
            self.fireflies.update(min(self.frame_time, 0.05), t)
            self.minimap.update((px, py))
        with r.debug_group("scene"):
            self.draw_scene(px, py, t)
        with r.debug_group("lighting"):
            self.draw_lit(px, py, t)
        with r.debug_group("ui"):
            self.draw_ui(px, py, t)

        # A failed hot reload keeps the previous shader running (PyVkGame prints the full
        # message on the console); show each new error once in the game too.
        errors = r.shader_errors
        for error in errors:
            if error not in self.shader_errors:
                self.toast("shader error: " + error.splitlines()[0][:90])
        self.shader_errors = errors

    def draw_scene(self, px: float, py: float, t: float) -> None:
        """World sprites into the scene render target (the lighting reads it)."""
        r = self.renderer
        r.set_target(self.scene_target)
        r.clear((0, 0, 0, 1))
        r.camera = self.camera
        r.draw_sprites(self.ground)  # ~1,400 tiles in one call
        if self.door < 1.0:
            r.draw_sprites(self.door_layer)
        # Sprites are drawn in submission order: sort them by their feet (y) so that
        # whoever stands lower on screen is drawn last, in front.
        sprites: list[tuple[float, pv.Texture | pv.Region, float, float, dict]] = []
        for i, crystal in enumerate(self.crystals):
            if not crystal.taken:
                cx, cy = crystal.pos
                bob = math.sin(t * 2.5 + i) * 3
                sprites.append((cy, self.crystal, cx - 8, cy - 22 + bob, {}))
        sx, sy = self.world.spirit
        ghost = {"color": (1, 1, 1, 0.75)}  # 25 % transparent
        sprites.append((sy, self.spirit_tex, sx - 16, sy - 34 + math.sin(t * 1.7) * 4, ghost))
        if self.state != "title":
            row = ("down", "side", "up").index(self.facing)
            frame = (0, 1, 0, 2)[int(self.walk) % 4] if self.walk else 0
            # The sheet only faces left: flip_x mirrors it for "right".
            hero = {"flip_x": self.flip}
            sprites.append((py, self.hero[row * 3 + frame], px - 16, py - 26, hero))
        for _, image, x, y, options in sorted(sprites, key=lambda s: s[0]):
            r.draw_sprite(image, x, y, filter=Filter.NEAREST, **options)
        r.camera = None
        r.set_target(None)  # back to the canvas

    def draw_lit(self, px: float, py: float, t: float) -> None:
        """Light the scene onto the canvas, then add what glows on top."""
        r, lit = self.renderer, self.lighting
        lit.begin()
        lit.add_world_lights(t)
        if self.state != "title":
            lit.add(px, py - 8, 230, (1.0, 0.85, 0.6), 1.1, size=4)  # the player's lantern
        for crystal in self.crystals:
            if not crystal.taken:
                lit.add(*crystal.pos, 120, (1.0, 0.5, 0.2), 1.3, size=3)
        sx, sy = self.world.spirit
        lit.add(sx, sy - 16, 150, (0.5, 0.75, 1.0), 0.8, size=6)
        lit.apply(self.scene_target, self.camera, self.settings.shadow_rays)

        r.camera = self.camera
        for fx, fy in self.world.torches:  # flames are light sources: drawn after lighting
            r.draw_sprite(self.flame, fx - 8, fy - 14, filter=Filter.NEAREST)
        r.sprite_blend = BlendMode.ADDITIVE  # glows add light instead of covering
        for fx, fy in self.world.torches:
            r.draw_sprite(self.glow, fx - 24, fy - 30, 48, 48, color=(1.0, 0.55, 0.2, 0.5))
        for i, crystal in enumerate(self.crystals):
            if not crystal.taken:
                cx, cy = crystal.pos
                pulse = 0.45 + 0.2 * math.sin(t * 3 + i)
                r.draw_sprite(self.glow, cx - 20, cy - 32, 40, 40, color=(1.0, 0.5, 0.2, pulse))
        r.draw_sprite(self.glow, sx - 32, sy - 50, 64, 64, color=(0.4, 0.6, 1.0, 0.35))
        r.sprite_blend = BlendMode.ALPHA
        self.fireflies.draw(self.camera, CANVAS, t)  # custom pipeline, additive blending
        r.camera = None  # the UI is drawn in screen coordinates

    def draw_ui(self, px: float, py: float, t: float) -> None:
        r, f = self.renderer, self.fonts
        W, H = CANVAS
        if self.state == "title":
            self.draw_title(t)
        else:
            # Crystals found, as icons from a named atlas.
            panel(r, 16, 16, 232, 64)
            r.draw_text(f.small, self.player_name, 28, 22, color=GOLD)
            for i in range(len(self.crystals)):
                icon = self.ui["crystal" if i < self.found else "empty"]
                r.draw_sprite(icon, 28 + i * 40, 44, 24, 24, filter=Filter.NEAREST)
            for flight in self.flying:  # picked crystals fly to their slot, spinning
                k = flight.t
                ease = 1 - (1 - k) ** 3
                fx, fy = flight.start
                tx, ty = 40 + flight.slot * 40, 56
                r.draw_sprite(self.crystal, fx + (tx - fx) * ease, fy + (ty - fy) * ease,
                              32 * (1 - 0.5 * ease), 48 * (1 - 0.5 * ease),
                              rotation=k * 4 * math.pi, origin=(0.5, 0.5),
                              color=(1, 1, 1, 1 - k * 0.3), filter=Filter.NEAREST)  # fmt: skip
            # The minimap (top-right), or the big map (Tab / Y).
            mw, mh = self.minimap.size
            markers = [(c.pos, (1.0, 0.6, 0.2)) for c in self.crystals if not c.taken]
            markers.append((self.world.spirit, (0.5, 0.75, 1.0)))
            if self.big_map:
                self.minimap.draw((W - mw * 2) / 2, (H - mh * 2) / 2, (px, py), markers, 2.0)
            else:
                self.minimap.draw(W - mw - 20, 20, (px, py), markers)
            # Context prompt near the spirit: the label follows the last device used.
            sx, sy = self.world.spirit
            if self.state == "play" and math.hypot(sx - px, sy - py) < 56:
                label = f"{binding_label(self.actions, 'interact')} Talk"
                lw, lh = f.small.measure(label)
                x, y = self.world_to_screen(sx, sy - 52)
                r.draw_rect(x - lw / 2 - 8, y - 4, lw + 16, lh + 8, (0, 0, 0, 0.6))
                r.draw_text(f.small, label, x - lw / 2, y, color=TEXT)
        if self.dialog is not None and self.state == "dialog":
            prompt = f"{binding_label(self.actions, 'confirm')} continue"
            self.dialog.draw(r, f, 120, H - 200, W - 240, 180, prompt, self.portrait)
        if self.state in ("pause", "options", "quit", "victory", "rebind"):
            r.draw_rect(0, 0, W, H, (0, 0, 0, 0.45))
            assert self.menu is not None
            self.menu.draw(r, f, self.ui, W / 2, 140)
            if self.state == "rebind":
                panel(r, W / 2 - 260, H / 2 + 120, 520, 60)
                r.draw_text(f.body, "Press a key for Interact (Esc cancels)", W / 2 - 260,
                            H / 2 + 136, color=GOLD, max_width=520,
                            align=pv.TextAlign.CENTER)  # fmt: skip
        for i, (text, left) in enumerate(self.toasts):
            alpha = min(1.0, left)
            tw, th = f.small.measure(text)
            y = (H - 250 if self.state == "dialog" else H - 60) - i * 34
            r.draw_rect((W - tw) / 2 - 12, y - 6, tw + 24, th + 12, (0, 0, 0, 0.7 * alpha))
            r.draw_text(f.small, text, (W - tw) / 2, y, color=(1.0, 0.92, 0.8, alpha))
        if self.debug:
            self.draw_debug()

    def draw_title(self, t: float) -> None:
        r, f = self.renderer, self.fonts
        W, H = CANVAS
        r.draw_rect(0, 0, W, H, (0.02, 0.01, 0.04, 0.55))
        r.draw_text(f.title, "Ember Crypt", 0, 150, color=GOLD, max_width=W,
                    align=pv.TextAlign.CENTER)  # fmt: skip
        r.draw_text(f.body, "a PyVkGame tutorial", 0, 236, color=DIM, max_width=W,
                    align=pv.TextAlign.CENTER)  # fmt: skip
        panel(r, W / 2 - 240, 320, 480, 120)
        r.draw_text(f.small, "Your name", W / 2 - 220, 334, color=DIM)
        caret = "|" if int(t * 2) % 2 == 0 else " "
        r.draw_text(f.body, self.player_name + caret, W / 2 - 220, 362, color=TEXT)
        r.draw_text(f.small, "Type a name · Ctrl+V pastes · Enter or click to start",
                    W / 2 - 220, 404, color=DIM)  # fmt: skip
        r.draw_text(f.small, "Drop a PNG on the window to change the spirit's portrait.  "
                    "F3: debug overlay · F11: fullscreen", 0, H - 48, color=DIM, max_width=W,
                    align=pv.TextAlign.CENTER)  # fmt: skip

    def draw_debug(self) -> None:
        r, w = self.renderer, self.window
        stats = r.frame_stats
        lines = [
            f"{self.fps:5.0f} FPS   frame {self.frame_time * 1000:5.2f} ms   state {self.state}",
            f"sprites {stats['sprites']}  draw calls {stats['draw_calls']}  passes "
            f"{stats['passes']}  dispatches {stats['dispatches']}",
            f"GPU {r.device.name}   present {r.present_mode} ×{r.swapchain_image_count}"
            f"   vsync {r.vsync}",
            f"textures {r.texture_count}/{r.max_textures}  buffers {r.buffer_count}  pipelines "
            f"{r.pipeline_count}  pending deletions {r.pending_deletions}",
            f"shader cache hits {r.shader_cache_hits}  compilations {r.shader_compilations}"
            f"   hot reload {r.hot_reload}",
            f"window {w.size}  framebuffer {w.framebuffer_size}  DPI {w.content_scale}",
            f"viewport {r.viewport}  scale {r.scale_mode.name}  zoom {self.camera.zoom:.2f}",
            f"ray queries {self.lighting.ray_queries}  validation errors {r.validation_errors}"
            f"  warnings {r.validation_warnings}",
            f"input: last device {self.actions.last_device}  gamepads "
            f"{[p.name for p in w.gamepads]}",
        ]
        if r.streamline_active:
            report = r.latency_report()
            dlss = r.dlss_quality.name if r.dlss_quality else (r.dlss_status or "off")
            latency = f"{report['total_ms']:.1f} ms" if report["available"] else "n/a"
            lines.append(f"Streamline: DLSS {dlss}  Reflex {r.reflex_mode.name} {latency}")
        height = 12 + len(lines) * 20
        r.draw_rect(16, 96, 640, height, (0, 0, 0, 0.7))
        for i, line in enumerate(lines):
            r.draw_text(self.fonts.small, line, 26, 102 + i * 20, color="#9cf09c")


# ---- screenshots: the same game driven by a hand-written loop --------------------------
def write_png(path: str, rgba: np.ndarray) -> None:
    """Minimal PNG writer (no Pillow needed)."""
    height, width, _ = rgba.shape
    raw = b"".join(b"\x00" + rgba[y].tobytes() for y in range(height))

    def chunk(kind: bytes, data: bytes) -> bytes:
        crc = struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
        return struct.pack(">I", len(data)) + kind + data + crc

    header = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    Path(path).write_bytes(b"\x89PNG\r\n\x1a\n" + png)


def capture(game: EmberCrypt, frames: int, path: str) -> None:
    """Run ``frames`` frames with a fixed 1/60 s step and save the last one.

    App.run() never asks end_frame() for a capture, so this drives the same objects by
    hand: the low-level loop that App wraps.
    """
    r, dt = game.renderer, 1 / 60
    try:
        for i in range(frames):
            game.window.poll_events()
            for event in game.window.events:
                game.on_event(event)
            game.actions.update(dt)
            game.update(dt)
            game.actions.end_step()
            game.time += dt
            game.frame_time = dt
            if r.begin_frame():
                game.render(1.0)
                pixels = r.end_frame(capture=i == frames - 1)
                game.frame += 1
                if pixels is not None:
                    write_png(path, pixels)
                    print(f"saved {path} ({pixels.shape[1]}×{pixels.shape[0]})")
    finally:
        game.shutdown()
        r.close()


def main() -> None:
    parser = argparse.ArgumentParser(description="Ember Crypt, the PyVkGame tutorial game")
    parser.add_argument("--window", help="window size, e.g. 1920x1080")
    parser.add_argument("--font")
    parser.add_argument("--frames", type=int)
    parser.add_argument("--screenshot")
    parser.add_argument("--autoplay", action="store_true")
    parser.add_argument("--no-ray-queries", action="store_true")
    parser.add_argument("--no-hot-reload", action="store_true")
    parser.add_argument("--fresh", action="store_true")
    parser.add_argument("--dlss", action="store_true")
    parser.add_argument("--reflex", choices=["off", "low_latency", "boost"])
    parser.add_argument("--validation", action="store_true")
    args = parser.parse_args()

    options: dict[str, object] = {}
    if args.window:
        width, height = (int(v) for v in args.window.lower().split("x"))
        options["size"] = (width, height)
    if args.dlss or args.reflex:
        options["streamline"] = True  # falls back to plain Vulkan when unavailable
        options["reflex_mode"] = pv.ReflexMode[(args.reflex or "off").upper()]
    if args.dlss:
        options["scale_mode"] = pv.ScaleMode.DLSS
        options.setdefault("size", (1920, 1080))
    if args.validation:
        options["validation"] = True
    if args.screenshot or args.frames:
        options["vsync"] = False

    started = time.perf_counter()
    game = EmberCrypt(args, **options)
    print(f"  ready in {time.perf_counter() - started:.2f} s")
    if args.screenshot:
        capture(game, args.frames or 240, args.screenshot)
    else:
        game.run(frames=args.frames)


if __name__ == "__main__":
    main()
