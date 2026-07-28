

import glfw
import time
from pyvkgame import (
    Clock, Color, Display, DisplayConfig, EventQueue, EventType, Rect, SRCALPHA, Surface, FULLSCREEN, SCALED,
    UpscalingConfig, UpscalerQuality, Upscaler
)
from pyvkgame.assets.manager import AssetManager
from pyvkgame.audio.engine import AudioEngine



WIDTH, HEIGHT = 960, 540
SQUARE_SIZE = 50
SPEED = 300  # pixels per second

# Configuration de l'upscaling
upscaling_cfg = UpscalingConfig(
    upscaler=Upscaler.DLSS,
    quality=UpscalerQuality.DLAA
)


def _dlss_runtime_ok(info: dict[str, object]) -> bool:
    backend_name = str(info.get("backend_name", ""))
    runtime_backend = str(info.get("backend", ""))
    raw_result = info.get("last_set_vulkan_info_result", -999)
    last_result = raw_result if isinstance(raw_result, int) else -1
    return (
        bool(info.get("available", False))
        and bool(info.get("supports_dlss", False))
        and runtime_backend == "streamline_sdk"
        and backend_name.startswith("dlss_streamline")
        and last_result in (0, -999)
    )


def _as_int(value: object, default: int) -> int:
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, int):
        return value
    if isinstance(value, str):
        try:
            return int(value)
        except ValueError:
            return default
    return default


game_display = Display(DisplayConfig(
    title="PyVkGame - Carré",
    width=WIDTH,
    height=HEIGHT,
    backend="vulkan",
    flags=FULLSCREEN | SCALED,
    upscaling=upscaling_cfg
))

# Si le runtime Streamline/DLSS n'est pas disponible (DLL non signée, module absent, etc.),
# on bascule explicitement sur OFF pour éviter un rendu noir.
runtime_info = game_display.upscaler_runtime_info
requested_upscaler = Upscaler.DLSS
if not _dlss_runtime_ok(runtime_info):
    requested_upscaler = Upscaler.OFF
    game_display.set_upscaling(UpscalingConfig(upscaler=Upscaler.OFF))
    print("[PyVkGame] DLSS indisponible, fallback Upscaler.OFF", runtime_info)
else:
    print("[PyVkGame] DLSS actif", runtime_info)

clock = Clock()
events = EventQueue(window=game_display.window)

# Création du carré
square = Surface(SQUARE_SIZE, SQUARE_SIZE, SRCALPHA)
square.fill(Color(220, 80, 80))

# Position initiale
x = WIDTH // 2 - SQUARE_SIZE // 2
y = HEIGHT // 2 - SQUARE_SIZE // 2

# FPS lissé sur 1 seconde
fps_accum = 0.0
fps_count = 0
fps = 0.0
last_fps_time = time.time()


# AssetManager et chargement unique de la police
audio_engine = AudioEngine()
manager = AssetManager(audio_engine, base_dir="assets")



# Chargement de la police via AssetManager (objet Font freetype)
font_path = "assets/Pixel Game.otf"
font_size = 20
debug_font = manager.font(font_path, font_size)


# Variables pour la souris (état courant)
mouse_x, mouse_y = 0, 0
mouse_buttons = set()  # "G", "D", "M"

# Variables pour l'état des touches directionnelles
key_state = {
    glfw.KEY_LEFT: False,
    glfw.KEY_RIGHT: False,
    glfw.KEY_UP: False,
    glfw.KEY_DOWN: False,
}

# Cache surface de texte debug
_last_debug_text = None
_debug_text_surf = None

