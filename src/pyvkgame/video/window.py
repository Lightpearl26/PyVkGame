from __future__ import annotations

from dataclasses import dataclass
from time import perf_counter, sleep

from .flags import WindowFlags

try:
    import glfw
except (ImportError, OSError) as exc:  # pragma: no cover
    glfw = None
    _glfw_import_error = exc
else:
    _glfw_import_error = None


@dataclass(slots=True)
class WindowConfig:
    title: str = "PyVkGame"
    width: int = 960
    height: int = 540
    backend: str = "vulkan"
    flags: WindowFlags = WindowFlags.RESIZABLE | WindowFlags.VSYNC
    resizable: bool = True
    visible: bool = True


class Window:
    def __init__(self, config: WindowConfig, upscaling_config=None) -> None:
        if glfw is None:
            raise RuntimeError(
                "glfw is required to create a window. Install dependencies first."
            ) from _glfw_import_error

        if not glfw.init():
            raise RuntimeError("Unable to initialize GLFW")

        if config.backend != "vulkan":
            raise ValueError("Only backend='vulkan' is supported")
        glfw.window_hint(glfw.CLIENT_API, glfw.NO_API)

        flags = config.flags
        if config.resizable:
            flags |= WindowFlags.RESIZABLE
        if not config.visible:
            flags |= WindowFlags.HIDDEN

        glfw.window_hint(
            glfw.RESIZABLE,
            glfw.TRUE if (flags & WindowFlags.RESIZABLE) else glfw.FALSE,
        )
        glfw.window_hint(
            glfw.VISIBLE,
            glfw.FALSE if (flags & WindowFlags.HIDDEN) else glfw.TRUE,
        )
        fullscreen_letterbox = bool((flags & WindowFlags.FULLSCREEN) and not (flags & WindowFlags.SCALED))
        borderless_scaled_fullscreen = bool((flags & WindowFlags.FULLSCREEN) and (flags & WindowFlags.SCALED))
        glfw.window_hint(
            glfw.DECORATED,
            glfw.FALSE if ((flags & WindowFlags.NOFRAME) or fullscreen_letterbox or borderless_scaled_fullscreen) else glfw.TRUE,
        )
        if flags & WindowFlags.MSAA4X:
            glfw.window_hint(glfw.SAMPLES, 4)

        scale_to_monitor_hint = getattr(glfw, "SCALE_TO_MONITOR", None)
        if scale_to_monitor_hint is not None:
            glfw.window_hint(
                scale_to_monitor_hint,
                glfw.TRUE if (flags & WindowFlags.SCALED) else glfw.FALSE,
            )


        monitor = None
        primary_monitor = glfw.get_primary_monitor() if (flags & WindowFlags.FULLSCREEN) else None
        # FULLSCREEN+SCALED: borderless windowed fullscreen for better Vulkan stability.
        # FULLSCREEN without SCALED keeps exclusive monitor mode.
        if primary_monitor is not None and (flags & WindowFlags.FULLSCREEN) and not borderless_scaled_fullscreen:
            mode = glfw.get_video_mode(primary_monitor)
            # Force mode plein écran natif (mode switch) :
            if mode is None:
                glfw.terminate()
                raise RuntimeError("Unable to query monitor video mode")
            width = mode.size.width
            height = mode.size.height
            monitor = primary_monitor
        elif primary_monitor is not None and borderless_scaled_fullscreen:
            mode = glfw.get_video_mode(primary_monitor)
            if mode is None:
                glfw.terminate()
                raise RuntimeError("Unable to query monitor video mode")
            width = mode.size.width
            height = mode.size.height
            monitor = None
        else:
            width = config.width
            height = config.height

        # La résolution logique de rendu (surface interne) est toujours celle du DisplayConfig (width/height)
        logical_width = config.width
        logical_height = config.height

        # Si SCALED est activé et une config d'upscaling est fournie, on peut appliquer un facteur d'upscaling supplémentaire si besoin
        if (flags & WindowFlags.SCALED) and upscaling_config is not None:
            scale = upscaling_config.resolved_scale() if hasattr(upscaling_config, 'resolved_scale') else 1.0
            logical_width = max(1, int(logical_width * scale))
            logical_height = max(1, int(logical_height * scale))

        if fullscreen_letterbox and primary_monitor is not None:
            mode = glfw.get_video_mode(primary_monitor)
            if mode is None:
                glfw.terminate()
                raise RuntimeError("Unable to query monitor video mode")
            width = mode.size.width
            height = mode.size.height

        # Ici, monitor != None => mode plein écran natif (mode switch)
        self._window = glfw.create_window(
            width,
            height,
            config.title,
            monitor,
            None,
        )
        if self._window is None:
            glfw.terminate()
            raise RuntimeError("Unable to create GLFW window")

        self.backend = config.backend
        self.flags = flags
        self._logical_width = logical_width
        self._logical_height = logical_height
        self._fullscreen_letterbox = fullscreen_letterbox

        if (fullscreen_letterbox or borderless_scaled_fullscreen) and primary_monitor is not None:
            video_mode = glfw.get_video_mode(primary_monitor)
            if video_mode is not None:
                monitor_x, monitor_y = glfw.get_monitor_pos(primary_monitor)
                if borderless_scaled_fullscreen:
                    pos_x = monitor_x
                    pos_y = monitor_y
                else:
                    pos_x = monitor_x + max(0, (video_mode.size.width - width) // 2)
                    pos_y = monitor_y + max(0, (video_mode.size.height - height) // 2)
                glfw.set_window_pos(self._window, pos_x, pos_y)

        self._last_limit_timestamp = perf_counter()

    @property
    def handle(self):
        return self._window

    def should_close(self) -> bool:
        return glfw.window_should_close(self._window)

    def poll_events(self) -> None:
        glfw.poll_events()

    def framebuffer_size(self) -> tuple[int, int]:
        width, height = glfw.get_framebuffer_size(self._window)
        return width, height

    @property
    def is_fullscreen_letterbox(self) -> bool:
        return self._fullscreen_letterbox

    def logical_render_size(self) -> tuple[int, int]:
        width = self._logical_width
        height = self._logical_height
        if width <= 0 or height <= 0:
            return self.framebuffer_size()
        return width, height

    def content_viewport(self) -> tuple[int, int, int, int]:
        framebuffer_width, framebuffer_height = self.framebuffer_size()
        if not self._fullscreen_letterbox:
            return 0, 0, framebuffer_width, framebuffer_height

        logical_width, logical_height = self.logical_render_size()
        viewport_width = min(logical_width, framebuffer_width)
        viewport_height = min(logical_height, framebuffer_height)
        viewport_x = max(0, (framebuffer_width - viewport_width) // 2)
        viewport_y = max(0, (framebuffer_height - viewport_height) // 2)
        return viewport_x, viewport_y, viewport_width, viewport_height

    def close(self) -> None:
        if self._window is not None:
            glfw.destroy_window(self._window)
            self._window = None
        glfw.terminate()

    def limit_fps(self, target_fps: int) -> None:
        frame_time = 1.0 / float(target_fps)
        now = perf_counter()
        elapsed = now - self._last_limit_timestamp

        if elapsed < frame_time:
            sleep(frame_time - elapsed)

        self._last_limit_timestamp = perf_counter()
