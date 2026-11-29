#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

#include <vulkan/vulkan_core.h>

namespace pvk {

/// NVIDIA Reflex low-latency mode.
enum class ReflexMode : std::uint8_t {
    Off,         ///< Latency markers only (PC Latency stats still work).
    LowLatency,  ///< Reflex sleeps the CPU so frames don't queue up in front of the GPU.
    Boost,       ///< LowLatency + keeps GPU clocks up when the CPU is the bottleneck.
};

/// Reflex / PC Latency markers, in frame order.
enum class LatencyMarker : std::uint8_t {
    SimulationStart,
    SimulationEnd,
    RenderSubmitStart,
    RenderSubmitEnd,
    PresentStart,
    PresentEnd,
};

/// DLSS Super Resolution modes, named after their usual scale factor.
enum class DlssQuality : std::uint8_t {
    UltraPerformance,  ///< 3.0×
    Performance,       ///< 2.0×
    Balanced,          ///< ~1.72×
    Quality,           ///< 1.5×
    Dlaa,              ///< 1.0× (anti-aliasing only)
};

/// Usual output/input scale of a DLSS mode (DLAA = 1).
float dlss_scale_factor(DlssQuality quality) noexcept;
/// The mode whose scale factor is closest to `output / input` (ratios below 1 → DLAA).
DlssQuality dlss_quality_for_ratio(float ratio) noexcept;
/// Lower-case name ("quality", "dlaa", ...).
const char* dlss_quality_name(DlssQuality quality) noexcept;

/// What a Streamline runtime folder contains (no DLL is loaded to answer this).
struct StreamlineRuntimeInfo {
    bool compiled = false;    ///< built with the Streamline SDK headers
    std::string sdk_version;  ///< headers version, e.g. "2.14.16" ("" when not compiled)
    std::string runtime_dir;  ///< folder holding sl.interposer.dll ("" when not found)
    std::vector<std::pair<std::string, bool>> files;  ///< DLL name → present
    bool core = false;    ///< sl.interposer.dll + sl.common.dll
    bool reflex = false;  ///< core + sl.reflex.dll + sl.pcl.dll
    bool dlss = false;    ///< core + sl.dlss.dll + nvngx_dlss.dll
};

/// Extra folders searched for the Streamline runtime, after PYVKGAME_STREAMLINE_DIR and
/// before the SDK folder given at build time (PYVKGAME_STREAMLINE_SDK).
void streamline_set_search_paths(std::vector<std::filesystem::path> paths);
StreamlineRuntimeInfo streamline_runtime_info();

/// Latest Reflex latency report, in milliseconds (all zero when unavailable).
struct LatencyReport {
    bool available = false;
    std::uint64_t frame_id = 0;
    double simulation_ms = 0.0;
    double render_submit_ms = 0.0;
    double present_ms = 0.0;
    double driver_ms = 0.0;
    double os_queue_ms = 0.0;
    double gpu_render_ms = 0.0;
    double gpu_frame_ms = 0.0;
    double total_ms = 0.0;  ///< simulation start → GPU render end (PC latency without input)
};

/// One image handed to DLSS.
struct DlssImage {
    VkImage image = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkImageUsageFlags usage = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct DlssInputs {
    DlssImage color;   ///< input colour (render resolution)
    DlssImage depth;   ///< depth (render resolution)
    DlssImage motion;  ///< motion vectors in render pixels, current → previous position
    DlssImage output;  ///< upscaled colour (output resolution), storage-capable
    DlssQuality quality = DlssQuality::Quality;
    bool reset = false;  ///< drop the history (first frame, cut, resize)
};

/// Process-wide NVIDIA Streamline state (slInit is global, like volk).
///
/// Order of use: initialize() before vkCreateInstance (its vkGetInstanceProcAddr must be
/// given to volk), device_created() after vkCreateDevice, shutdown() before vkDestroyDevice.
/// Every call is a no-op returning false when PyVkGame was built without the SDK.
class Streamline {
public:
    static Streamline& instance();

    /// Load sl.interposer.dll and call slInit. Returns the interposer's vkGetInstanceProcAddr,
    /// or nullptr (see last_error()).
    PFN_vkGetInstanceProcAddr initialize();
    /// Query feature support for the device in use and fetch feature functions.
    void device_created(VkPhysicalDevice physical_device);
    /// slShutdown. The interposer DLL stays loaded (a later initialize() reuses it).
    void shutdown() noexcept;

    [[nodiscard]] bool initialized() const noexcept { return initialized_; }
    [[nodiscard]] bool reflex_supported() const noexcept { return reflex_supported_; }
    [[nodiscard]] bool dlss_supported() const noexcept { return dlss_supported_; }
    [[nodiscard]] const std::string& last_error() const noexcept { return last_error_; }

    // ---- per frame -------------------------------------------------------------------
    /// Start a new Streamline frame (frame token for markers, sleep and DLSS).
    void new_frame(std::uint64_t frame_index);
    [[nodiscard]] bool has_frame() const noexcept { return token_ != nullptr; }
    void marker(LatencyMarker marker);
    /// Reflex sleep: waits so the CPU starts the frame just in time for the GPU.
    void reflex_sleep();
    bool set_reflex_options(ReflexMode mode, std::uint32_t frame_limit_us);
    [[nodiscard]] LatencyReport latency_report();
    /// Reflex reports low-latency mode as available on this device/driver.
    [[nodiscard]] bool reflex_low_latency_available();

    // ---- DLSS ------------------------------------------------------------------------
    /// Optimal render size and the accepted range for `quality` at the given output size.
    struct RenderSize {
        std::uint32_t width = 0, height = 0;
        std::uint32_t min_width = 0, min_height = 0;
        std::uint32_t max_width = 0, max_height = 0;
    };
    bool dlss_render_size(DlssQuality quality, std::uint32_t output_width,
                          std::uint32_t output_height, RenderSize& out);
    /// Tag the images and record DLSS into `cmd` (it binds its own pipelines).
    bool dlss_evaluate(VkCommandBuffer cmd, const DlssInputs& inputs);
    /// Release DLSS resources (resize, renderer closing).
    void dlss_free() noexcept;

private:
    Streamline() = default;
    void fail(std::string message);

    void* module_ = nullptr;  // HMODULE of sl.interposer.dll
    struct Api;
    Api* api_ = nullptr;
    const void* token_ = nullptr;  // sl::FrameToken*
    bool initialized_ = false;
    bool reflex_requested_ = false;  ///< plugins passed to slInit
    bool dlss_requested_ = false;
    bool reflex_supported_ = false;
    bool dlss_supported_ = false;
    bool dlss_allocated_ = false;
    std::uint32_t options_width_ = 0, options_height_ = 0;
    int options_mode_ = -1;
    std::string last_error_;
};

}  // namespace pvk