running = True
dlss_fail_streak = 0
pending_upscaler: Upscaler | None = None
last_toggle_ts = 0.0
toggle_cooldown_s = 0.25
dlss_activation_watchdog = 0
dlss_rearm_state = 0
dlss_rearm_attempts = 0
while running and not game_display.should_close():
    dt = clock.tick()
    if dt > 0:
        fps_accum += 1.0 / dt
        fps_count += 1
    now = time.time()
    if now - last_fps_time >= 1.0 and fps_count > 0:
        fps = fps_accum / fps_count
        fps_accum = 0.0
        fps_count = 0
        last_fps_time = now

    # Gestion des events (EventQueue)
    for event in events.pump():
        if event.type == EventType.WINDOW_CLOSE:
            running = False
        elif event.type == EventType.KEY_DOWN:
            if event.key == glfw.KEY_ESCAPE:
                running = False
            if event.key == glfw.KEY_F1:
                now_ts = time.perf_counter()
                if now_ts - last_toggle_ts < toggle_cooldown_s:
                    continue
                last_toggle_ts = now_ts
                pending_upscaler = Upscaler.DLSS if requested_upscaler == Upscaler.OFF else Upscaler.OFF
            if event.key in key_state:
                key_state[event.key] = True
        elif event.type == EventType.KEY_UP:
            if event.key in key_state:
                key_state[event.key] = False
        elif event.type == EventType.MOUSE_MOVE:
            mouse_x, mouse_y = event.x, event.y
        elif event.type == EventType.MOUSE_BUTTON_DOWN:
            if event.button == glfw.MOUSE_BUTTON_LEFT:
                mouse_buttons.add("G")
            elif event.button == glfw.MOUSE_BUTTON_RIGHT:
                mouse_buttons.add("D")
            elif event.button == glfw.MOUSE_BUTTON_MIDDLE:
                mouse_buttons.add("M")
        elif event.type == EventType.MOUSE_BUTTON_UP:
            if event.button == glfw.MOUSE_BUTTON_LEFT:
                mouse_buttons.discard("G")
            elif event.button == glfw.MOUSE_BUTTON_RIGHT:
                mouse_buttons.discard("D")
            elif event.button == glfw.MOUSE_BUTTON_MIDDLE:
                mouse_buttons.discard("M")

    if pending_upscaler is not None:
        if pending_upscaler == Upscaler.DLSS:
            requested_upscaler = Upscaler.DLSS
            game_display.set_upscaling(
                UpscalingConfig(upscaler=Upscaler.DLSS, quality=UpscalerQuality.DLAA)
            )
            print("[PyVkGame] F1 -> DLSS (activation demandee)")
            dlss_activation_watchdog = 0
            dlss_rearm_state = 0
            dlss_rearm_attempts = 0
        else:
            requested_upscaler = Upscaler.OFF
            game_display.set_upscaling(UpscalingConfig(upscaler=Upscaler.OFF))
            print("[PyVkGame] F1 -> Upscaler.OFF")
            dlss_activation_watchdog = 0
            dlss_rearm_state = 0
            dlss_rearm_attempts = 0
        pending_upscaler = None


    # Contrôles clavier (état courant via EventQueue)
    if key_state[glfw.KEY_LEFT]:
        x -= SPEED * dt
    if key_state[glfw.KEY_RIGHT]:
        x += SPEED * dt
    if key_state[glfw.KEY_UP]:
        y -= SPEED * dt
    if key_state[glfw.KEY_DOWN]:
        y += SPEED * dt
    x = max(0, min(WIDTH - SQUARE_SIZE, x))
    y = max(0, min(HEIGHT - SQUARE_SIZE, y))

    # Affichage debug avec position et boutons souris (logique)
    mouse_buttons_str = ", ".join(sorted(mouse_buttons)) if mouse_buttons else "aucun"

    # Debug résolution physique, logique, souris
    win_width, win_height = game_display.window.framebuffer_size()
    logical_width, logical_height = game_display.window.logical_render_size()
    backend_info = game_display.upscaler_runtime_info
    upscaler_name = str(backend_info.get("backend_name", "none"))
    is_available = bool(backend_info.get("available", False))
    vk_info_ok = _dlss_runtime_ok(backend_info)
    eval_calls = _as_int(backend_info.get("evaluate_calls", 0), 0)
    eval_success = _as_int(backend_info.get("evaluate_success", 0), 0)
    last_eval_result = _as_int(backend_info.get("last_evaluate_result", -1), -1)
    last_error = str(backend_info.get("last_error", ""))

    if requested_upscaler == Upscaler.DLSS:
        if eval_calls == 0:
            dlss_activation_watchdog += 1
            if dlss_activation_watchdog >= 45 and dlss_rearm_state == 0 and dlss_rearm_attempts < 1:
                requested_upscaler = Upscaler.OFF
                game_display.set_upscaling(UpscalingConfig(upscaler=Upscaler.OFF))
                dlss_rearm_state = 1
                dlss_rearm_attempts += 1
                print("[PyVkGame] DLSS bloque (calls=0), relance OFF->DLSS...")
            elif dlss_rearm_state == 1:
                requested_upscaler = Upscaler.DLSS
                game_display.set_upscaling(
                    UpscalingConfig(upscaler=Upscaler.DLSS, quality=UpscalerQuality.DLAA)
                )
                dlss_rearm_state = 0
                dlss_activation_watchdog = 0
                print("[PyVkGame] Relance DLSS envoyee")
            elif dlss_activation_watchdog >= 180:
                requested_upscaler = Upscaler.OFF
                game_display.set_upscaling(UpscalingConfig(upscaler=Upscaler.OFF))
                print("[PyVkGame] DLSS bloque (calls=0 persistant), fallback OFF")
                dlss_activation_watchdog = 0
                dlss_rearm_state = 0
        else:
            dlss_activation_watchdog = 0
            dlss_rearm_state = 0

        if eval_calls > 0 and last_eval_result != 0 and eval_success == 0:
            dlss_fail_streak += 1
        else:
            dlss_fail_streak = 0

        # Emergency fallback: avoid persistent black screen if DLSS cannot evaluate.
        if dlss_fail_streak >= 2:
            requested_upscaler = Upscaler.OFF
            game_display.set_upscaling(UpscalingConfig(upscaler=Upscaler.OFF))
            print("[PyVkGame] Auto-fallback OFF (DLSS eval en echec)", backend_info)
            dlss_fail_streak = 0
    debug_text = (
        f"FPS: {fps:.1f} | Win: {win_width}x{win_height} | Logic: {logical_width}x{logical_height}"
        f" | Upscaler: req={requested_upscaler.value} backend={upscaler_name}"
        f" ({'ok' if is_available and vk_info_ok else 'off'})"
    )
    dlss_text = (
        f"DLSS: calls={eval_calls} ok={eval_success} last={last_eval_result}"
        + (f" err={last_error}" if last_error else "")
    )
    mouse_text = (
        f"Souris: ({mouse_x:.0f}, {mouse_y:.0f}) | Boutons: {mouse_buttons_str}"
        " | Toggle: F1"
    )
    full_text = debug_text + "\n" + dlss_text + "\n" + mouse_text
    if full_text != _last_debug_text:
        _last_debug_text = full_text
        _debug_text_surf = debug_font.render(
            full_text,
            color=Color(255, 255, 255),
            background=Color(0, 0, 0, 128),
            padding=4
        )

    game_display.begin_frame()
    game_display.clear(Color(30, 30, 40))
    game_display.blit(square, (int(x), int(y)))
    if _debug_text_surf is not None:
        game_display.blit(
            _debug_text_surf,
            Rect(x=8, y=8, width=_debug_text_surf.width, height=_debug_text_surf.height),
        )

    game_display.end_frame()



game_display.close()
