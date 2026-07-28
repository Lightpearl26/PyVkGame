from __future__ import annotations

import ctypes
import os
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import Any, TYPE_CHECKING


import numpy as np
from PIL import Image

from .upscaler_backend import (
    UpscalingFrameInfo,
    UpscalerBackend,
    make_auto_upscaler_backend,
)
from .flags import WindowFlags
from .rect import Rect, RectLike, normalize_rect
from .upscaling import Upscaler, UpscalerQuality, UpscalingConfig, temporal_jitter

try:
    import glfw
except (ImportError, OSError) as exc:  # pragma: no cover
    glfw = None
    _glfw_import_error = exc
else:
    _glfw_import_error = None

try:
    import vulkan as vk
except (ImportError, OSError) as exc:  # pragma: no cover
    vk = None
    _vk_import_error = exc
else:
    _vk_import_error = None

try:
    import pyshader
except (ImportError, OSError):  # pragma: no cover
    pyshader = None


_VK_ERROR_OUT_OF_DATE_KHR = getattr(vk, "VK_ERROR_OUT_OF_DATE_KHR", -1000001004) if vk is not None else -1000001004
_VK_SUBOPTIMAL_KHR = getattr(vk, "VK_SUBOPTIMAL_KHR", 1000001003) if vk is not None else 1000001003
_VK_ERROR_SURFACE_LOST_KHR = getattr(vk, "VK_ERROR_SURFACE_LOST_KHR", -1000000000) if vk is not None else -1000000000
_VK_OUT_OF_DATE_EXC = None if vk is None else vk.exception_codes.get(_VK_ERROR_OUT_OF_DATE_KHR)
_VK_SUBOPTIMAL_EXC = None if vk is None else vk.exception_codes.get(_VK_SUBOPTIMAL_KHR)
_VK_SURFACE_LOST_EXC = None if vk is None else vk.exception_codes.get(_VK_ERROR_SURFACE_LOST_KHR)
_VK_RECOVERABLE_EXCEPTIONS = tuple(
    exc for exc in (_VK_OUT_OF_DATE_EXC, _VK_SUBOPTIMAL_EXC, _VK_SURFACE_LOST_EXC) if exc is not None
)

if TYPE_CHECKING:
    from pyvkgame.video.renderer import Color
    from pyvkgame.video.surface import Surface
    from pyvkgame.video.window import Window


UINT64_MAX = 0xFFFFFFFFFFFFFFFF


@dataclass(frozen=True, slots=True)
class _SwapchainFormat:
    format: int
    colorSpace: int


@dataclass(slots=True)
class _SurfaceResource:
    buffer: Any
    buffer_memory: Any
    image: Any
    image_memory: Any
    image_view: Any
    width: int
    height: int
    memory_size: int
    version: int = -1
    layout: int = vk.VK_IMAGE_LAYOUT_UNDEFINED if vk is not None else 0
    descriptor_set: Any | None = None


class VulkanBackend:
    def __init__(
        self,
        window: "Window",
        upscaling_config: UpscalingConfig | None = None,
        upscaler_backend: UpscalerBackend | None = None,
    ) -> None:
        if glfw is None:
            raise RuntimeError("glfw is required for Vulkan backend") from _glfw_import_error
        if vk is None:
            raise RuntimeError("vulkan package is required for Vulkan backend") from _vk_import_error

        self.window = window
        self._clear_color = (20, 24, 32, 255)
        self._blit_commands: list[tuple["Surface", Rect]] = []
        self._overlay_blit_commands: list[tuple["Surface", Rect]] = []
        self._surface_resources: dict[int, _SurfaceResource] = {}
        self._frame_surface = None

        self._upscaling = upscaling_config or UpscalingConfig()
        self._upscaler_backend: UpscalerBackend = upscaler_backend or make_auto_upscaler_backend(self._upscaling.upscaler)
        self._upscaler_backend.configure(self._upscaling)

        self._frame_counter = 0
        self._frame_jitter = (0.0, 0.0)
        self._frame_active = False
        self._current_image_index = 0
        self._current_frame = 0
        self._last_dlss_eval_result: int | None = None
        self._last_dlss_evaluate_calls: int | None = None
        self._last_dlss_evaluate_success: int | None = None
        self._runtime_info_cache: dict[str, Any] | None = None
        gpu_dump_flag = os.getenv("PYVKGAME_GPU_DUMP", "").strip().lower()
        self._gpu_dump_enabled = gpu_dump_flag in {"1", "true", "yes", "on"}
        try:
            self._gpu_dump_max_frames = max(1, int(os.getenv("PYVKGAME_GPU_DUMP_FRAMES", "3")))
        except ValueError:
            self._gpu_dump_max_frames = 3
        self._gpu_dump_count = 0
        self._gpu_dump_dir = Path(os.getenv("PYVKGAME_GPU_DUMP_DIR", "gpu_dumps")).resolve()
        self._gpu_dump_error: str | None = None
        if self._gpu_dump_enabled:
            try:
                self._gpu_dump_dir.mkdir(parents=True, exist_ok=True)
            except OSError as exc:
                self._gpu_dump_error = str(exc)
                self._gpu_dump_enabled = False

        self._msaa_requested = bool(getattr(self.window, "flags", WindowFlags.NONE) & WindowFlags.MSAA4X)
        self._color_sample_count = vk.VK_SAMPLE_COUNT_1_BIT
        self._internal_depth_format = vk.VK_FORMAT_UNDEFINED

        self._internal_color_image = None
        self._internal_color_image_memory = None
        self._internal_color_image_view = None
        self._internal_color_framebuffer = None
        self._internal_color_extent = None
        self._internal_color_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        self._internal_depth_image = None
        self._internal_depth_image_memory = None
        self._internal_depth_image_view = None
        self._internal_depth_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        self._internal_motion_image = None
        self._internal_motion_image_memory = None
        self._internal_motion_image_view = None
        self._internal_motion_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED
        self._internal_motion_format = vk.VK_FORMAT_R16G16_SFLOAT

        self._internal_output_image = None
        self._internal_output_image_memory = None
        self._internal_output_image_view = None
        self._internal_output_extent = None
        self._internal_output_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED
        self._internal_output_format = vk.VK_FORMAT_UNDEFINED

        self._msaa_color_image = None
        self._msaa_color_image_memory = None
        self._msaa_color_image_view = None

        self._alpha_gpu_enabled = False
        self._alpha_descriptor_set_layout = None
        self._alpha_pipeline_layout = None
        self._alpha_descriptor_pool = None
        self._alpha_sampler = None
        self._alpha_vertex_buffer = None
        self._alpha_vertex_buffer_memory = None
        self._alpha_pipeline = None
        self._alpha_vertex_spirv: bytes | None = None
        self._user_fragment_shader_spirv: dict[str, bytes] = {}
        self._user_fragment_pipelines: dict[str, Any] = {}
        self._active_fragment_shader: str | None = None
        self._alpha_patch_surfaces: list["Surface | None"] = []

        # Initialize Streamline early (before device creation) so DLSS extensions are known.
        self._streamline_vk_reqs: dict = self._get_streamline_vk_requirements()

        self.instance = self._create_instance()
        self.surface = self._create_surface()
        self._load_instance_functions()
        self.physical_device, self._graphics_family, self._present_family = self._pick_physical_device()
        self.device = self._create_device()
        self._load_device_functions()
        self.graphics_queue = vk.vkGetDeviceQueue(self.device, self._graphics_family, 0)
        self.present_queue = vk.vkGetDeviceQueue(self.device, self._present_family, 0)
        self.memory_properties = vk.vkGetPhysicalDeviceMemoryProperties(self.physical_device)

        self._color_sample_count = self._choose_color_sample_count()
        self._internal_depth_format = self._choose_internal_depth_format()

        self.swapchain_format, self.swapchain_extent = self._choose_swapchain_format_and_extent()
        self.swapchain = self._create_swapchain()
        self.swapchain_images = self._get_swapchain_images()
        self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
        self.swapchain_image_views = self._create_image_views()
        self.render_pass = self._create_render_pass()
        self._create_msaa_color_resources()
        self._create_internal_upscale_resources()
        self.framebuffers = self._create_framebuffers()
        self.command_pool = self._create_command_pool()
        self.command_buffers = self._allocate_command_buffers()

        self._max_frames_in_flight = max(1, min(2, len(self.swapchain_images)))
        self.image_available_semaphores = [self._create_semaphore() for _ in range(self._max_frames_in_flight)]
        self.render_finished_semaphores = [self._create_semaphore() for _ in range(self._max_frames_in_flight)]
        self.in_flight_fences = [self._create_fence() for _ in range(self._max_frames_in_flight)]

        self._init_alpha_pipeline_resources()

    @property
    def upscaling(self) -> UpscalingConfig:
        return self._upscaling

    @property
    def frame_jitter(self) -> tuple[float, float]:
        return self._frame_jitter

    @property
    def upscaler_backend_name(self) -> str:
        return self._upscaler_backend.name

    @property
    def upscaler_runtime_info(self) -> dict[str, Any]:
        if self._runtime_info_cache is not None:
            return self._runtime_info_cache
        info: dict[str, Any] = {
            "backend_name": self._upscaler_backend.name,
            "upscaler": self._upscaling.upscaler.value,
            "quality": self._upscaling.quality.value,
        }
        runtime_info_fn = getattr(self._upscaler_backend, "_runtime_info", None)
        if runtime_info_fn is not None:
            runtime_data = runtime_info_fn(self._collect_upscaling_vulkan_resources())  # type: ignore[operator]
            if isinstance(runtime_data, dict):
                info.update(runtime_data)
            self._runtime_info_cache = info
            return info
        info["available"] = self._upscaler_backend.is_available(self._upscaling.upscaler)
        self._runtime_info_cache = info
        return info

    def use_auto_upscaler_backend(self) -> None:
        self._upscaler_backend = make_auto_upscaler_backend(self._upscaling.upscaler)
        self._upscaler_backend.configure(self._upscaling)

    def set_upscaling(self, config: UpscalingConfig) -> None:
        previous_upscaler = self._upscaling.upscaler
        if config.upscaler != self._upscaling.upscaler:
            self._upscaler_backend = make_auto_upscaler_backend(config.upscaler)
        self._upscaling = config
        self._upscaler_backend.configure(config)

        fullscreen_scaled = bool(
            (self.window.flags & WindowFlags.FULLSCREEN)
            and (self.window.flags & WindowFlags.SCALED)
        )
        off_dlss_toggle = {previous_upscaler, config.upscaler}.issubset({Upscaler.OFF, Upscaler.DLSS})

        # In fullscreen+scaled, immediate destroy/recreate on OFF<->DLSS toggle can stall on some drivers.
        # Keep existing internal resources when possible and avoid synchronous vkDeviceWaitIdle in that path.
        if fullscreen_scaled and off_dlss_toggle:
            if config.upscaler == Upscaler.DLSS and self._internal_color_framebuffer is None:
                self._sync_internal_upscale_resources()
            return

        self._sync_internal_upscale_resources()

    def internal_render_size(self) -> tuple[int, int]:
        if self._should_use_internal_upscaling_target() and self._internal_color_extent is not None:
            return self._internal_color_extent.width, self._internal_color_extent.height
        if self._upscaling.is_enabled():
            return self._target_internal_render_size()
        return self.window.logical_render_size()

    def _target_internal_render_size(self) -> tuple[int, int]:
        logical_width, logical_height = self.window.logical_render_size()
        scale = self._upscaling.resolved_scale()
        width = max(1, int(round(logical_width * scale)))
        height = max(1, int(round(logical_height * scale)))

        if self._upscaling.upscaler == Upscaler.DLSS and self._upscaling.is_enabled():
            # DLSS SR is more stable with aligned internal dimensions.
            align = 8
            min_w = max(1, logical_width // 4)
            min_h = max(1, logical_height // 4)
            width = max(min_w, (width // align) * align)
            height = max(min_h, (height // align) * align)
            width = min(width, logical_width)
            height = min(height, logical_height)

        return width, height

    def begin_frame(self) -> None:
        self._runtime_info_cache = None
        if self._needs_swapchain_recreation():
            self._recreate_swapchain()

        if self._swapchain_extent_is_zero():
            self._frame_active = False
            return

        vk.vkWaitForFences(
            self.device,
            1,
            [self.in_flight_fences[self._current_frame]],
            vk.VK_TRUE,
            UINT64_MAX,
        )

        try:
            self._current_image_index = self._vkAcquireNextImageKHR(
                self.device,
                self.swapchain,
                UINT64_MAX,
                self.image_available_semaphores[self._current_frame],
                None,
            )
        except Exception as exc:
            if _VK_RECOVERABLE_EXCEPTIONS and isinstance(exc, _VK_RECOVERABLE_EXCEPTIONS):
                self._recreate_swapchain()
                self._frame_active = False
                return
            raise

        self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR

        vk.vkResetFences(self.device, 1, [self.in_flight_fences[self._current_frame]])

        self._frame_jitter = temporal_jitter(self._frame_counter)
        frame_info = self._build_upscaling_frame_info(self._frame_counter)
        self._upscaler_backend.begin_frame(frame_info)
        self._frame_counter += 1
        self._frame_active = True

    def end_frame(self) -> None:
        if not self._frame_active:
            self._blit_commands.clear()
            self._overlay_blit_commands.clear()
            return

        wait_semaphore = self.image_available_semaphores[self._current_frame]
        signal_semaphore = self.render_finished_semaphores[self._current_frame]
        command_buffer = self.command_buffers[self._current_image_index]
        frame_info = self._build_upscaling_frame_info(max(0, self._frame_counter - 1), command_buffer)
        native_streamline = self._uses_native_streamline()
        wait_dst_stage = (
            vk.VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
            if native_streamline
            else vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT
        )

        vk.vkResetCommandBuffer(command_buffer, 0)
        self._record_frame_command_buffer(command_buffer, frame_info, native_streamline)

        submit_info = vk.VkSubmitInfo(
            waitSemaphoreCount=1,
            pWaitSemaphores=[wait_semaphore],
            pWaitDstStageMask=[wait_dst_stage],
            commandBufferCount=1,
            pCommandBuffers=[command_buffer],
            signalSemaphoreCount=1,
            pSignalSemaphores=[signal_semaphore],
        )

        try:
            vk.vkQueueSubmit(
                self.graphics_queue,
                1,
                [submit_info],
                self.in_flight_fences[self._current_frame],
            )
        except Exception as exc:
            if _VK_RECOVERABLE_EXCEPTIONS and isinstance(exc, _VK_RECOVERABLE_EXCEPTIONS):
                self._recreate_swapchain()
                self._frame_active = False
                self._current_frame = (self._current_frame + 1) % self._max_frames_in_flight
                self._blit_commands.clear()
                self._overlay_blit_commands.clear()
                return
            raise

        present_info = vk.VkPresentInfoKHR(
            waitSemaphoreCount=1,
            pWaitSemaphores=[signal_semaphore],
            swapchainCount=1,
            pSwapchains=[self.swapchain],
            pImageIndices=[self._current_image_index],
        )
        try:
            self._vkQueuePresentKHR(self.present_queue, present_info)
        except Exception as exc:
            if _VK_RECOVERABLE_EXCEPTIONS and isinstance(exc, _VK_RECOVERABLE_EXCEPTIONS):
                self._recreate_swapchain()
                self._frame_active = False
                self._current_frame = (self._current_frame + 1) % self._max_frames_in_flight
                self._blit_commands.clear()
                self._overlay_blit_commands.clear()
                return
            raise

        should_dump_gpu = self._upscaling.upscaler == Upscaler.DLSS and self._should_use_internal_upscaling_target()
        if should_dump_gpu and self._gpu_dump_enabled and self._gpu_dump_count < self._gpu_dump_max_frames:
            try:
                swapchain_image = self.swapchain_images[self._current_image_index]
                self._capture_native_dlss_gpu_dump(frame_info.frame_index, swapchain_image)
                self._gpu_dump_count += 1
            except Exception as exc:
                self._gpu_dump_error = str(exc)
                self._gpu_dump_enabled = False

        self._current_frame = (self._current_frame + 1) % self._max_frames_in_flight
        self._frame_active = False
        self._blit_commands.clear()
        self._overlay_blit_commands.clear()
        self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR

        # Réinitialisation du pool de descriptor sets alpha à chaque frame
        if self._alpha_descriptor_pool is not None:
            try:
                vk.vkResetDescriptorPool(self.device, self._alpha_descriptor_pool, 0)
                # Invalider tous les descriptor sets associés aux surfaces pour forcer leur réallocation
                for resource in self._surface_resources.values():
                    resource.descriptor_set = None
            except Exception as e:
                print(f"[Vulkan] Erreur lors de la réinitialisation du descriptor pool: {e}")
        if not native_streamline:
            self._upscaler_backend.end_frame(frame_info)

    def _dlss_output_size(self) -> tuple[int, int]:
        """Resolution that DLSS should write to.

        In windowed mode this matches the framebuffer.  In fullscreen the
        framebuffer is the monitor resolution while the game logic is designed
        for a smaller target; using the monitor resolution as the DLSS output
        produces an out-of-range upscale ratio (e.g. 4×) which yields a black
        image.  We use the logical render resolution instead so that the DLSS
        ratio stays within supported bounds, and the presentation blit scales
        the result to fill the display.
        """
        logical_width, logical_height = self.window.logical_render_size()
        framebuffer_width, framebuffer_height = self.window.framebuffer_size()
        # Only cap to the logical size in fullscreen (framebuffer > logical).
        if framebuffer_width > logical_width or framebuffer_height > logical_height:
            return max(1, logical_width), max(1, logical_height)
        return max(1, framebuffer_width), max(1, framebuffer_height)

    def _build_upscaling_frame_info(self, frame_index: int, command_buffer: Any | None = None) -> UpscalingFrameInfo:
        internal_width, internal_height = self.internal_render_size()
        if self._upscaling.upscaler == Upscaler.DLSS and self._upscaling.is_enabled():
            output_width, output_height = self._dlss_output_size()
        else:
            output_width, output_height = self.window.framebuffer_size()
        return UpscalingFrameInfo(
            frame_index=frame_index,
            jitter_x=self._frame_jitter[0],
            jitter_y=self._frame_jitter[1],
            internal_width=internal_width,
            internal_height=internal_height,
            output_width=max(1, output_width),
            output_height=max(1, output_height),
            vulkan_resources=self._collect_upscaling_vulkan_resources(command_buffer),
        )

    def _collect_upscaling_vulkan_resources(self, command_buffer: Any | None = None) -> dict[str, Any]:
        swapchain_image = self.swapchain_images[self._current_image_index] if self.swapchain_images else None
        return {
            "device": self.device,
            "instance": self.instance,
            "physical_device": self.physical_device,
            "graphics_queue_family": self._graphics_family,
            "graphics_queue_index": 0,
            "color_image": self._internal_color_image,
            "color_image_view": self._internal_color_image_view,
            "color_layout": self._internal_color_layout,
            "color_format": self.swapchain_format.format,
            "depth_image": self._internal_depth_image,
            "depth_image_view": self._internal_depth_image_view,
            "depth_layout": self._internal_depth_layout,
            "depth_format": self._internal_depth_format,
            "motion_image": self._internal_motion_image,
            "motion_image_view": self._internal_motion_image_view,
            "motion_layout": self._internal_motion_layout,
            "motion_format": self._internal_motion_format,
            "output_image": self._internal_output_image,
            "output_image_view": self._internal_output_image_view,
            "output_layout": self._internal_output_layout,
            "output_format": self._internal_output_format if self._internal_output_format != vk.VK_FORMAT_UNDEFINED else self.swapchain_format.format,
            "swapchain_image": swapchain_image,
            "swapchain_image_view": self.swapchain_image_views[self._current_image_index] if self.swapchain_image_views else None,
            "swapchain_format": self.swapchain_format.format,
            "swapchain_layout": self._swapchain_layout,
            "command_buffer": command_buffer,
        }

    def _uses_native_streamline(self) -> bool:
        if self._upscaling.upscaler != Upscaler.DLSS:
            return False
        backend_name = self._upscaler_backend.name
        if not backend_name.startswith("dlss_streamline"):
            return False
        if backend_name in {"dlss_streamline_unavailable", "dlss_streamline_stub"}:
            return False
        runtime_info = self.upscaler_runtime_info
        if not bool(runtime_info.get("available", False)):
            return False
        # Accept an uninitialized VulkanInfo on the first frame (-999 sentinel)
        # so Streamline can initialize on the in-flight command buffer path.
        last_set_vulkan_info = runtime_info.get("last_set_vulkan_info_result", -999)
        try:
            result_code = int(last_set_vulkan_info)
        except (TypeError, ValueError):
            return False
        return result_code in (0, -999)

    def _native_dlss_eval_succeeded(self, frame_info: UpscalingFrameInfo) -> bool:
        _ = frame_info
        runtime_info = self.upscaler_runtime_info
        if not isinstance(runtime_info, dict):
            return False
        try:
            eval_result = int(runtime_info.get("last_evaluate_result", -1))
            eval_calls = int(runtime_info.get("evaluate_calls", -1))
            eval_success = int(runtime_info.get("evaluate_success", -1))
        except (TypeError, ValueError):
            return False

        had_previous = self._last_dlss_evaluate_calls is not None
        calls_advanced = (not had_previous and eval_calls > 0) or (
            had_previous and eval_calls > (self._last_dlss_evaluate_calls or 0)
        )
        success_advanced = (not had_previous and eval_success > 0) or (
            had_previous and eval_success > (self._last_dlss_evaluate_success or 0)
        )

        self._last_dlss_evaluate_calls = eval_calls
        self._last_dlss_evaluate_success = eval_success
        self._last_dlss_eval_result = eval_result
        return eval_result == 0 and (calls_advanced or success_advanced)

    def clear(self, color: "Color") -> None:
        self._clear_color = (color.r, color.g, color.b, color.a)

    def blit(self, surface: "Surface", rect: RectLike) -> None:
        rect_obj = normalize_rect(rect, surface.size)
        self._blit_commands.append((surface, rect_obj))

    def blit_overlay(self, surface: "Surface", rect: RectLike) -> None:
        rect_obj = normalize_rect(rect, surface.size)
        self._overlay_blit_commands.append((surface, rect_obj))

    def queued_blits(self) -> tuple[tuple["Surface", Rect], ...]:
        return tuple(self._blit_commands)

    def register_fragment_shader_from_spirv(self, name: str, fragment_spirv: bytes) -> None:
        shader_name = name.strip()
        if not shader_name:
            raise ValueError("Shader name cannot be empty")
        if not fragment_spirv:
            raise ValueError("Fragment shader SPIR-V cannot be empty")
        if self._alpha_pipeline_layout is None or self._alpha_vertex_spirv is None:
            raise RuntimeError("Vulkan shader pipeline resources are not available")

        existing_pipeline = self._user_fragment_pipelines.pop(shader_name, None)
        if existing_pipeline is not None:
            vk.vkDestroyPipeline(self.device, existing_pipeline, None)

        pipeline = self._create_alpha_graphics_pipeline_from_spirv(self._alpha_vertex_spirv, fragment_spirv)
        self._user_fragment_shader_spirv[shader_name] = fragment_spirv
        self._user_fragment_pipelines[shader_name] = pipeline

    def register_fragment_shader_from_pyshader(self, name: str, fragment_bytecode: list[tuple[Any, ...]]) -> None:
        if pyshader is None:
            raise RuntimeError("pyshader is required to compile custom shader bytecode")

        try:
            fragment_spirv = pyshader.ShaderModule(
                None,
                fragment_bytecode,
                f"fragment-{name}",
            ).to_spirv()
        except Exception as exc:
            raise RuntimeError(f"Failed to compile shader '{name}': {exc}") from exc

        self.register_fragment_shader_from_spirv(name, fragment_spirv)

    def use_fragment_shader(self, name: str | None) -> None:
        if name is None:
            self._active_fragment_shader = None
            return

        shader_name = name.strip()
        if shader_name not in self._user_fragment_shader_spirv:
            raise ValueError(f"Unknown shader: {shader_name}")
        self._active_fragment_shader = shader_name

    @property
    def active_fragment_shader(self) -> str | None:
        return self._active_fragment_shader

    def _init_alpha_pipeline_resources(self) -> None:
        if pyshader is None:
            self._alpha_gpu_enabled = False
            return

        try:
            self._alpha_vertex_spirv, alpha_fragment_spirv = self._build_alpha_shader_spirv()
            self._alpha_descriptor_set_layout = self._create_alpha_descriptor_set_layout()
            self._alpha_pipeline_layout = self._create_alpha_pipeline_layout()
            self._alpha_descriptor_pool = self._create_alpha_descriptor_pool()
            self._alpha_sampler = self._create_alpha_sampler()
            self._alpha_vertex_buffer, self._alpha_vertex_buffer_memory = self._create_alpha_vertex_buffer()
            self._alpha_pipeline = self._create_alpha_graphics_pipeline_from_spirv(
                self._alpha_vertex_spirv,
                alpha_fragment_spirv,
            )
            self._alpha_gpu_enabled = self._alpha_pipeline is not None
        except RuntimeError:
            self._alpha_gpu_enabled = False

    def _recreate_alpha_graphics_pipeline(self) -> None:
        if self._alpha_pipeline is not None:
            vk.vkDestroyPipeline(self.device, self._alpha_pipeline, None)
            self._alpha_pipeline = None

        if not self._alpha_gpu_enabled and pyshader is None:
            return
        if self._alpha_pipeline_layout is None or self.render_pass is None:
            return
        if self._alpha_vertex_spirv is None:
            return

        _, frag_spv = self._build_alpha_shader_spirv()
        self._alpha_pipeline = self._create_alpha_graphics_pipeline_from_spirv(self._alpha_vertex_spirv, frag_spv)
        self._alpha_gpu_enabled = True
        self._recreate_user_fragment_pipelines()

    def _build_alpha_shader_spirv(self) -> tuple[bytes, bytes]:
        vert_bc = [
            ("co_entrypoint", "main", "vertex", {}),
            ("co_resource", "in_pos", "input", 0, "vec2"),
            ("co_resource", "in_uv", "input", 1, "vec2"),
            ("co_resource", "out_uv", "output", 0, "vec2"),
            ("co_resource", "gl_Position", "output", "Position", "vec4"),
            ("co_load_name", "in_uv"),
            ("co_store_name", "out_uv"),
            ("co_load_name", "in_pos"),
            ("co_load_constant", 0.0),
            ("co_load_constant", 1.0),
            ("co_call", "vec4", 3),
            ("co_store_name", "gl_Position"),
            ("co_func_end",),
        ]
        frag_bc = [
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
        vertex_spv = pyshader.ShaderModule(None, vert_bc, "alpha-vertex").to_spirv()
        fragment_spv = pyshader.ShaderModule(None, frag_bc, "alpha-fragment").to_spirv()
        return vertex_spv, fragment_spv

    def _create_shader_module(self, spirv: bytes) -> Any:
        return vk.vkCreateShaderModule(
            self.device,
            vk.VkShaderModuleCreateInfo(codeSize=len(spirv), pCode=spirv),
            None,
        )

    def _create_alpha_graphics_pipeline_from_spirv(self, vertex_spirv: bytes, fragment_spirv: bytes) -> Any:
        vert_module = self._create_shader_module(vertex_spirv)
        frag_module = self._create_shader_module(fragment_spirv)
        try:
            return self._create_alpha_graphics_pipeline(vert_module, frag_module)
        finally:
            vk.vkDestroyShaderModule(self.device, vert_module, None)
            vk.vkDestroyShaderModule(self.device, frag_module, None)

    def _recreate_user_fragment_pipelines(self) -> None:
        for pipeline in self._user_fragment_pipelines.values():
            vk.vkDestroyPipeline(self.device, pipeline, None)
        self._user_fragment_pipelines.clear()

        if self._alpha_pipeline_layout is None or self._alpha_vertex_spirv is None:
            return

        for shader_name, fragment_spirv in self._user_fragment_shader_spirv.items():
            self._user_fragment_pipelines[shader_name] = self._create_alpha_graphics_pipeline_from_spirv(
                self._alpha_vertex_spirv,
                fragment_spirv,
            )

    def _create_alpha_descriptor_set_layout(self) -> Any:
        bindings = [
            vk.VkDescriptorSetLayoutBinding(
                binding=0,
                descriptorType=vk.VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                descriptorCount=1,
                stageFlags=vk.VK_SHADER_STAGE_FRAGMENT_BIT,
            ),
            vk.VkDescriptorSetLayoutBinding(
                binding=1,
                descriptorType=vk.VK_DESCRIPTOR_TYPE_SAMPLER,
                descriptorCount=1,
                stageFlags=vk.VK_SHADER_STAGE_FRAGMENT_BIT,
            ),
        ]
        return vk.vkCreateDescriptorSetLayout(
            self.device,
            vk.VkDescriptorSetLayoutCreateInfo(bindingCount=len(bindings), pBindings=bindings),
            None,
        )

    def _create_alpha_pipeline_layout(self) -> Any:
        return vk.vkCreatePipelineLayout(
            self.device,
            vk.VkPipelineLayoutCreateInfo(setLayoutCount=1, pSetLayouts=[self._alpha_descriptor_set_layout]),
            None,
        )

    def _create_alpha_descriptor_pool(self) -> Any:
        pool_sizes = [
            vk.VkDescriptorPoolSize(type=vk.VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, descriptorCount=1024),
            vk.VkDescriptorPoolSize(type=vk.VK_DESCRIPTOR_TYPE_SAMPLER, descriptorCount=1024),
        ]
        return vk.vkCreateDescriptorPool(
            self.device,
            vk.VkDescriptorPoolCreateInfo(maxSets=1024, poolSizeCount=len(pool_sizes), pPoolSizes=pool_sizes),
            None,
        )

    def _create_alpha_sampler(self) -> Any:
        return vk.vkCreateSampler(
            self.device,
            vk.VkSamplerCreateInfo(
                magFilter=vk.VK_FILTER_LINEAR,
                minFilter=vk.VK_FILTER_LINEAR,
                mipmapMode=vk.VK_SAMPLER_MIPMAP_MODE_LINEAR,
                addressModeU=vk.VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                addressModeV=vk.VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                addressModeW=vk.VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                maxAnisotropy=1.0,
                borderColor=vk.VK_BORDER_COLOR_INT_OPAQUE_BLACK,
                unnormalizedCoordinates=vk.VK_FALSE,
            ),
            None,
        )

    def _create_alpha_vertex_buffer(self) -> tuple[Any, Any]:
        # Two triangles, each vertex is (x, y, u, v).
        vertices = (
            -1.0,
            -1.0,
            0.0,
            0.0,
            1.0,
            -1.0,
            1.0,
            0.0,
            1.0,
            1.0,
            1.0,
            1.0,
            -1.0,
            -1.0,
            0.0,
            0.0,
            1.0,
            1.0,
            1.0,
            1.0,
            -1.0,
            1.0,
            0.0,
            1.0,
        )
        data = struct.pack("24f", *vertices)
        buffer = vk.vkCreateBuffer(
            self.device,
            vk.VkBufferCreateInfo(
                size=len(data),
                usage=vk.VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
            ),
            None,
        )
        requirements = vk.vkGetBufferMemoryRequirements(self.device, buffer)
        memory = self._allocate_memory(
            requirements,
            vk.VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | vk.VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        )
        vk.vkBindBufferMemory(self.device, buffer, memory, 0)
        mapped = vk.vkMapMemory(self.device, memory, 0, len(data), 0)
        mapped[: len(data)] = data
        vk.vkUnmapMemory(self.device, memory)
        return buffer, memory

    def _create_alpha_graphics_pipeline(self, vert_module: Any, frag_module: Any) -> Any:
        stages = [
            vk.VkPipelineShaderStageCreateInfo(
                stage=vk.VK_SHADER_STAGE_VERTEX_BIT,
                module=vert_module,
                pName="main",
            ),
            vk.VkPipelineShaderStageCreateInfo(
                stage=vk.VK_SHADER_STAGE_FRAGMENT_BIT,
                module=frag_module,
                pName="main",
            ),
        ]
        vertex_binding = vk.VkVertexInputBindingDescription(binding=0, stride=16, inputRate=vk.VK_VERTEX_INPUT_RATE_VERTEX)
        vertex_attributes = [
            vk.VkVertexInputAttributeDescription(binding=0, location=0, format=vk.VK_FORMAT_R32G32_SFLOAT, offset=0),
            vk.VkVertexInputAttributeDescription(binding=0, location=1, format=vk.VK_FORMAT_R32G32_SFLOAT, offset=8),
        ]
        vertex_input = vk.VkPipelineVertexInputStateCreateInfo(
            vertexBindingDescriptionCount=1,
            pVertexBindingDescriptions=[vertex_binding],
            vertexAttributeDescriptionCount=len(vertex_attributes),
            pVertexAttributeDescriptions=vertex_attributes,
        )
        input_assembly = vk.VkPipelineInputAssemblyStateCreateInfo(
            topology=vk.VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            primitiveRestartEnable=vk.VK_FALSE,
        )
        viewport_state = vk.VkPipelineViewportStateCreateInfo(viewportCount=1, scissorCount=1)
        rasterizer = vk.VkPipelineRasterizationStateCreateInfo(
            depthClampEnable=vk.VK_FALSE,
            rasterizerDiscardEnable=vk.VK_FALSE,
            polygonMode=vk.VK_POLYGON_MODE_FILL,
            cullMode=vk.VK_CULL_MODE_NONE,
            frontFace=vk.VK_FRONT_FACE_COUNTER_CLOCKWISE,
            depthBiasEnable=vk.VK_FALSE,
            lineWidth=1.0,
        )
        multisample = vk.VkPipelineMultisampleStateCreateInfo(
            rasterizationSamples=self._color_sample_count,
            sampleShadingEnable=vk.VK_FALSE,
        )
        blend_attachment = vk.VkPipelineColorBlendAttachmentState(
            blendEnable=vk.VK_TRUE,
            srcColorBlendFactor=vk.VK_BLEND_FACTOR_SRC_ALPHA,
            dstColorBlendFactor=vk.VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            colorBlendOp=vk.VK_BLEND_OP_ADD,
            srcAlphaBlendFactor=vk.VK_BLEND_FACTOR_ONE,
            dstAlphaBlendFactor=vk.VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
            alphaBlendOp=vk.VK_BLEND_OP_ADD,
            colorWriteMask=(
                vk.VK_COLOR_COMPONENT_R_BIT
                | vk.VK_COLOR_COMPONENT_G_BIT
                | vk.VK_COLOR_COMPONENT_B_BIT
                | vk.VK_COLOR_COMPONENT_A_BIT
            ),
        )
        blend_state = vk.VkPipelineColorBlendStateCreateInfo(
            logicOpEnable=vk.VK_FALSE,
            attachmentCount=1,
            pAttachments=[blend_attachment],
        )
        dynamic_state = vk.VkPipelineDynamicStateCreateInfo(
            dynamicStateCount=2,
            pDynamicStates=[vk.VK_DYNAMIC_STATE_VIEWPORT, vk.VK_DYNAMIC_STATE_SCISSOR],
        )
        pipeline_info = vk.VkGraphicsPipelineCreateInfo(
            stageCount=len(stages),
            pStages=stages,
            pVertexInputState=vertex_input,
            pInputAssemblyState=input_assembly,
            pViewportState=viewport_state,
            pRasterizationState=rasterizer,
            pMultisampleState=multisample,
            pColorBlendState=blend_state,
            pDynamicState=dynamic_state,
            layout=self._alpha_pipeline_layout,
            renderPass=self.render_pass,
            subpass=0,
        )
        return vk.vkCreateGraphicsPipelines(self.device, None, 1, [pipeline_info], None)[0]

    def _needs_swapchain_recreation(self) -> bool:
        width, height = self.window.framebuffer_size()
        if width <= 0 or height <= 0:
            return False
        return (width, height) != (self.swapchain_extent.width, self.swapchain_extent.height)

    def _swapchain_extent_is_zero(self) -> bool:
        width, height = self.window.framebuffer_size()
        return width <= 0 or height <= 0

    def _recreate_swapchain(self) -> None:
        width, height = self.window.framebuffer_size()
        if width <= 0 or height <= 0:
            return

        vk.vkDeviceWaitIdle(self.device)

        old_format = self.swapchain_format
        self._destroy_swapchain_dependent_resources()

        self.swapchain_format, self.swapchain_extent = self._choose_swapchain_format_and_extent()
        self.swapchain = self._create_swapchain()
        self.swapchain_images = self._get_swapchain_images()
        self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
        self.swapchain_image_views = self._create_image_views()
        self.render_pass = self._create_render_pass()
        self._create_msaa_color_resources()
        self._create_internal_upscale_resources()
        self.framebuffers = self._create_framebuffers()
        self.command_pool = self._create_command_pool()
        self._frame_surface = None
        self.command_buffers = self._allocate_command_buffers()
        self._recreate_alpha_graphics_pipeline()

        if self.swapchain_format != old_format:
            self._destroy_surface_resources()

    def _destroy_swapchain_dependent_resources(self) -> None:
        if getattr(self, "command_pool", None) is not None:
            vk.vkDestroyCommandPool(self.device, self.command_pool, None)
            self.command_pool = None
        for framebuffer in getattr(self, "framebuffers", []):
            vk.vkDestroyFramebuffer(self.device, framebuffer, None)
        self.framebuffers = []
        for image_view in getattr(self, "swapchain_image_views", []):
            vk.vkDestroyImageView(self.device, image_view, None)
        self.swapchain_image_views = []
        if getattr(self, "_msaa_color_image_view", None) is not None:
            vk.vkDestroyImageView(self.device, self._msaa_color_image_view, None)
            self._msaa_color_image_view = None
        if getattr(self, "_msaa_color_image", None) is not None:
            vk.vkDestroyImage(self.device, self._msaa_color_image, None)
            self._msaa_color_image = None
        if getattr(self, "_msaa_color_image_memory", None) is not None:
            vk.vkFreeMemory(self.device, self._msaa_color_image_memory, None)
            self._msaa_color_image_memory = None
        self._destroy_internal_upscale_resources()
        if getattr(self, "render_pass", None) is not None:
            vk.vkDestroyRenderPass(self.device, self.render_pass, None)
            self.render_pass = None
        if getattr(self, "_alpha_pipeline", None) is not None:
            vk.vkDestroyPipeline(self.device, self._alpha_pipeline, None)
            self._alpha_pipeline = None
        for pipeline in self._user_fragment_pipelines.values():
            vk.vkDestroyPipeline(self.device, pipeline, None)
        self._user_fragment_pipelines.clear()
        if getattr(self, "swapchain", None) is not None:
            self._vkDestroySwapchainKHR(self.device, self.swapchain, None)
            self.swapchain = None

    def _destroy_surface_resources(self) -> None:
        for resource in self._surface_resources.values():
            if resource.descriptor_set is not None and self._alpha_descriptor_pool is not None:
                resource.descriptor_set = None
            vk.vkDestroyBuffer(self.device, resource.buffer, None)
            vk.vkFreeMemory(self.device, resource.buffer_memory, None)
            vk.vkDestroyImageView(self.device, resource.image_view, None)
            vk.vkDestroyImage(self.device, resource.image, None)
            vk.vkFreeMemory(self.device, resource.image_memory, None)
        self._surface_resources.clear()

    def shutdown(self) -> None:
        if vk is None:
            return

        vk.vkDeviceWaitIdle(self.device)

        for resource in self._surface_resources.values():
            vk.vkDestroyBuffer(self.device, resource.buffer, None)
            vk.vkFreeMemory(self.device, resource.buffer_memory, None)
            vk.vkDestroyImageView(self.device, resource.image_view, None)
            vk.vkDestroyImage(self.device, resource.image, None)
            vk.vkFreeMemory(self.device, resource.image_memory, None)

        if self._alpha_vertex_buffer is not None:
            vk.vkDestroyBuffer(self.device, self._alpha_vertex_buffer, None)
            self._alpha_vertex_buffer = None
        if self._alpha_vertex_buffer_memory is not None:
            vk.vkFreeMemory(self.device, self._alpha_vertex_buffer_memory, None)
            self._alpha_vertex_buffer_memory = None
        if self._alpha_pipeline is not None:
            vk.vkDestroyPipeline(self.device, self._alpha_pipeline, None)
            self._alpha_pipeline = None
        for pipeline in self._user_fragment_pipelines.values():
            vk.vkDestroyPipeline(self.device, pipeline, None)
        self._user_fragment_pipelines.clear()
        if self._alpha_pipeline_layout is not None:
            vk.vkDestroyPipelineLayout(self.device, self._alpha_pipeline_layout, None)
            self._alpha_pipeline_layout = None
        if self._alpha_descriptor_set_layout is not None:
            vk.vkDestroyDescriptorSetLayout(self.device, self._alpha_descriptor_set_layout, None)
            self._alpha_descriptor_set_layout = None
        if self._alpha_descriptor_pool is not None:
            vk.vkDestroyDescriptorPool(self.device, self._alpha_descriptor_pool, None)
            self._alpha_descriptor_pool = None
        if self._alpha_sampler is not None:
            vk.vkDestroySampler(self.device, self._alpha_sampler, None)
            self._alpha_sampler = None
        if self._msaa_color_image_view is not None:
            vk.vkDestroyImageView(self.device, self._msaa_color_image_view, None)
            self._msaa_color_image_view = None
        if self._msaa_color_image is not None:
            vk.vkDestroyImage(self.device, self._msaa_color_image, None)
            self._msaa_color_image = None
        if self._msaa_color_image_memory is not None:
            vk.vkFreeMemory(self.device, self._msaa_color_image_memory, None)
            self._msaa_color_image_memory = None
        self._destroy_internal_upscale_resources()

        for fence in self.in_flight_fences:
            vk.vkDestroyFence(self.device, fence, None)
        for semaphore in self.image_available_semaphores:
            vk.vkDestroySemaphore(self.device, semaphore, None)
        for semaphore in self.render_finished_semaphores:
            vk.vkDestroySemaphore(self.device, semaphore, None)

        if getattr(self, "command_pool", None) is not None:
            vk.vkDestroyCommandPool(self.device, self.command_pool, None)
        for framebuffer in getattr(self, "framebuffers", []):
            vk.vkDestroyFramebuffer(self.device, framebuffer, None)
        for image_view in getattr(self, "swapchain_image_views", []):
            vk.vkDestroyImageView(self.device, image_view, None)
        if getattr(self, "render_pass", None) is not None:
            vk.vkDestroyRenderPass(self.device, self.render_pass, None)
        if getattr(self, "swapchain", None) is not None:
            self._vkDestroySwapchainKHR(self.device, self.swapchain, None)
        if getattr(self, "device", None) is not None:
            vk.vkDestroyDevice(self.device, None)
        if getattr(self, "surface", None) is not None:
            self._vkDestroySurfaceKHR(self.instance, self.surface, None)
        if getattr(self, "instance", None) is not None:
            vk.vkDestroyInstance(self.instance, None)

    def _record_frame_command_buffer(self, command_buffer: Any, frame_info: UpscalingFrameInfo, native_streamline: bool = False) -> None:
        begin_info = vk.VkCommandBufferBeginInfo()
        vk.vkBeginCommandBuffer(command_buffer, begin_info)

        swapchain_image = self.swapchain_images[self._current_image_index]
        use_internal_target = self._should_use_internal_upscaling_target()
        render_extent = self._internal_color_extent if use_internal_target else self.swapchain_extent
        render_framebuffer = self._internal_color_framebuffer if use_internal_target else self.framebuffers[self._current_image_index]
        letterbox_mode = self.window.is_fullscreen_letterbox and not use_internal_target

        draw_commands = self._blit_commands
        if not use_internal_target and self._overlay_blit_commands:
            draw_commands = self._blit_commands + self._overlay_blit_commands

        upload_commands = draw_commands
        if use_internal_target and self._overlay_blit_commands:
            upload_commands = self._blit_commands + self._overlay_blit_commands

        for surface, _ in upload_commands:
            resource = self._ensure_surface_resource(surface)
            self._upload_surface_if_needed(command_buffer, resource, surface)
            self._transition_surface_resource_layout(command_buffer, resource, vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)

        if use_internal_target:
            self._prepare_internal_motion_and_depth(command_buffer)

        render_target_image = self._internal_color_image if use_internal_target else swapchain_image
        render_target_old_layout = self._internal_color_layout if use_internal_target else vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
        self._transition_image_layout(
            command_buffer,
            render_target_image,
            render_target_old_layout,
            vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0,
            vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        )
        if use_internal_target:
            self._internal_color_layout = vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL

        render_pass_begin = vk.VkRenderPassBeginInfo(
            renderPass=self.render_pass,
            framebuffer=render_framebuffer,
            renderArea=vk.VkRect2D(offset=vk.VkOffset2D(x=0, y=0), extent=render_extent),
            clearValueCount=0,
            pClearValues=None,
        )
        vk.vkCmdBeginRenderPass(command_buffer, render_pass_begin, vk.VK_SUBPASS_CONTENTS_INLINE)

        content_x, content_y, content_w, content_h = self.window.content_viewport()
        if use_internal_target:
            content_x = 0
            content_y = 0
            content_w = render_extent.width
            content_h = render_extent.height

        if letterbox_mode:
            black_attachment = vk.VkClearAttachment(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                colorAttachment=0,
                clearValue=vk.VkClearValue(
                    color=vk.VkClearColorValue(float32=[0.0, 0.0, 0.0, 1.0])
                ),
            )
            vk.vkCmdClearAttachments(
                command_buffer,
                1,
                [black_attachment],
                1,
                [
                    vk.VkClearRect(
                        rect=vk.VkRect2D(offset=vk.VkOffset2D(x=0, y=0), extent=self.swapchain_extent),
                        baseArrayLayer=0,
                        layerCount=1,
                    )
                ],
            )

        clear_attachment = vk.VkClearAttachment(
            aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
            colorAttachment=0,
            clearValue=vk.VkClearValue(
                color=vk.VkClearColorValue(
                    float32=[
                        self._clear_color[0] / 255.0,
                        self._clear_color[1] / 255.0,
                        self._clear_color[2] / 255.0,
                        self._clear_color[3] / 255.0,
                    ]
                )
            ),
        )
        vk.vkCmdClearAttachments(
            command_buffer,
            1,
            [clear_attachment],
            1,
            [
                vk.VkClearRect(
                    rect=vk.VkRect2D(
                        offset=vk.VkOffset2D(x=content_x, y=content_y),
                        extent=vk.VkExtent2D(width=content_w, height=content_h),
                    ),
                    baseArrayLayer=0,
                    layerCount=1,
                )
            ],
        )

        pipeline = self._alpha_pipeline
        if self._active_fragment_shader is not None:
            pipeline = self._user_fragment_pipelines.get(self._active_fragment_shader, self._alpha_pipeline)

        if self._alpha_gpu_enabled and pipeline is not None:
            vk.vkCmdBindPipeline(command_buffer, vk.VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline)
            vk.vkCmdBindVertexBuffers(command_buffer, 0, 1, [self._alpha_vertex_buffer], [0])

            for surface, rect in draw_commands:
                if use_internal_target:
                    mapped_rect = self._map_rect_to_internal_target(rect)
                    scissor_rect = None if mapped_rect is None else self._clip_rect_to_bounds(
                        mapped_rect,
                        0,
                        0,
                        render_extent.width,
                        render_extent.height,
                    )
                else:
                    mapped_rect = self._map_rect_to_swapchain(rect)
                    viewport_x, viewport_y, viewport_width, viewport_height = self.window.content_viewport()
                    scissor_rect = None if mapped_rect is None else self._clip_rect_to_bounds(
                        mapped_rect,
                        viewport_x,
                        viewport_y,
                        viewport_width,
                        viewport_height,
                    )
                if mapped_rect is None:
                    continue
                if scissor_rect is None:
                    continue
                resource = self._ensure_surface_resource(surface)
                descriptor_set = self._ensure_alpha_descriptor_set(resource)
                viewport = vk.VkViewport(
                    x=float(mapped_rect.x),
                    y=float(mapped_rect.y),
                    width=float(mapped_rect.width),
                    height=float(mapped_rect.height),
                    minDepth=0.0,
                    maxDepth=1.0,
                )
                scissor = vk.VkRect2D(
                    offset=vk.VkOffset2D(x=scissor_rect.x, y=scissor_rect.y),
                    extent=vk.VkExtent2D(width=scissor_rect.width, height=scissor_rect.height),
                )
                vk.vkCmdSetViewport(command_buffer, 0, 1, [viewport])
                vk.vkCmdSetScissor(command_buffer, 0, 1, [scissor])
                vk.vkCmdBindDescriptorSets(
                    command_buffer,
                    vk.VK_PIPELINE_BIND_POINT_GRAPHICS,
                    self._alpha_pipeline_layout,
                    0,
                    1,
                    [descriptor_set],
                    0,
                    None,
                )
                vk.vkCmdDraw(command_buffer, 6, 1, 0, 0)

        vk.vkCmdEndRenderPass(command_buffer)

        if use_internal_target:
            if native_streamline:
                self._transition_image_layout(
                    command_buffer,
                    self._internal_color_image,
                    self._internal_color_layout,
                    vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    vk.VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    vk.VK_ACCESS_SHADER_READ_BIT,
                )
                self._internal_color_layout = vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

                if self._internal_motion_image is not None:
                    self._transition_image_layout_with_aspect(
                        command_buffer,
                        self._internal_motion_image,
                        self._internal_motion_layout,
                        vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                        vk.VK_ACCESS_SHADER_READ_BIT,
                        vk.VK_IMAGE_ASPECT_COLOR_BIT,
                    )
                    self._internal_motion_layout = vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL

                if self._internal_depth_image is not None:
                    self._transition_image_layout_with_aspect(
                        command_buffer,
                        self._internal_depth_image,
                        self._internal_depth_layout,
                        vk.VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                        vk.VK_ACCESS_SHADER_READ_BIT,
                        vk.VK_IMAGE_ASPECT_DEPTH_BIT,
                    )
                    self._internal_depth_layout = vk.VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL

                self._transition_image_layout(
                    command_buffer,
                    self._internal_output_image,
                    self._internal_output_layout,
                    vk.VK_IMAGE_LAYOUT_GENERAL,
                    vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    vk.VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                    0,
                    vk.VK_ACCESS_SHADER_READ_BIT | vk.VK_ACCESS_SHADER_WRITE_BIT,
                )
                self._internal_output_layout = vk.VK_IMAGE_LAYOUT_GENERAL

                resources = frame_info.vulkan_resources
                resources["color_layout"] = self._internal_color_layout
                resources["depth_layout"] = self._internal_depth_layout
                resources["motion_layout"] = self._internal_motion_layout
                resources["output_layout"] = self._internal_output_layout

                self._upscaler_backend.end_frame(frame_info)

                use_dlss_output = self._native_dlss_eval_succeeded(frame_info)

                if use_dlss_output:
                    self._transition_image_layout(
                        command_buffer,
                        self._internal_output_image,
                        self._internal_output_layout,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        vk.VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_ACCESS_SHADER_WRITE_BIT,
                        vk.VK_ACCESS_TRANSFER_READ_BIT,
                    )
                    self._internal_output_layout = vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                else:
                    self._transition_image_layout(
                        command_buffer,
                        self._internal_color_image,
                        self._internal_color_layout,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        vk.VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_ACCESS_SHADER_READ_BIT,
                        vk.VK_ACCESS_TRANSFER_READ_BIT,
                    )
                    self._internal_color_layout = vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL

                self._transition_image_layout(
                    command_buffer,
                    swapchain_image,
                    self._swapchain_layout,
                    vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0,
                    vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                )
                self._swapchain_layout = vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL

                if self.window.is_fullscreen_letterbox:
                    black = vk.VkClearColorValue(float32=[0.0, 0.0, 0.0, 1.0])
                    range_full = vk.VkImageSubresourceRange(
                        aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                        baseMipLevel=0,
                        levelCount=1,
                        baseArrayLayer=0,
                        layerCount=1,
                    )
                    vk.vkCmdClearColorImage(
                        command_buffer,
                        swapchain_image,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        black,
                        1,
                        [range_full],
                    )

                if use_dlss_output:
                    self._blit_output_target_to_swapchain(command_buffer, swapchain_image)
                else:
                    self._blit_internal_target_to_swapchain(command_buffer, swapchain_image)

                if self._overlay_blit_commands and self._alpha_gpu_enabled and pipeline is not None:
                    self._transition_image_layout(
                        command_buffer,
                        swapchain_image,
                        self._swapchain_layout,
                        vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                        vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    )
                    self._swapchain_layout = vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL

                    overlay_pass_begin = vk.VkRenderPassBeginInfo(
                        renderPass=self.render_pass,
                        framebuffer=self.framebuffers[self._current_image_index],
                        renderArea=vk.VkRect2D(offset=vk.VkOffset2D(x=0, y=0), extent=self.swapchain_extent),
                        clearValueCount=0,
                        pClearValues=None,
                    )
                    vk.vkCmdBeginRenderPass(command_buffer, overlay_pass_begin, vk.VK_SUBPASS_CONTENTS_INLINE)
                    self._record_overlay_command_buffer(command_buffer, pipeline)
                    vk.vkCmdEndRenderPass(command_buffer)

                    self._transition_image_layout(
                        command_buffer,
                        swapchain_image,
                        vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        vk.VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                        0,
                    )
                    self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                else:
                    self._transition_image_layout(
                        command_buffer,
                        swapchain_image,
                        self._swapchain_layout,
                        vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                        0,
                    )
                    self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
            else:
                self._transition_image_layout(
                    command_buffer,
                    self._internal_color_image,
                    self._internal_color_layout,
                    vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                    vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    vk.VK_ACCESS_TRANSFER_READ_BIT,
                )
                self._internal_color_layout = vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL

                self._transition_image_layout(
                    command_buffer,
                    swapchain_image,
                    vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                    vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                    0,
                    vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                )

                if self.window.is_fullscreen_letterbox:
                    black = vk.VkClearColorValue(float32=[0.0, 0.0, 0.0, 1.0])
                    range_full = vk.VkImageSubresourceRange(
                        aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                        baseMipLevel=0,
                        levelCount=1,
                        baseArrayLayer=0,
                        layerCount=1,
                    )
                    vk.vkCmdClearColorImage(
                        command_buffer,
                        swapchain_image,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        black,
                        1,
                        [range_full],
                    )

                self._blit_internal_target_to_swapchain(command_buffer, swapchain_image)

                if self._overlay_blit_commands and self._alpha_gpu_enabled and pipeline is not None:
                    self._transition_image_layout(
                        command_buffer,
                        swapchain_image,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                        vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                    )

                    overlay_pass_begin = vk.VkRenderPassBeginInfo(
                        renderPass=self.render_pass,
                        framebuffer=self.framebuffers[self._current_image_index],
                        renderArea=vk.VkRect2D(offset=vk.VkOffset2D(x=0, y=0), extent=self.swapchain_extent),
                        clearValueCount=0,
                        pClearValues=None,
                    )
                    vk.vkCmdBeginRenderPass(command_buffer, overlay_pass_begin, vk.VK_SUBPASS_CONTENTS_INLINE)
                    self._record_overlay_command_buffer(command_buffer, pipeline)
                    vk.vkCmdEndRenderPass(command_buffer)

                    self._transition_image_layout(
                        command_buffer,
                        swapchain_image,
                        vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                        vk.VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                        0,
                    )
                    self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
                else:
                    self._transition_image_layout(
                        command_buffer,
                        swapchain_image,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                        vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                        vk.VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                        vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                        0,
                    )
                    self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR
        else:
            self._transition_image_layout(
                command_buffer,
                swapchain_image,
                vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                vk.VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
                0,
            )
            self._swapchain_layout = vk.VK_IMAGE_LAYOUT_PRESENT_SRC_KHR

        vk.vkEndCommandBuffer(command_buffer)

    def _record_overlay_command_buffer(self, command_buffer: Any, pipeline: Any) -> None:
        if not self._overlay_blit_commands:
            return

        vk.vkCmdBindPipeline(command_buffer, vk.VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline)
        vk.vkCmdBindVertexBuffers(command_buffer, 0, 1, [self._alpha_vertex_buffer], [0])

        viewport_x, viewport_y, viewport_width, viewport_height = self.window.content_viewport()
        for surface, rect in self._overlay_blit_commands:
            mapped_rect = self._map_rect_to_swapchain(rect)
            if mapped_rect is None:
                continue
            scissor_rect = self._clip_rect_to_bounds(
                mapped_rect,
                viewport_x,
                viewport_y,
                viewport_width,
                viewport_height,
            )
            if scissor_rect is None:
                continue

            resource = self._ensure_surface_resource(surface)
            self._upload_surface_if_needed(command_buffer, resource, surface)
            self._transition_surface_resource_layout(command_buffer, resource, vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
            descriptor_set = self._ensure_alpha_descriptor_set(resource)

            viewport = vk.VkViewport(
                x=float(mapped_rect.x),
                y=float(mapped_rect.y),
                width=float(mapped_rect.width),
                height=float(mapped_rect.height),
                minDepth=0.0,
                maxDepth=1.0,
            )
            scissor = vk.VkRect2D(
                offset=vk.VkOffset2D(x=scissor_rect.x, y=scissor_rect.y),
                extent=vk.VkExtent2D(width=scissor_rect.width, height=scissor_rect.height),
            )
            vk.vkCmdSetViewport(command_buffer, 0, 1, [viewport])
            vk.vkCmdSetScissor(command_buffer, 0, 1, [scissor])
            vk.vkCmdBindDescriptorSets(
                command_buffer,
                vk.VK_PIPELINE_BIND_POINT_GRAPHICS,
                self._alpha_pipeline_layout,
                0,
                1,
                [descriptor_set],
                0,
                None,
            )
            vk.vkCmdDraw(command_buffer, 6, 1, 0, 0)

    def _should_use_internal_upscaling_target(self) -> bool:
        if not self._upscaling.is_enabled():
            return False
        if self._color_sample_count != vk.VK_SAMPLE_COUNT_1_BIT:
            return False
        if self._internal_color_framebuffer is None or self._internal_color_extent is None:
            return False
        return True

    def _map_rect_to_internal_target(self, rect: Rect) -> Rect | None:
        if self._internal_color_extent is None:
            return None

        logical_width, logical_height = self.window.logical_render_size()
        if logical_width <= 0 or logical_height <= 0:
            return None

        scale_x = self._internal_color_extent.width / float(logical_width)
        scale_y = self._internal_color_extent.height / float(logical_height)
        mapped_left = int(round(rect.x * scale_x))
        mapped_top = int(round(rect.y * scale_y))
        mapped_right = int(round((rect.x + rect.width) * scale_x))
        mapped_bottom = int(round((rect.y + rect.height) * scale_y))

        mapped_rect = Rect(
            x=mapped_left,
            y=mapped_top,
            width=mapped_right - mapped_left,
            height=mapped_bottom - mapped_top,
        )
        if mapped_rect.width <= 0 or mapped_rect.height <= 0:
            return None
        clipped = self._clip_rect_to_bounds(
            mapped_rect,
            0,
            0,
            self._internal_color_extent.width,
            self._internal_color_extent.height,
        )
        if clipped is None:
            return None
        return mapped_rect

    def _blit_internal_target_to_swapchain(self, command_buffer: Any, swapchain_image: Any) -> None:
        if self._internal_color_extent is None:
            return

        viewport_x, viewport_y, viewport_width, viewport_height = self.window.content_viewport()
        blit = vk.VkImageBlit(
            srcSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            srcOffsets=[
                vk.VkOffset3D(x=0, y=0, z=0),
                vk.VkOffset3D(
                    x=self._internal_color_extent.width,
                    y=self._internal_color_extent.height,
                    z=1,
                ),
            ],
            dstSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            dstOffsets=[
                vk.VkOffset3D(x=viewport_x, y=viewport_y, z=0),
                vk.VkOffset3D(x=viewport_x + viewport_width, y=viewport_y + viewport_height, z=1),
            ],
        )
        vk.vkCmdBlitImage(
            command_buffer,
            self._internal_color_image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            swapchain_image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            [blit],
            vk.VK_FILTER_LINEAR,
        )

    def _blit_output_target_to_swapchain(self, command_buffer: Any, swapchain_image: Any) -> None:
        if self._internal_output_extent is None or self._internal_output_image is None:
            return

        viewport_x, viewport_y, viewport_width, viewport_height = self.window.content_viewport()
        blit = vk.VkImageBlit(
            srcSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            srcOffsets=[
                vk.VkOffset3D(x=0, y=0, z=0),
                vk.VkOffset3D(
                    x=self._internal_output_extent.width,
                    y=self._internal_output_extent.height,
                    z=1,
                ),
            ],
            dstSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            dstOffsets=[
                vk.VkOffset3D(x=viewport_x, y=viewport_y, z=0),
                vk.VkOffset3D(x=viewport_x + viewport_width, y=viewport_y + viewport_height, z=1),
            ],
        )
        vk.vkCmdBlitImage(
            command_buffer,
            self._internal_output_image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            swapchain_image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            [blit],
            vk.VK_FILTER_LINEAR,
        )

    def _sync_internal_upscale_resources(self) -> None:
        desired_enabled = self._upscaling.is_enabled() and self._color_sample_count == vk.VK_SAMPLE_COUNT_1_BIT
        if not desired_enabled:
            if self._internal_color_image is not None:
                vk.vkDeviceWaitIdle(self.device)
                self._destroy_internal_upscale_resources()
            return

        # First-time enable path: create resources without an unconditional device-wide idle.
        if self._internal_color_image is None:
            self._create_internal_upscale_resources()
            return

        target_width, target_height = self._target_internal_render_size()
        current_extent = self._internal_color_extent
        if (
            self._internal_color_image is not None
            and current_extent is not None
            and current_extent.width == target_width
            and current_extent.height == target_height
            and self._internal_output_extent is not None
            and self._internal_output_extent.width == (self._dlss_output_size()[0] if self._upscaling.upscaler == Upscaler.DLSS else self.swapchain_extent.width)
            and self._internal_output_extent.height == (self._dlss_output_size()[1] if self._upscaling.upscaler == Upscaler.DLSS else self.swapchain_extent.height)
        ):
            return

        vk.vkDeviceWaitIdle(self.device)
        self._destroy_internal_upscale_resources()
        self._create_internal_upscale_resources()

    def _create_internal_upscale_resources(self) -> None:
        if not (self._upscaling.is_enabled() and self._color_sample_count == vk.VK_SAMPLE_COUNT_1_BIT):
            return

        width, height = self._target_internal_render_size()
        extent = vk.VkExtent2D(width=width, height=height)
        image = vk.vkCreateImage(
            self.device,
            vk.VkImageCreateInfo(
                imageType=vk.VK_IMAGE_TYPE_2D,
                format=self.swapchain_format.format,
                extent=vk.VkExtent3D(width=width, height=height, depth=1),
                mipLevels=1,
                arrayLayers=1,
                samples=vk.VK_SAMPLE_COUNT_1_BIT,
                tiling=vk.VK_IMAGE_TILING_OPTIMAL,
                usage=(
                    vk.VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                    | vk.VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                    | vk.VK_IMAGE_USAGE_SAMPLED_BIT
                ),
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
                initialLayout=vk.VK_IMAGE_LAYOUT_UNDEFINED,
            ),
            None,
        )
        requirements = vk.vkGetImageMemoryRequirements(self.device, image)
        memory = self._allocate_memory(requirements, vk.VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        vk.vkBindImageMemory(self.device, image, memory, 0)
        image_view = vk.vkCreateImageView(
            self.device,
            vk.VkImageViewCreateInfo(
                image=image,
                viewType=vk.VK_IMAGE_VIEW_TYPE_2D,
                format=self.swapchain_format.format,
                subresourceRange=vk.VkImageSubresourceRange(
                    aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                    baseMipLevel=0,
                    levelCount=1,
                    baseArrayLayer=0,
                    layerCount=1,
                ),
            ),
            None,
        )
        framebuffer = vk.vkCreateFramebuffer(
            self.device,
            vk.VkFramebufferCreateInfo(
                renderPass=self.render_pass,
                attachmentCount=1,
                pAttachments=[image_view],
                width=width,
                height=height,
                layers=1,
            ),
            None,
        )

        self._internal_color_image = image
        self._internal_color_image_memory = memory
        self._internal_color_image_view = image_view
        self._internal_color_framebuffer = framebuffer
        self._internal_color_extent = extent
        self._internal_color_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        self._internal_depth_image, self._internal_depth_image_memory, self._internal_depth_image_view = (
            self._create_internal_attachment_image(
                width=width,
                height=height,
                image_format=self._internal_depth_format,
                usage=(
                    vk.VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                    | vk.VK_IMAGE_USAGE_TRANSFER_DST_BIT
                    | vk.VK_IMAGE_USAGE_SAMPLED_BIT
                ),
                aspect_mask=vk.VK_IMAGE_ASPECT_DEPTH_BIT,
            )
        )
        self._internal_depth_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        self._internal_motion_image, self._internal_motion_image_memory, self._internal_motion_image_view = (
            self._create_internal_attachment_image(
                width=width,
                height=height,
                image_format=self._internal_motion_format,
                usage=(vk.VK_IMAGE_USAGE_TRANSFER_DST_BIT | vk.VK_IMAGE_USAGE_SAMPLED_BIT),
                aspect_mask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
            )
        )
        self._internal_motion_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        # Use the logical render resolution as the DLSS output size, not the
        # swapchain/monitor resolution.  This keeps the DLSS upscale ratio
        # within the supported range (≤2×) in fullscreen mode.  The result is
        # then blitted/scaled to the swapchain by the normal presentation path.
        if self._upscaling.upscaler == Upscaler.DLSS:
            dlss_out_w, dlss_out_h = self._dlss_output_size()
            output_width = max(1, dlss_out_w)
            output_height = max(1, dlss_out_h)
        else:
            output_width = max(1, self.swapchain_extent.width)
            output_height = max(1, self.swapchain_extent.height)
        output_format = self._choose_internal_output_format()
        self._internal_output_image, self._internal_output_image_memory, self._internal_output_image_view = (
            self._create_internal_attachment_image(
                width=output_width,
                height=output_height,
                image_format=output_format,
                usage=(
                    vk.VK_IMAGE_USAGE_STORAGE_BIT
                    | vk.VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                    | vk.VK_IMAGE_USAGE_SAMPLED_BIT
                ),
                aspect_mask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
            )
        )
        self._internal_output_extent = vk.VkExtent2D(width=output_width, height=output_height)
        self._internal_output_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED
        self._internal_output_format = output_format

    def _choose_internal_output_format(self) -> int:
        swapchain_format = self.swapchain_format.format
        format_candidates = [swapchain_format]

        bgra8_srgb = getattr(vk, "VK_FORMAT_B8G8R8A8_SRGB", None)
        rgba8_srgb = getattr(vk, "VK_FORMAT_R8G8B8A8_SRGB", None)
        bgra8_unorm = getattr(vk, "VK_FORMAT_B8G8R8A8_UNORM", None)
        rgba8_unorm = getattr(vk, "VK_FORMAT_R8G8B8A8_UNORM", None)

        if bgra8_srgb is not None and swapchain_format == bgra8_srgb and bgra8_unorm is not None:
            format_candidates.insert(0, bgra8_unorm)
        elif rgba8_srgb is not None and swapchain_format == rgba8_srgb and rgba8_unorm is not None:
            format_candidates.insert(0, rgba8_unorm)

        for fallback_format in (
            getattr(vk, "VK_FORMAT_B8G8R8A8_UNORM", None),
            getattr(vk, "VK_FORMAT_R8G8B8A8_UNORM", None),
            getattr(vk, "VK_FORMAT_R16G16B16A16_SFLOAT", None),
        ):
            if fallback_format is not None:
                format_candidates.append(fallback_format)

        seen: set[int] = set()
        for image_format in format_candidates:
            if image_format in seen:
                continue
            seen.add(image_format)
            properties = vk.vkGetPhysicalDeviceFormatProperties(self.physical_device, image_format)
            required_features = vk.VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT | vk.VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
            if (properties.optimalTilingFeatures & required_features) == required_features:
                return image_format

        if rgba8_unorm is not None:
            return rgba8_unorm
        if bgra8_unorm is not None:
            return bgra8_unorm
        return swapchain_format

    def _create_internal_attachment_image(
        self,
        width: int,
        height: int,
        image_format: int,
        usage: int,
        aspect_mask: int,
    ) -> tuple[Any, Any, Any]:
        image = vk.vkCreateImage(
            self.device,
            vk.VkImageCreateInfo(
                imageType=vk.VK_IMAGE_TYPE_2D,
                format=image_format,
                extent=vk.VkExtent3D(width=width, height=height, depth=1),
                mipLevels=1,
                arrayLayers=1,
                samples=vk.VK_SAMPLE_COUNT_1_BIT,
                tiling=vk.VK_IMAGE_TILING_OPTIMAL,
                usage=usage,
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
                initialLayout=vk.VK_IMAGE_LAYOUT_UNDEFINED,
            ),
            None,
        )
        requirements = vk.vkGetImageMemoryRequirements(self.device, image)
        memory = self._allocate_memory(requirements, vk.VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        vk.vkBindImageMemory(self.device, image, memory, 0)
        image_view = vk.vkCreateImageView(
            self.device,
            vk.VkImageViewCreateInfo(
                image=image,
                viewType=vk.VK_IMAGE_VIEW_TYPE_2D,
                format=image_format,
                subresourceRange=vk.VkImageSubresourceRange(
                    aspectMask=aspect_mask,
                    baseMipLevel=0,
                    levelCount=1,
                    baseArrayLayer=0,
                    layerCount=1,
                ),
            ),
            None,
        )
        return image, memory, image_view

    def _capture_native_dlss_gpu_dump(self, frame_index: int, swapchain_image: Any) -> None:
        if self._internal_color_image is None or self._internal_color_extent is None:
            return

        self._gpu_dump_dir.mkdir(parents=True, exist_ok=True)
        vk.vkDeviceWaitIdle(self.device)

        prefix = f"frame_{frame_index:06d}"
        self._dump_image_to_png(
            self._internal_color_image,
            self._internal_color_layout,
            self.swapchain_format.format,
            self._internal_color_extent.width,
            self._internal_color_extent.height,
            self._gpu_dump_dir / f"{prefix}_internal_color.png",
        )
        if self._internal_output_image is not None and self._internal_output_extent is not None:
            self._dump_image_to_png(
                self._internal_output_image,
                self._internal_output_layout,
                self._internal_output_format if self._internal_output_format != vk.VK_FORMAT_UNDEFINED else self.swapchain_format.format,
                self._internal_output_extent.width,
                self._internal_output_extent.height,
                self._gpu_dump_dir / f"{prefix}_internal_output.png",
            )
        self._dump_image_to_png(
            swapchain_image,
            self._swapchain_layout,
            self.swapchain_format.format,
            self.swapchain_extent.width,
            self.swapchain_extent.height,
            self._gpu_dump_dir / f"{prefix}_swapchain.png",
        )

    def _dump_image_to_png(
        self,
        image: Any,
        image_layout: int,
        image_format: int,
        width: int,
        height: int,
        output_path: Path,
    ) -> None:
        rgba_formats = {
            getattr(vk, "VK_FORMAT_R8G8B8A8_UNORM", -1),
            getattr(vk, "VK_FORMAT_R8G8B8A8_SRGB", -1),
        }
        bgra_formats = {
            getattr(vk, "VK_FORMAT_B8G8R8A8_UNORM", -1),
            getattr(vk, "VK_FORMAT_B8G8R8A8_SRGB", -1),
        }
        if image_format not in rgba_formats and image_format not in bgra_formats:
            return

        byte_size = max(1, width * height * 4)
        staging_buffer = vk.vkCreateBuffer(
            self.device,
            vk.VkBufferCreateInfo(
                size=byte_size,
                usage=vk.VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
            ),
            None,
        )
        try:
            requirements = vk.vkGetBufferMemoryRequirements(self.device, staging_buffer)
            memory = self._allocate_memory(
                requirements,
                vk.VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | vk.VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
            )
            try:
                vk.vkBindBufferMemory(self.device, staging_buffer, memory, 0)

                command_buffer = vk.vkAllocateCommandBuffers(
                    self.device,
                    vk.VkCommandBufferAllocateInfo(
                        commandPool=self.command_pool,
                        level=vk.VK_COMMAND_BUFFER_LEVEL_PRIMARY,
                        commandBufferCount=1,
                    ),
                )[0]
                try:
                    begin_info = vk.VkCommandBufferBeginInfo(flags=vk.VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT)
                    vk.vkBeginCommandBuffer(command_buffer, begin_info)

                    transitioned = image_layout != vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL
                    if transitioned:
                        self._transition_image_layout_with_aspect(
                            command_buffer,
                            image,
                            image_layout,
                            vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            vk.VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                            vk.VK_ACCESS_MEMORY_READ_BIT | vk.VK_ACCESS_MEMORY_WRITE_BIT,
                            vk.VK_ACCESS_TRANSFER_READ_BIT,
                            vk.VK_IMAGE_ASPECT_COLOR_BIT,
                        )

                    copy_region = vk.VkBufferImageCopy(
                        bufferOffset=0,
                        bufferRowLength=0,
                        bufferImageHeight=0,
                        imageSubresource=vk.VkImageSubresourceLayers(
                            aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                            mipLevel=0,
                            baseArrayLayer=0,
                            layerCount=1,
                        ),
                        imageOffset=vk.VkOffset3D(x=0, y=0, z=0),
                        imageExtent=vk.VkExtent3D(width=width, height=height, depth=1),
                    )
                    vk.vkCmdCopyImageToBuffer(
                        command_buffer,
                        image,
                        vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                        staging_buffer,
                        1,
                        [copy_region],
                    )

                    if transitioned:
                        self._transition_image_layout_with_aspect(
                            command_buffer,
                            image,
                            vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                            image_layout,
                            vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                            vk.VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                            vk.VK_ACCESS_TRANSFER_READ_BIT,
                            vk.VK_ACCESS_MEMORY_READ_BIT | vk.VK_ACCESS_MEMORY_WRITE_BIT,
                            vk.VK_IMAGE_ASPECT_COLOR_BIT,
                        )

                    vk.vkEndCommandBuffer(command_buffer)
                    submit_info = vk.VkSubmitInfo(commandBufferCount=1, pCommandBuffers=[command_buffer])
                    vk.vkQueueSubmit(self.graphics_queue, 1, [submit_info], None)
                    vk.vkQueueWaitIdle(self.graphics_queue)
                finally:
                    vk.vkFreeCommandBuffers(self.device, self.command_pool, 1, [command_buffer])

                mapped = vk.vkMapMemory(self.device, memory, 0, byte_size, 0)
                try:
                    raw_bytes = bytes(mapped[:byte_size])
                finally:
                    vk.vkUnmapMemory(self.device, memory)

                if image_format in bgra_formats:
                    bgra = Image.frombytes("RGBA", (width, height), raw_bytes, "raw", "BGRA")
                    bgra.save(output_path)
                else:
                    rgba = Image.frombytes("RGBA", (width, height), raw_bytes, "raw", "RGBA")
                    rgba.save(output_path)
            finally:
                vk.vkFreeMemory(self.device, memory, None)
        finally:
            vk.vkDestroyBuffer(self.device, staging_buffer, None)

    def _prepare_internal_motion_and_depth(self, command_buffer: Any) -> None:
        if self._internal_motion_image is not None:
            self._transition_image_layout_with_aspect(
                command_buffer,
                self._internal_motion_image,
                self._internal_motion_layout,
                vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                0,
                vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                vk.VK_IMAGE_ASPECT_COLOR_BIT,
            )
            self._internal_motion_layout = vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
            zero_motion = vk.VkClearColorValue(float32=[0.0, 0.0, 0.0, 0.0])
            motion_range = vk.VkImageSubresourceRange(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                baseMipLevel=0,
                levelCount=1,
                baseArrayLayer=0,
                layerCount=1,
            )
            vk.vkCmdClearColorImage(
                command_buffer,
                self._internal_motion_image,
                vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                zero_motion,
                1,
                [motion_range],
            )

        if self._internal_depth_image is not None:
            self._transition_image_layout_with_aspect(
                command_buffer,
                self._internal_depth_image,
                self._internal_depth_layout,
                vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                vk.VK_PIPELINE_STAGE_TRANSFER_BIT,
                0,
                vk.VK_ACCESS_TRANSFER_WRITE_BIT,
                vk.VK_IMAGE_ASPECT_DEPTH_BIT,
            )
            self._internal_depth_layout = vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
            depth_clear = vk.VkClearDepthStencilValue(depth=1.0, stencil=0)
            depth_range = vk.VkImageSubresourceRange(
                aspectMask=vk.VK_IMAGE_ASPECT_DEPTH_BIT,
                baseMipLevel=0,
                levelCount=1,
                baseArrayLayer=0,
                layerCount=1,
            )
            vk.vkCmdClearDepthStencilImage(
                command_buffer,
                self._internal_depth_image,
                vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                depth_clear,
                1,
                [depth_range],
            )

    def _destroy_internal_upscale_resources(self) -> None:
        if self._internal_motion_image_view is not None:
            vk.vkDestroyImageView(self.device, self._internal_motion_image_view, None)
            self._internal_motion_image_view = None
        if self._internal_motion_image is not None:
            vk.vkDestroyImage(self.device, self._internal_motion_image, None)
            self._internal_motion_image = None
        if self._internal_motion_image_memory is not None:
            vk.vkFreeMemory(self.device, self._internal_motion_image_memory, None)
            self._internal_motion_image_memory = None
        self._internal_motion_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        if self._internal_output_image_view is not None:
            vk.vkDestroyImageView(self.device, self._internal_output_image_view, None)
            self._internal_output_image_view = None
        if self._internal_output_image is not None:
            vk.vkDestroyImage(self.device, self._internal_output_image, None)
            self._internal_output_image = None
        if self._internal_output_image_memory is not None:
            vk.vkFreeMemory(self.device, self._internal_output_image_memory, None)
            self._internal_output_image_memory = None
        self._internal_output_extent = None
        self._internal_output_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED
        self._internal_output_format = vk.VK_FORMAT_UNDEFINED

        if self._internal_depth_image_view is not None:
            vk.vkDestroyImageView(self.device, self._internal_depth_image_view, None)
            self._internal_depth_image_view = None
        if self._internal_depth_image is not None:
            vk.vkDestroyImage(self.device, self._internal_depth_image, None)
            self._internal_depth_image = None
        if self._internal_depth_image_memory is not None:
            vk.vkFreeMemory(self.device, self._internal_depth_image_memory, None)
            self._internal_depth_image_memory = None
        self._internal_depth_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

        if self._internal_color_framebuffer is not None:
            vk.vkDestroyFramebuffer(self.device, self._internal_color_framebuffer, None)
            self._internal_color_framebuffer = None
        if self._internal_color_image_view is not None:
            vk.vkDestroyImageView(self.device, self._internal_color_image_view, None)
            self._internal_color_image_view = None
        if self._internal_color_image is not None:
            vk.vkDestroyImage(self.device, self._internal_color_image, None)
            self._internal_color_image = None
        if self._internal_color_image_memory is not None:
            vk.vkFreeMemory(self.device, self._internal_color_image_memory, None)
            self._internal_color_image_memory = None
        self._internal_color_extent = None
        self._internal_color_layout = vk.VK_IMAGE_LAYOUT_UNDEFINED

    def _ensure_surface_resource(self, surface: "Surface") -> _SurfaceResource:
        key = id(surface)
        resource = self._surface_resources.get(key)
        if resource is not None:
            if resource.memory_size == surface.width * surface.height * 4:
                return resource
            vk.vkDestroyBuffer(self.device, resource.buffer, None)
            vk.vkFreeMemory(self.device, resource.buffer_memory, None)
            vk.vkDestroyImageView(self.device, resource.image_view, None)
            vk.vkDestroyImage(self.device, resource.image, None)
            vk.vkFreeMemory(self.device, resource.image_memory, None)

        resource = self._create_surface_resource(surface)
        self._surface_resources[key] = resource
        return resource

    def _create_surface_resource(self, surface: "Surface") -> _SurfaceResource:
        memory_size = surface.width * surface.height * 4
        buffer = vk.vkCreateBuffer(
            self.device,
            vk.VkBufferCreateInfo(
                size=memory_size,
                usage=vk.VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
            ),
            None,
        )
        buffer_requirements = vk.vkGetBufferMemoryRequirements(self.device, buffer)
        buffer_memory = self._allocate_memory(
            buffer_requirements,
            vk.VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | vk.VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
        )
        vk.vkBindBufferMemory(self.device, buffer, buffer_memory, 0)

        image = vk.vkCreateImage(
            self.device,
            vk.VkImageCreateInfo(
                imageType=vk.VK_IMAGE_TYPE_2D,
                format=self.swapchain_format.format,
                extent=vk.VkExtent3D(width=surface.width, height=surface.height, depth=1),
                mipLevels=1,
                arrayLayers=1,
                samples=vk.VK_SAMPLE_COUNT_1_BIT,
                tiling=vk.VK_IMAGE_TILING_OPTIMAL,
                usage=(
                    vk.VK_IMAGE_USAGE_TRANSFER_SRC_BIT
                    | vk.VK_IMAGE_USAGE_TRANSFER_DST_BIT
                    | vk.VK_IMAGE_USAGE_SAMPLED_BIT
                ),
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
                initialLayout=vk.VK_IMAGE_LAYOUT_UNDEFINED,
            ),
            None,
        )
        image_requirements = vk.vkGetImageMemoryRequirements(self.device, image)
        image_memory = self._allocate_memory(image_requirements, vk.VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        vk.vkBindImageMemory(self.device, image, image_memory, 0)
        image_view = vk.vkCreateImageView(
            self.device,
            vk.VkImageViewCreateInfo(
                image=image,
                viewType=vk.VK_IMAGE_VIEW_TYPE_2D,
                format=self.swapchain_format.format,
                subresourceRange=vk.VkImageSubresourceRange(
                    aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                    baseMipLevel=0,
                    levelCount=1,
                    baseArrayLayer=0,
                    layerCount=1,
                ),
            ),
            None,
        )

        return _SurfaceResource(
            buffer=buffer,
            buffer_memory=buffer_memory,
            image=image,
            image_memory=image_memory,
            image_view=image_view,
            width=surface.width,
            height=surface.height,
            memory_size=memory_size,
        )

    def _allocate_memory(self, requirements: Any, required_flags: int) -> Any:
        memory_type_index = self._find_memory_type(requirements.memoryTypeBits, required_flags)
        return vk.vkAllocateMemory(
            self.device,
            vk.VkMemoryAllocateInfo(
                allocationSize=requirements.size,
                memoryTypeIndex=memory_type_index,
            ),
            None,
        )

    def _find_memory_type(self, type_filter: int, required_flags: int) -> int:
        for index in range(self.memory_properties.memoryTypeCount):
            memory_type = self.memory_properties.memoryTypes[index]
            if (type_filter & (1 << index)) and (memory_type.propertyFlags & required_flags) == required_flags:
                return index
        raise RuntimeError("No compatible Vulkan memory type found")

    def _choose_color_sample_count(self) -> int:
        if not self._msaa_requested:
            return vk.VK_SAMPLE_COUNT_1_BIT

        device_properties = vk.vkGetPhysicalDeviceProperties(self.physical_device)
        supported = (
            device_properties.limits.framebufferColorSampleCounts
            & device_properties.limits.framebufferDepthSampleCounts
        )
        if supported & vk.VK_SAMPLE_COUNT_4_BIT:
            return vk.VK_SAMPLE_COUNT_4_BIT
        return vk.VK_SAMPLE_COUNT_1_BIT

    def _choose_internal_depth_format(self) -> int:
        candidates = [
            vk.VK_FORMAT_D32_SFLOAT,
            vk.VK_FORMAT_D24_UNORM_S8_UINT,
            vk.VK_FORMAT_D16_UNORM,
        ]
        for candidate in candidates:
            props = vk.vkGetPhysicalDeviceFormatProperties(self.physical_device, candidate)
            if props.optimalTilingFeatures & vk.VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT:
                return candidate
        return vk.VK_FORMAT_D32_SFLOAT

    def _create_msaa_color_resources(self) -> None:
        if self._color_sample_count == vk.VK_SAMPLE_COUNT_1_BIT:
            self._msaa_color_image = None
            self._msaa_color_image_memory = None
            self._msaa_color_image_view = None
            return

        self._msaa_color_image = vk.vkCreateImage(
            self.device,
            vk.VkImageCreateInfo(
                imageType=vk.VK_IMAGE_TYPE_2D,
                format=self.swapchain_format.format,
                extent=vk.VkExtent3D(width=self.swapchain_extent.width, height=self.swapchain_extent.height, depth=1),
                mipLevels=1,
                arrayLayers=1,
                samples=self._color_sample_count,
                tiling=vk.VK_IMAGE_TILING_OPTIMAL,
                usage=vk.VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                sharingMode=vk.VK_SHARING_MODE_EXCLUSIVE,
                initialLayout=vk.VK_IMAGE_LAYOUT_UNDEFINED,
            ),
            None,
        )
        requirements = vk.vkGetImageMemoryRequirements(self.device, self._msaa_color_image)
        self._msaa_color_image_memory = self._allocate_memory(requirements, vk.VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)
        vk.vkBindImageMemory(self.device, self._msaa_color_image, self._msaa_color_image_memory, 0)
        self._msaa_color_image_view = vk.vkCreateImageView(
            self.device,
            vk.VkImageViewCreateInfo(
                image=self._msaa_color_image,
                viewType=vk.VK_IMAGE_VIEW_TYPE_2D,
                format=self.swapchain_format.format,
                subresourceRange=vk.VkImageSubresourceRange(
                    aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                    baseMipLevel=0,
                    levelCount=1,
                    baseArrayLayer=0,
                    layerCount=1,
                ),
            ),
            None,
        )

    def _upload_surface_if_needed(self, command_buffer: Any, resource: _SurfaceResource, surface: "Surface") -> None:
        if resource.version == surface.version:
            return

        pixel_bytes = self._surface_bytes(surface)
        mapped = vk.vkMapMemory(self.device, resource.buffer_memory, 0, len(pixel_bytes), 0)
        mapped[: len(pixel_bytes)] = pixel_bytes
        vk.vkUnmapMemory(self.device, resource.buffer_memory)

        self._transition_surface_resource_layout(command_buffer, resource, vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)

        region = vk.VkBufferImageCopy(
            bufferOffset=0,
            bufferRowLength=0,
            bufferImageHeight=0,
            imageSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            imageOffset=vk.VkOffset3D(x=0, y=0, z=0),
            imageExtent=vk.VkExtent3D(width=surface.width, height=surface.height, depth=1),
        )
        vk.vkCmdCopyBufferToImage(
            command_buffer,
            resource.buffer,
            resource.image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            [region],
        )

        self._transition_surface_resource_layout(command_buffer, resource, vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
        resource.version = surface.version

    def _transition_surface_resource_layout(self, command_buffer: Any, resource: _SurfaceResource, new_layout: int) -> None:
        old_layout = resource.layout
        if old_layout == new_layout:
            return

        src_stage = vk.VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
        dst_stage = vk.VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
        src_access = vk.VK_ACCESS_MEMORY_READ_BIT | vk.VK_ACCESS_MEMORY_WRITE_BIT
        dst_access = vk.VK_ACCESS_MEMORY_READ_BIT | vk.VK_ACCESS_MEMORY_WRITE_BIT

        if old_layout == vk.VK_IMAGE_LAYOUT_UNDEFINED:
            src_stage = vk.VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT
            src_access = 0
        elif old_layout in (vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL):
            src_stage = vk.VK_PIPELINE_STAGE_TRANSFER_BIT
            src_access = vk.VK_ACCESS_TRANSFER_READ_BIT | vk.VK_ACCESS_TRANSFER_WRITE_BIT
        elif old_layout == vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            src_stage = vk.VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            src_access = vk.VK_ACCESS_SHADER_READ_BIT

        if new_layout in (vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL):
            dst_stage = vk.VK_PIPELINE_STAGE_TRANSFER_BIT
            dst_access = vk.VK_ACCESS_TRANSFER_READ_BIT | vk.VK_ACCESS_TRANSFER_WRITE_BIT
        elif new_layout == vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:
            dst_stage = vk.VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT
            dst_access = vk.VK_ACCESS_SHADER_READ_BIT

        self._transition_image_layout(
            command_buffer,
            resource.image,
            old_layout,
            new_layout,
            src_stage,
            dst_stage,
            src_access,
            dst_access,
        )
        resource.layout = new_layout

    def _ensure_alpha_descriptor_set(self, resource: _SurfaceResource) -> Any:
        if resource.descriptor_set is not None:
            return resource.descriptor_set

        alloc_info = vk.VkDescriptorSetAllocateInfo(
            descriptorPool=self._alpha_descriptor_pool,
            descriptorSetCount=1,
            pSetLayouts=[self._alpha_descriptor_set_layout],
        )
        try:
            descriptor_set = vk.vkAllocateDescriptorSets(self.device, alloc_info)[0]
        except Exception as e:
            # Gestion robuste de l'erreur d'allocation (fragmentation, pool plein, etc.)
            print(f"[Vulkan] Erreur d'allocation de descriptor set: {e}. Tentative de recréation du pool.")
            # On tente de recréer le pool et de réessayer une fois
            if self._alpha_descriptor_pool is not None:
                try:
                    vk.vkDestroyDescriptorPool(self.device, self._alpha_descriptor_pool, None)
                except Exception as e2:
                    print(f"[Vulkan] Erreur lors de la destruction du pool: {e2}")
            self._alpha_descriptor_pool = self._create_alpha_descriptor_pool()
            alloc_info = vk.VkDescriptorSetAllocateInfo(
                descriptorPool=self._alpha_descriptor_pool,
                descriptorSetCount=1,
                pSetLayouts=[self._alpha_descriptor_set_layout],
            )
            try:
                descriptor_set = vk.vkAllocateDescriptorSets(self.device, alloc_info)[0]
            except Exception as e3:
                print(f"[Vulkan] Echec critique de l'allocation du descriptor set après recréation du pool: {e3}")
                raise

        image_info = vk.VkDescriptorImageInfo(
            sampler=None,
            imageView=resource.image_view,
            imageLayout=vk.VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        )
        sampler_info = vk.VkDescriptorImageInfo(
            sampler=self._alpha_sampler,
            imageView=None,
            imageLayout=vk.VK_IMAGE_LAYOUT_UNDEFINED,
        )
        writes = [
            vk.VkWriteDescriptorSet(
                dstSet=descriptor_set,
                dstBinding=0,
                dstArrayElement=0,
                descriptorCount=1,
                descriptorType=vk.VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                pImageInfo=[image_info],
            ),
            vk.VkWriteDescriptorSet(
                dstSet=descriptor_set,
                dstBinding=1,
                dstArrayElement=0,
                descriptorCount=1,
                descriptorType=vk.VK_DESCRIPTOR_TYPE_SAMPLER,
                pImageInfo=[sampler_info],
            ),
        ]
        vk.vkUpdateDescriptorSets(self.device, len(writes), writes, 0, None)
        resource.descriptor_set = descriptor_set
        return descriptor_set

    def _surface_bytes(self, surface: "Surface") -> bytes:
        arr = surface.array
        if arr.dtype != np.uint8:
            arr = arr.astype(np.uint8)
        # Si le format swapchain est BGRA, il faut permuter les canaux
        if self.swapchain_format.format in (
            getattr(vk, "VK_FORMAT_B8G8R8A8_SRGB", -1),
            getattr(vk, "VK_FORMAT_B8G8R8A8_UNORM", -1),
        ):
            arr = arr[..., [2, 1, 0, 3]]  # RGBA -> BGRA
        return arr.tobytes()

    def _find_fullscreen_opaque_surface(self, opaque_commands: list[tuple["Surface", Rect]]) -> "Surface" | None:
        logical_width, logical_height = self.window.logical_render_size()
        for surface, rect in opaque_commands:
            if rect.x == 0 and rect.y == 0 and rect.width == logical_width and rect.height == logical_height:
                return surface
        return None

    def _prepare_alpha_patch(self, index: int, base_surface: "Surface", surface: "Surface", rect: Rect):
        from pyvkgame.video.surface import Surface

        if index >= len(self._alpha_patch_surfaces):
            self._alpha_patch_surfaces.append(None)

        base_image = base_surface.image.crop((rect.x, rect.y, rect.x + rect.width, rect.y + rect.height))
        patch_image = base_image.convert("RGBA")

        source_image = surface.image.convert("RGBA")
        if (surface.width, surface.height) != (rect.width, rect.height):
            resample = getattr(Image, "Resampling", Image).BILINEAR
            source_image = source_image.resize((rect.width, rect.height), resample)
        patch_image.alpha_composite(source_image, (0, 0))
        patch = Surface.from_image(patch_image, flags=surface.flags)
        self._alpha_patch_surfaces[index] = patch
        return patch

    def _ensure_frame_surface(self):
        from pyvkgame.video.surface import Surface

        width, height = self.window.logical_render_size()
        frame_surface = self._frame_surface
        if frame_surface is None or frame_surface.width != width or frame_surface.height != height:
            frame_surface = Surface(width, height)
            self._frame_surface = frame_surface
        return frame_surface

    def _map_rect_to_swapchain(self, rect: Rect) -> Rect | None:
        viewport_x, viewport_y, viewport_width, viewport_height = self.window.content_viewport()
        mapped_left = rect.x + viewport_x
        mapped_top = rect.y + viewport_y
        mapped_right = mapped_left + rect.width
        mapped_bottom = mapped_top + rect.height

        mapped_rect = Rect(
            x=mapped_left,
            y=mapped_top,
            width=mapped_right - mapped_left,
            height=mapped_bottom - mapped_top,
        )
        if mapped_rect.width <= 0 or mapped_rect.height <= 0:
            return None
        clipped = self._clip_rect_to_bounds(
            mapped_rect,
            viewport_x,
            viewport_y,
            viewport_width,
            viewport_height,
        )
        if clipped is None:
            return None
        return mapped_rect

    def _clip_rect_to_bounds(self, rect: Rect, bounds_x: int, bounds_y: int, bounds_w: int, bounds_h: int) -> Rect | None:
        clip_left = max(bounds_x, rect.x)
        clip_top = max(bounds_y, rect.y)
        clip_right = min(bounds_x + bounds_w, rect.x + rect.width)
        clip_bottom = min(bounds_y + bounds_h, rect.y + rect.height)
        if clip_right <= clip_left or clip_bottom <= clip_top:
            return None
        return Rect(x=clip_left, y=clip_top, width=clip_right - clip_left, height=clip_bottom - clip_top)

    def _composite_surface(self, frame_surface: Any, surface: "Surface", rect: Rect) -> None:
        from pyvkgame.video.surface import Surface

        if rect.width <= 0 or rect.height <= 0:
            return

        source_image = surface.image.convert("RGBA")
        if (surface.width, surface.height) != (rect.width, rect.height):
            resample = getattr(Image, "Resampling", Image).BILINEAR
            source_image = source_image.resize((rect.width, rect.height), resample)

        source_surface = Surface.from_image(source_image, flags=surface.flags)
        frame_surface.blit(source_surface, rect.x, rect.y)

    def _blit_surface_to_swapchain(
        self,
        command_buffer: Any,
        resource: _SurfaceResource,
        rect: Rect,
        swapchain_image: Any,
        filter_mode: int = vk.VK_FILTER_LINEAR,
    ) -> None:
        self._transition_surface_resource_layout(command_buffer, resource, vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
        clipped = self._clip_rect_to_swapchain(rect, resource)
        if clipped is None:
            return

        src_offset, dst_offset, extent = clipped
        blit = vk.VkImageBlit(
            srcSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            srcOffsets=[
                vk.VkOffset3D(x=src_offset[0], y=src_offset[1], z=0),
                vk.VkOffset3D(x=src_offset[0] + extent[0], y=src_offset[1] + extent[1], z=0),
            ],
            dstSubresource=vk.VkImageSubresourceLayers(
                aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                mipLevel=0,
                baseArrayLayer=0,
                layerCount=1,
            ),
            dstOffsets=[
                vk.VkOffset3D(x=dst_offset[0], y=dst_offset[1], z=0),
                vk.VkOffset3D(x=dst_offset[0] + extent[0], y=dst_offset[1] + extent[1], z=0),
            ],
        )
        vk.vkCmdBlitImage(
            command_buffer,
            resource.image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            swapchain_image,
            vk.VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            1,
            [blit],
            filter_mode,
        )

    def _clip_rect_to_swapchain(
        self,
        rect: Rect,
        resource: _SurfaceResource,
    ) -> tuple[tuple[int, int], tuple[int, int], tuple[int, int]] | None:
        dst_left = rect.x
        dst_top = rect.y
        dst_right = rect.x + rect.width
        dst_bottom = rect.y + rect.height

        clip_left = max(0, dst_left)
        clip_top = max(0, dst_top)
        clip_right = min(self.swapchain_extent.width, dst_right)
        clip_bottom = min(self.swapchain_extent.height, dst_bottom)

        if clip_right <= clip_left or clip_bottom <= clip_top:
            return None

        src_left = clip_left - dst_left
        src_top = clip_top - dst_top
        clip_width = clip_right - clip_left
        clip_height = clip_bottom - clip_top

        if rect.width > 0 and rect.height > 0:
            src_left = int(src_left * resource.width / rect.width)
            src_top = int(src_top * resource.height / rect.height)
            clip_width = max(1, int(clip_width * resource.width / rect.width))
            clip_height = max(1, int(clip_height * resource.height / rect.height))

        return (src_left, src_top), (clip_left, clip_top), (clip_width, clip_height)

    def _clip_destination_rect(self, rect: Rect) -> tuple[tuple[int, int], tuple[int, int]] | None:
        dst_left = rect.x
        dst_top = rect.y
        dst_right = rect.x + rect.width
        dst_bottom = rect.y + rect.height

        clip_left = max(0, dst_left)
        clip_top = max(0, dst_top)
        clip_right = min(self.swapchain_extent.width, dst_right)
        clip_bottom = min(self.swapchain_extent.height, dst_bottom)
        if clip_right <= clip_left or clip_bottom <= clip_top:
            return None

        return (clip_left, clip_top), (clip_right - clip_left, clip_bottom - clip_top)

    def _transition_image_layout(
        self,
        command_buffer: Any,
        image: Any,
        old_layout: int,
        new_layout: int,
        src_stage_mask: int,
        dst_stage_mask: int,
        src_access_mask: int,
        dst_access_mask: int,
    ) -> None:
        self._transition_image_layout_with_aspect(
            command_buffer,
            image,
            old_layout,
            new_layout,
            src_stage_mask,
            dst_stage_mask,
            src_access_mask,
            dst_access_mask,
            vk.VK_IMAGE_ASPECT_COLOR_BIT,
        )

    def _transition_image_layout_with_aspect(
        self,
        command_buffer: Any,
        image: Any,
        old_layout: int,
        new_layout: int,
        src_stage_mask: int,
        dst_stage_mask: int,
        src_access_mask: int,
        dst_access_mask: int,
        aspect_mask: int,
    ) -> None:
        barrier = vk.VkImageMemoryBarrier(
            srcAccessMask=src_access_mask,
            dstAccessMask=dst_access_mask,
            oldLayout=old_layout,
            newLayout=new_layout,
            srcQueueFamilyIndex=vk.VK_QUEUE_FAMILY_IGNORED,
            dstQueueFamilyIndex=vk.VK_QUEUE_FAMILY_IGNORED,
            image=image,
            subresourceRange=vk.VkImageSubresourceRange(
                aspectMask=aspect_mask,
                baseMipLevel=0,
                levelCount=1,
                baseArrayLayer=0,
                layerCount=1,
            ),
        )
        vk.vkCmdPipelineBarrier(
            command_buffer,
            src_stage_mask,
            dst_stage_mask,
            0,
            0,
            None,
            0,
            None,
            1,
            [barrier],
        )

    def _get_streamline_vk_requirements(self) -> dict:
        """Init Streamline early and retrieve required Vulkan extensions for DLSS.

        Must be called before vkCreateInstance / vkCreateDevice.
        Returns a dict with 'instance_extensions' and 'device_extensions' lists.
        """
        if self._upscaling.upscaler != Upscaler.DLSS:
            return {}
        try:
            import importlib
            import sys
            repo_root = Path(__file__).resolve().parents[3]
            bin_dir = repo_root / "bin"
            if str(bin_dir) not in sys.path:
                sys.path.insert(0, str(bin_dir))
            native = importlib.import_module("pyvkgame_streamline_native")
            native.init_streamline_early()
            reqs = native.get_dlss_required_vk_extensions()
            if isinstance(reqs, dict):
                return reqs
        except (ImportError, AttributeError, OSError, RuntimeError, TypeError, ValueError):
            pass
        return {}

    def _create_instance(self) -> Any:
        required_extensions = list(glfw.get_required_instance_extensions() or [])
        # Add Streamline/DLSS required instance extensions (if any).
        for ext in self._streamline_vk_reqs.get("instance_extensions", []):
            if ext not in required_extensions:
                required_extensions.append(ext)
        app_info = vk.VkApplicationInfo(
            pApplicationName="PyVkGame",
            applicationVersion=vk.VK_MAKE_VERSION(0, 1, 0),
            pEngineName="PyVkGame",
            engineVersion=vk.VK_MAKE_VERSION(0, 1, 0),
            apiVersion=vk.VK_MAKE_VERSION(1, 2, 0),
        )
        create_info = vk.VkInstanceCreateInfo(
            pApplicationInfo=app_info,
            enabledExtensionCount=len(required_extensions),
            ppEnabledExtensionNames=required_extensions,
        )
        return vk.vkCreateInstance(create_info, None)

    def _create_surface(self) -> int:
        surface = ctypes.c_void_p()
        glfw.create_window_surface(self.instance, self.window.handle, None, ctypes.byref(surface))
        return int(surface.value)

    def _load_instance_functions(self) -> None:
        self._vkGetPhysicalDeviceSurfaceSupportKHR = vk.vkGetInstanceProcAddr(
            self.instance,
            "vkGetPhysicalDeviceSurfaceSupportKHR",
        )
        self._vkGetPhysicalDeviceSurfaceCapabilitiesKHR = vk.vkGetInstanceProcAddr(
            self.instance,
            "vkGetPhysicalDeviceSurfaceCapabilitiesKHR",
        )
        self._vkGetPhysicalDeviceSurfaceFormatsKHR = vk.vkGetInstanceProcAddr(
            self.instance,
            "vkGetPhysicalDeviceSurfaceFormatsKHR",
        )
        self._vkGetPhysicalDeviceSurfacePresentModesKHR = vk.vkGetInstanceProcAddr(
            self.instance,
            "vkGetPhysicalDeviceSurfacePresentModesKHR",
        )
        self._vkDestroySurfaceKHR = vk.vkGetInstanceProcAddr(self.instance, "vkDestroySurfaceKHR")

    def _load_device_functions(self) -> None:
        self._vkCreateSwapchainKHR = vk.vkGetDeviceProcAddr(self.device, "vkCreateSwapchainKHR")
        self._vkGetSwapchainImagesKHR = vk.vkGetDeviceProcAddr(self.device, "vkGetSwapchainImagesKHR")
        self._vkAcquireNextImageKHR = vk.vkGetDeviceProcAddr(self.device, "vkAcquireNextImageKHR")
        self._vkQueuePresentKHR = vk.vkGetDeviceProcAddr(self.device, "vkQueuePresentKHR")
        self._vkDestroySwapchainKHR = vk.vkGetDeviceProcAddr(self.device, "vkDestroySwapchainKHR")

    def _pick_physical_device(self) -> tuple[Any, int, int]:
        for physical_device in vk.vkEnumeratePhysicalDevices(self.instance):
            queue_families = vk.vkGetPhysicalDeviceQueueFamilyProperties(physical_device)
            graphics_family = None
            present_family = None

            for index, queue_family in enumerate(queue_families):
                if queue_family.queueFlags & vk.VK_QUEUE_GRAPHICS_BIT:
                    graphics_family = index

                present_support = self._vkGetPhysicalDeviceSurfaceSupportKHR(
                    physical_device,
                    index,
                    self.surface,
                )
                if present_support:
                    present_family = index

                if graphics_family is not None and present_family is not None:
                    return physical_device, graphics_family, present_family

        raise RuntimeError("No suitable Vulkan physical device found")

    def _create_device(self) -> Any:
        queue_family_indices = [self._graphics_family]
        if self._present_family != self._graphics_family:
            queue_family_indices.append(self._present_family)

        queue_create_infos = []
        for index in queue_family_indices:
            queue_create_infos.append(
                vk.VkDeviceQueueCreateInfo(
                    queueFamilyIndex=index,
                    queueCount=1,
                    pQueuePriorities=[1.0],
                )
            )

        device_extensions = ["VK_KHR_swapchain"]
        # Add Streamline/DLSS required device extensions.
        for ext in self._streamline_vk_reqs.get("device_extensions", []):
            if ext not in device_extensions:
                device_extensions.append(ext)

        # Enable Vulkan 1.2 features required by DLSS (timelineSemaphore, descriptorIndexing,
        # bufferDeviceAddress) via pNext chain on VkDeviceCreateInfo.
        features12_names = self._streamline_vk_reqs.get("features12", [])
        p_next = None
        if features12_names:
            feature_map = {
                "timelineSemaphore": "timelineSemaphore",
                "descriptorIndexing": "descriptorIndexing",
                "bufferDeviceAddress": "bufferDeviceAddress",
                "bufferDeviceAddressCaptureReplay": "bufferDeviceAddressCaptureReplay",
                "bufferDeviceAddressMultiDevice": "bufferDeviceAddressMultiDevice",
            }
            vk12_features = vk.VkPhysicalDeviceVulkan12Features()
            for name in features12_names:
                attr = feature_map.get(name, name)
                if hasattr(vk12_features, attr):
                    setattr(vk12_features, attr, vk.VK_TRUE)
            p_next = vk12_features

        device_create_info = vk.VkDeviceCreateInfo(
            queueCreateInfoCount=len(queue_create_infos),
            pQueueCreateInfos=queue_create_infos,
            enabledExtensionCount=len(device_extensions),
            ppEnabledExtensionNames=device_extensions,
            pNext=p_next,
        )
        return vk.vkCreateDevice(self.physical_device, device_create_info, None)

    def _choose_swapchain_format_and_extent(self) -> tuple[_SwapchainFormat, Any]:
        capabilities = self._vkGetPhysicalDeviceSurfaceCapabilitiesKHR(self.physical_device, self.surface)
        surface_formats = self._vkGetPhysicalDeviceSurfaceFormatsKHR(self.physical_device, self.surface)
        present_modes = self._vkGetPhysicalDeviceSurfacePresentModesKHR(self.physical_device, self.surface)

        chosen_format = surface_formats[0]
        prefer_unorm_for_dlss = self._upscaling.upscaler == Upscaler.DLSS

        preferred_formats: tuple[int, ...]
        if prefer_unorm_for_dlss:
            preferred_formats = (
                getattr(vk, "VK_FORMAT_B8G8R8A8_UNORM", -1),
                getattr(vk, "VK_FORMAT_R8G8B8A8_UNORM", -1),
                getattr(vk, "VK_FORMAT_B8G8R8A8_SRGB", -1),
                getattr(vk, "VK_FORMAT_R8G8B8A8_SRGB", -1),
            )
        else:
            preferred_formats = (
                getattr(vk, "VK_FORMAT_B8G8R8A8_SRGB", -1),
                getattr(vk, "VK_FORMAT_R8G8B8A8_SRGB", -1),
                getattr(vk, "VK_FORMAT_B8G8R8A8_UNORM", -1),
                getattr(vk, "VK_FORMAT_R8G8B8A8_UNORM", -1),
            )

        preferred_colorspaces = (
            getattr(vk, "VK_COLOR_SPACE_SRGB_NONLINEAR_KHR", -1),
        )

        def _supports_dlss_output_chain(image_format: int) -> bool:
            properties = vk.vkGetPhysicalDeviceFormatProperties(self.physical_device, image_format)
            required = (
                vk.VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT
                | vk.VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT
                | vk.VK_FORMAT_FEATURE_BLIT_SRC_BIT
                | vk.VK_FORMAT_FEATURE_BLIT_DST_BIT
            )
            return (properties.optimalTilingFeatures & required) == required

        found_preferred = False
        for preferred_format in preferred_formats:
            for surface_format in surface_formats:
                if surface_format.format != preferred_format:
                    continue
                if surface_format.colorSpace not in preferred_colorspaces:
                    continue
                if prefer_unorm_for_dlss and not _supports_dlss_output_chain(surface_format.format):
                    continue
                chosen_format = surface_format
                found_preferred = True
                break
            if chosen_format.format == preferred_format:
                break

        if prefer_unorm_for_dlss and not found_preferred:
            for preferred_format in preferred_formats:
                for surface_format in surface_formats:
                    if surface_format.format != preferred_format:
                        continue
                    if not _supports_dlss_output_chain(surface_format.format):
                        continue
                    chosen_format = surface_format
                    found_preferred = True
                    break
                if found_preferred:
                    break

        extent = capabilities.currentExtent
        if extent.width == 0xFFFFFFFF:
            width, height = self.window.framebuffer_size()
            width = max(capabilities.minImageExtent.width, min(capabilities.maxImageExtent.width, width))
            height = max(capabilities.minImageExtent.height, min(capabilities.maxImageExtent.height, height))
            extent = vk.VkExtent2D(width=width, height=height)

        self._surface_capabilities = capabilities
        self._surface_formats = surface_formats
        self._present_modes = present_modes
        return _SwapchainFormat(format=chosen_format.format, colorSpace=chosen_format.colorSpace), extent

    def _create_swapchain(self) -> Any:
        capabilities = self._surface_capabilities
        image_count = capabilities.minImageCount + 1
        if capabilities.maxImageCount > 0 and image_count > capabilities.maxImageCount:
            image_count = capabilities.maxImageCount

        sharing_mode = vk.VK_SHARING_MODE_EXCLUSIVE
        queue_family_indices = None
        if self._graphics_family != self._present_family:
            sharing_mode = vk.VK_SHARING_MODE_CONCURRENT
            queue_family_indices = [self._graphics_family, self._present_family]

        vsync_enabled = bool(getattr(self.window, "flags", WindowFlags.NONE) & WindowFlags.VSYNC)
        present_mode = vk.VK_PRESENT_MODE_FIFO_KHR
        if not vsync_enabled:
            # MAILBOX is often effectively refresh-rate capped, while IMMEDIATE can run uncapped.
            if vk.VK_PRESENT_MODE_IMMEDIATE_KHR in self._present_modes:
                present_mode = vk.VK_PRESENT_MODE_IMMEDIATE_KHR
            elif vk.VK_PRESENT_MODE_MAILBOX_KHR in self._present_modes:
                present_mode = vk.VK_PRESENT_MODE_MAILBOX_KHR

        image_usage = vk.VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | vk.VK_IMAGE_USAGE_TRANSFER_DST_BIT
        if capabilities.supportedUsageFlags & vk.VK_IMAGE_USAGE_STORAGE_BIT:
            image_usage |= vk.VK_IMAGE_USAGE_STORAGE_BIT

        create_info = vk.VkSwapchainCreateInfoKHR(
            surface=self.surface,
            minImageCount=image_count,
            imageFormat=self.swapchain_format.format,
            imageColorSpace=self.swapchain_format.colorSpace,
            imageExtent=self.swapchain_extent,
            imageArrayLayers=1,
            imageUsage=image_usage,
            imageSharingMode=sharing_mode,
            queueFamilyIndexCount=0 if queue_family_indices is None else len(queue_family_indices),
            pQueueFamilyIndices=queue_family_indices,
            preTransform=capabilities.currentTransform,
            compositeAlpha=vk.VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
            presentMode=present_mode,
            clipped=vk.VK_TRUE,
            oldSwapchain=None,
        )
        return self._vkCreateSwapchainKHR(self.device, create_info, None)

    def _get_swapchain_images(self) -> list[Any]:
        return self._vkGetSwapchainImagesKHR(self.device, self.swapchain)

    def _create_image_views(self) -> list[Any]:
        image_views: list[Any] = []
        for image in self.swapchain_images:
            create_info = vk.VkImageViewCreateInfo(
                image=image,
                viewType=vk.VK_IMAGE_VIEW_TYPE_2D,
                format=self.swapchain_format.format,
                components=vk.VkComponentMapping(
                    r=vk.VK_COMPONENT_SWIZZLE_IDENTITY,
                    g=vk.VK_COMPONENT_SWIZZLE_IDENTITY,
                    b=vk.VK_COMPONENT_SWIZZLE_IDENTITY,
                    a=vk.VK_COMPONENT_SWIZZLE_IDENTITY,
                ),
                subresourceRange=vk.VkImageSubresourceRange(
                    aspectMask=vk.VK_IMAGE_ASPECT_COLOR_BIT,
                    baseMipLevel=0,
                    levelCount=1,
                    baseArrayLayer=0,
                    layerCount=1,
                ),
            )
            image_views.append(vk.vkCreateImageView(self.device, create_info, None))
        return image_views

    def _create_render_pass(self) -> Any:
        if self._color_sample_count != vk.VK_SAMPLE_COUNT_1_BIT:
            color_attachment = vk.VkAttachmentDescription(
                format=self.swapchain_format.format,
                samples=self._color_sample_count,
                loadOp=vk.VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                storeOp=vk.VK_ATTACHMENT_STORE_OP_DONT_CARE,
                stencilLoadOp=vk.VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                stencilStoreOp=vk.VK_ATTACHMENT_STORE_OP_DONT_CARE,
                initialLayout=vk.VK_IMAGE_LAYOUT_UNDEFINED,
                finalLayout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            )
            resolve_attachment = vk.VkAttachmentDescription(
                format=self.swapchain_format.format,
                samples=vk.VK_SAMPLE_COUNT_1_BIT,
                loadOp=vk.VK_ATTACHMENT_LOAD_OP_LOAD,
                storeOp=vk.VK_ATTACHMENT_STORE_OP_STORE,
                stencilLoadOp=vk.VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                stencilStoreOp=vk.VK_ATTACHMENT_STORE_OP_DONT_CARE,
                initialLayout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                finalLayout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            )
            color_attachment_ref = vk.VkAttachmentReference(
                attachment=0,
                layout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            )
            resolve_attachment_ref = vk.VkAttachmentReference(
                attachment=1,
                layout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            )
            subpass = vk.VkSubpassDescription(
                pipelineBindPoint=vk.VK_PIPELINE_BIND_POINT_GRAPHICS,
                colorAttachmentCount=1,
                pColorAttachments=[color_attachment_ref],
                pResolveAttachments=[resolve_attachment_ref],
            )
            dependency = vk.VkSubpassDependency(
                srcSubpass=vk.VK_SUBPASS_EXTERNAL,
                dstSubpass=0,
                srcStageMask=vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                dstStageMask=vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                srcAccessMask=0,
                dstAccessMask=vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            )
            render_pass_info = vk.VkRenderPassCreateInfo(
                attachmentCount=2,
                pAttachments=[color_attachment, resolve_attachment],
                subpassCount=1,
                pSubpasses=[subpass],
                dependencyCount=1,
                pDependencies=[dependency],
            )
            return vk.vkCreateRenderPass(self.device, render_pass_info, None)

        color_attachment = vk.VkAttachmentDescription(
            format=self.swapchain_format.format,
            samples=vk.VK_SAMPLE_COUNT_1_BIT,
            loadOp=vk.VK_ATTACHMENT_LOAD_OP_LOAD,
            storeOp=vk.VK_ATTACHMENT_STORE_OP_STORE,
            stencilLoadOp=vk.VK_ATTACHMENT_LOAD_OP_DONT_CARE,
            stencilStoreOp=vk.VK_ATTACHMENT_STORE_OP_DONT_CARE,
            initialLayout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            finalLayout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        )
        color_attachment_ref = vk.VkAttachmentReference(
            attachment=0,
            layout=vk.VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        )
        subpass = vk.VkSubpassDescription(
            pipelineBindPoint=vk.VK_PIPELINE_BIND_POINT_GRAPHICS,
            colorAttachmentCount=1,
            pColorAttachments=[color_attachment_ref],
        )
        dependency = vk.VkSubpassDependency(
            srcSubpass=vk.VK_SUBPASS_EXTERNAL,
            dstSubpass=0,
            srcStageMask=vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            dstStageMask=vk.VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            srcAccessMask=0,
            dstAccessMask=vk.VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        )
        render_pass_info = vk.VkRenderPassCreateInfo(
            attachmentCount=1,
            pAttachments=[color_attachment],
            subpassCount=1,
            pSubpasses=[subpass],
            dependencyCount=1,
            pDependencies=[dependency],
        )
        return vk.vkCreateRenderPass(self.device, render_pass_info, None)

    def _create_framebuffers(self) -> list[Any]:
        framebuffers: list[Any] = []
        for image_view in self.swapchain_image_views:
            attachments = [image_view]
            if self._color_sample_count != vk.VK_SAMPLE_COUNT_1_BIT:
                attachments = [self._msaa_color_image_view, image_view]
            framebuffer_info = vk.VkFramebufferCreateInfo(
                renderPass=self.render_pass,
                attachmentCount=len(attachments),
                pAttachments=attachments,
                width=self.swapchain_extent.width,
                height=self.swapchain_extent.height,
                layers=1,
            )
            framebuffers.append(vk.vkCreateFramebuffer(self.device, framebuffer_info, None))
        return framebuffers

    def _create_command_pool(self) -> Any:
        pool_info = vk.VkCommandPoolCreateInfo(
            flags=vk.VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
            queueFamilyIndex=self._graphics_family,
        )
        return vk.vkCreateCommandPool(self.device, pool_info, None)

    def _allocate_command_buffers(self) -> list[Any]:
        alloc_info = vk.VkCommandBufferAllocateInfo(
            commandPool=self.command_pool,
            level=vk.VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            commandBufferCount=len(self.framebuffers),
        )
        return vk.vkAllocateCommandBuffers(self.device, alloc_info)

    def _create_semaphore(self) -> Any:
        return vk.vkCreateSemaphore(self.device, vk.VkSemaphoreCreateInfo(), None)

    def _create_fence(self) -> Any:
        return vk.vkCreateFence(
            self.device,
            vk.VkFenceCreateInfo(flags=vk.VK_FENCE_CREATE_SIGNALED_BIT),
            None,
        )

    def _record_clear_command_buffer(self, command_buffer: Any) -> None:
        clear_color = vk.VkClearColorValue(
            float32=[
                self._clear_color[0] / 255.0,
                self._clear_color[1] / 255.0,
                self._clear_color[2] / 255.0,
                self._clear_color[3] / 255.0,
            ]
        )
        clear_value = vk.VkClearValue(color=clear_color)
        begin_info = vk.VkCommandBufferBeginInfo()
        vk.vkBeginCommandBuffer(command_buffer, begin_info)

        render_pass_begin = vk.VkRenderPassBeginInfo(
            renderPass=self.render_pass,
            framebuffer=self.framebuffers[self._current_image_index],
            renderArea=vk.VkRect2D(
                offset=vk.VkOffset2D(x=0, y=0),
                extent=self.swapchain_extent,
            ),
            clearValueCount=1,
            pClearValues=[clear_value],
        )
        vk.vkCmdBeginRenderPass(command_buffer, render_pass_begin, vk.VK_SUBPASS_CONTENTS_INLINE)
        vk.vkCmdEndRenderPass(command_buffer)
        vk.vkEndCommandBuffer(command_buffer)
