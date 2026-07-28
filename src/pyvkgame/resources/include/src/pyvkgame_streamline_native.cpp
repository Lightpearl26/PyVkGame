#include <pybind11/pybind11.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#endif

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>
#include <cctype>

#include "sl.h"
#include "sl_dlss.h"

struct StreamlineVulkanInfo : public sl::BaseStructure {
    StreamlineVulkanInfo()
        : sl::BaseStructure(
            sl::StructType({ 0x0eed6fd5, 0x82cd, 0x43a9, { 0xbd, 0xb5, 0x47, 0xa5, 0xba, 0x2f, 0x45, 0xd6 } }),
            sl::kStructVersion3) {}
    void* device{};
    void* instance{};
    void* physicalDevice{};
    uint32_t computeQueueIndex{};
    uint32_t computeQueueFamily{};
    uint32_t graphicsQueueIndex{};
    uint32_t graphicsQueueFamily{};
    uint32_t opticalFlowQueueIndex{};
    uint32_t opticalFlowQueueFamily{};
    bool useNativeOpticalFlowMode{};
    uint32_t computeQueueCreateFlags{};
    uint32_t graphicsQueueCreateFlags{};
    uint32_t opticalFlowQueueCreateFlags{};
};

using PFun_slSetVulkanInfo = sl::Result(const StreamlineVulkanInfo& info);

namespace py = pybind11;

namespace {

struct StreamlineState {
#ifdef _WIN32
    HMODULE interposer = nullptr;
#endif
    std::filesystem::path plugin_bin;
    bool init_attempted = false;
    bool initialized = false;
    bool vulkan_info_initialized = false;
    bool dlss_supported = false;
    bool dlss_history_initialized = false;
    bool resources_allocated = false;
    uint32_t allocated_internal_width = 0;
    uint32_t allocated_internal_height = 0;
    uint32_t allocated_output_width = 0;
    uint32_t allocated_output_height = 0;
    std::string allocated_quality;
    uint64_t evaluate_calls = 0;
    uint64_t evaluate_success = 0;
    int last_allocate_result = -999;
    int last_set_constants_result = -999;
    int last_set_tag_result = -999;
    int last_evaluate_result = -999;
    int last_set_vulkan_info_result = -999;
    std::string configured_quality = "quality";
    float configured_sharpness = 0.0f;
    std::string last_error;
    PFun_slInit* sl_init = nullptr;
    PFun_slShutdown* sl_shutdown = nullptr;
    PFun_slIsFeatureSupported* sl_is_feature_supported = nullptr;
    PFun_slIsFeatureLoaded* sl_is_feature_loaded = nullptr;
    PFun_slGetFeatureFunction* sl_get_feature_function = nullptr;
    PFun_slGetFeatureRequirements* sl_get_feature_requirements = nullptr;
    PFun_slSetVulkanInfo* sl_set_vulkan_info = nullptr;
    PFun_slGetNewFrameToken* sl_get_new_frame_token = nullptr;
    PFun_slSetConstants* sl_set_constants = nullptr;
    PFun_slSetTagForFrame* sl_set_tag_for_frame = nullptr;
    PFun_slEvaluateFeature* sl_evaluate_feature = nullptr;
    PFun_slAllocateResources* sl_allocate_resources = nullptr;
    PFun_slDLSSSetOptions* sl_dlss_set_options = nullptr;
    sl::FrameToken* frame_token = nullptr;
};

StreamlineState g_state;
std::mutex g_state_mutex;

bool has_required_vulkan_resources(const py::dict& vulkan_resources) {
    return vulkan_resources.contains("device") &&
           vulkan_resources.contains("color_image") &&
           vulkan_resources.contains("depth_image") &&
           vulkan_resources.contains("motion_image");
}

bool file_exists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::exists(p, ec) && !ec;
}

void set_error(const std::string& msg) {
    g_state.last_error = msg;
}

std::wstring to_wide(const std::filesystem::path& p) {
    return p.wstring();
}

std::filesystem::path resolve_streamline_bin() {
#ifdef _WIN32
    const char* sdkBin = std::getenv("PYVKGAME_STREAMLINE_SDK_BIN");
    if (sdkBin != nullptr && sdkBin[0] != '\0') {
        const std::filesystem::path base(sdkBin);
        const auto interposer = base / "sl.interposer.dll";
        const auto common = base / "sl.common.dll";
        if (file_exists(interposer) && file_exists(common)) {
            return base;
        }
    }

    const std::vector<std::filesystem::path> candidates = {
        std::filesystem::current_path() / "bin",
        std::filesystem::current_path() / "native" / "streamline_runtime" / "bin",
        std::filesystem::current_path() / "Streamline-main" / "bin" / "x64",
        std::filesystem::current_path() / "Streamline-main" / "bin",
    };
    for (const auto& path : candidates) {
        if (file_exists(path / "sl.interposer.dll") && file_exists(path / "sl.common.dll")) {
            return path;
        }
    }
#endif
    return {};
}

bool bind_symbol(HMODULE module, const char* name, FARPROC* outProc) {
    *outProc = ::GetProcAddress(module, name);
    return *outProc != nullptr;
}

bool ensure_streamline_initialized();
bool as_handle(const py::object& value, std::uintptr_t& out_handle);

bool ensure_interposer_loaded() {
#ifdef _WIN32
    if (g_state.interposer != nullptr) {
        return true;
    }

    g_state.plugin_bin = resolve_streamline_bin();
    if (g_state.plugin_bin.empty()) {
        set_error("Streamline runtime DLLs not found");
        return false;
    }

    const std::filesystem::path interposerPath = g_state.plugin_bin / "sl.interposer.dll";
    const std::wstring interposerWide = to_wide(interposerPath);
    HMODULE module = ::LoadLibraryW(interposerWide.c_str());
    if (module == nullptr) {
        set_error("Failed to load sl.interposer.dll");
        return false;
    }

    FARPROC pInit = nullptr;
    FARPROC pShutdown = nullptr;
    FARPROC pIsSupported = nullptr;
    FARPROC pIsLoaded = nullptr;
    FARPROC pGetFeatureFn = nullptr;
    FARPROC pSetVulkanInfo = nullptr;
    FARPROC pGetNewFrameToken = nullptr;
    FARPROC pSetConstants = nullptr;
    FARPROC pSetTagForFrame = nullptr;
    FARPROC pEvaluateFeature = nullptr;
    FARPROC pAllocateResources = nullptr;
    FARPROC pGetFeatureRequirements = nullptr;
    if (!bind_symbol(module, "slInit", &pInit) ||
        !bind_symbol(module, "slShutdown", &pShutdown) ||
        !bind_symbol(module, "slIsFeatureSupported", &pIsSupported) ||
        !bind_symbol(module, "slIsFeatureLoaded", &pIsLoaded) ||
        !bind_symbol(module, "slGetFeatureFunction", &pGetFeatureFn) ||
        !bind_symbol(module, "slSetVulkanInfo", &pSetVulkanInfo) ||
        !bind_symbol(module, "slGetNewFrameToken", &pGetNewFrameToken) ||
        !bind_symbol(module, "slSetConstants", &pSetConstants) ||
        !bind_symbol(module, "slSetTagForFrame", &pSetTagForFrame) ||
        !bind_symbol(module, "slEvaluateFeature", &pEvaluateFeature) ||
        !bind_symbol(module, "slAllocateResources", &pAllocateResources)) {
        ::FreeLibrary(module);
        set_error("Missing required Streamline exports");
        return false;
    }
    // Optional — not fatal if missing in older builds
    bind_symbol(module, "slGetFeatureRequirements", &pGetFeatureRequirements);

    g_state.interposer = module;
    g_state.sl_init = reinterpret_cast<PFun_slInit*>(pInit);
    g_state.sl_shutdown = reinterpret_cast<PFun_slShutdown*>(pShutdown);
    g_state.sl_is_feature_supported = reinterpret_cast<PFun_slIsFeatureSupported*>(pIsSupported);
    g_state.sl_is_feature_loaded = reinterpret_cast<PFun_slIsFeatureLoaded*>(pIsLoaded);
    g_state.sl_get_feature_function = reinterpret_cast<PFun_slGetFeatureFunction*>(pGetFeatureFn);
    g_state.sl_set_vulkan_info = reinterpret_cast<PFun_slSetVulkanInfo*>(pSetVulkanInfo);
    g_state.sl_get_new_frame_token = reinterpret_cast<PFun_slGetNewFrameToken*>(pGetNewFrameToken);
    g_state.sl_set_constants = reinterpret_cast<PFun_slSetConstants*>(pSetConstants);
    g_state.sl_set_tag_for_frame = reinterpret_cast<PFun_slSetTagForFrame*>(pSetTagForFrame);
    g_state.sl_evaluate_feature = reinterpret_cast<PFun_slEvaluateFeature*>(pEvaluateFeature);
    g_state.sl_allocate_resources = reinterpret_cast<PFun_slAllocateResources*>(pAllocateResources);
    g_state.sl_get_feature_requirements = reinterpret_cast<PFun_slGetFeatureRequirements*>(pGetFeatureRequirements);
    return true;
#else
    set_error("Streamline native bridge currently supports Windows only");
    return false;
#endif
}

bool ensure_vulkan_info_initialized(const py::dict& resources) {
    if (g_state.vulkan_info_initialized) {
        return true;
    }
    if (!ensure_streamline_initialized()) {
        return false;
    }
    if (g_state.sl_set_vulkan_info == nullptr) {
        set_error("slSetVulkanInfo export unavailable");
        return false;
    }

    if (!resources.contains("instance") || !resources.contains("physical_device") || !resources.contains("device")) {
        set_error("Vulkan handles missing for Streamline init");
        return false;
    }

    std::uintptr_t instance_handle = 0;
    std::uintptr_t physical_device_handle = 0;
    std::uintptr_t device_handle = 0;
    if (!as_handle(resources["instance"], instance_handle) ||
        !as_handle(resources["physical_device"], physical_device_handle) ||
        !as_handle(resources["device"], device_handle)) {
        set_error("Unable to decode Vulkan init handles");
        return false;
    }

    StreamlineVulkanInfo info{};
    info.instance = reinterpret_cast<void*>(instance_handle);
    info.physicalDevice = reinterpret_cast<void*>(physical_device_handle);
    info.device = reinterpret_cast<void*>(device_handle);
    const uint32_t queue_index = resources.contains("graphics_queue_index") ? resources["graphics_queue_index"].cast<uint32_t>() : 0U;
    const uint32_t queue_family = resources.contains("graphics_queue_family") ? resources["graphics_queue_family"].cast<uint32_t>() : 0U;
    info.computeQueueIndex = queue_index;
    info.computeQueueFamily = queue_family;
    info.graphicsQueueIndex = queue_index;
    info.graphicsQueueFamily = queue_family;
    info.opticalFlowQueueIndex = queue_index;
    info.opticalFlowQueueFamily = queue_family;
    info.useNativeOpticalFlowMode = false;

    const sl::Result setRes = g_state.sl_set_vulkan_info(info);
    g_state.last_set_vulkan_info_result = static_cast<int>(setRes);
    if (setRes != sl::Result::eOk) {
        set_error("slSetVulkanInfo failed (code=" + std::to_string(static_cast<int>(setRes)) + ")");
        return false;
    }

    g_state.vulkan_info_initialized = true;
    return true;
}

// Returns required Vulkan instance/device extensions + Vulkan 1.2 feature names for DLSS.
// Must be called AFTER slInit (ensure_streamline_initialized) but BEFORE vkCreateInstance/vkCreateDevice.
py::dict get_dlss_required_vk_extensions() {
    py::list instance_ext_list;
    py::list device_ext_list;
    py::list features12_list;
    py::list features13_list;

    if (!ensure_streamline_initialized()) {
        py::dict result;
        result["instance_extensions"] = instance_ext_list;
        result["device_extensions"] = device_ext_list;
        result["features12"] = features12_list;
        result["features13"] = features13_list;
        result["error"] = g_state.last_error;
        return result;
    }

    if (g_state.sl_get_feature_requirements != nullptr) {
        sl::FeatureRequirements reqs{};
        const sl::Result reqRes = g_state.sl_get_feature_requirements(sl::kFeatureDLSS, reqs);
        if (reqRes == sl::Result::eOk) {
            for (uint32_t i = 0; i < reqs.vkNumInstanceExtensions; ++i) {
                if (reqs.vkInstanceExtensions[i] != nullptr) {
                    instance_ext_list.append(std::string(reqs.vkInstanceExtensions[i]));
                }
            }
            for (uint32_t i = 0; i < reqs.vkNumDeviceExtensions; ++i) {
                if (reqs.vkDeviceExtensions[i] != nullptr) {
                    device_ext_list.append(std::string(reqs.vkDeviceExtensions[i]));
                }
            }
            for (uint32_t i = 0; i < reqs.vkNumFeatures12; ++i) {
                if (reqs.vkFeatures12[i] != nullptr) {
                    features12_list.append(std::string(reqs.vkFeatures12[i]));
                }
            }
            for (uint32_t i = 0; i < reqs.vkNumFeatures13; ++i) {
                if (reqs.vkFeatures13[i] != nullptr) {
                    features13_list.append(std::string(reqs.vkFeatures13[i]));
                }
            }
        }
    }

    py::dict result;
    result["instance_extensions"] = instance_ext_list;
    result["device_extensions"] = device_ext_list;
    result["features12"] = features12_list;
    result["features13"] = features13_list;
    result["error"] = std::string{};
    return result;
}

// Expose Streamline early init so Python can call it before creating the Vulkan device.
bool init_streamline_early() {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    return ensure_streamline_initialized();
}

sl::DLSSMode map_quality_to_mode(const std::string& quality) {
    if (quality == "performance") {
        return sl::DLSSMode::eMaxPerformance;
    }
    if (quality == "balanced") {
        return sl::DLSSMode::eBalanced;
    }
    if (quality == "ultra_performance") {
        // Some runtime/GPU combinations are unstable in ultra performance.
        return sl::DLSSMode::eMaxPerformance;
    }
    if (quality == "ultra_quality") {
        return sl::DLSSMode::eUltraQuality;
    }
    if (quality == "dlaa") {
        return sl::DLSSMode::eDLAA;
    }
    return sl::DLSSMode::eMaxQuality;
}

bool ensure_streamline_initialized() {
    if (g_state.initialized) {
        return true;
    }
    if (g_state.init_attempted) {
        return false;
    }

    g_state.init_attempted = true;
    if (!ensure_interposer_loaded()) {
        return false;
    }

    sl::Feature featuresToLoad[] = {sl::kFeatureDLSS};
    const std::wstring pluginPath = to_wide(g_state.plugin_bin);
    const wchar_t* pluginPaths[] = {pluginPath.c_str()};

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = sl::LogLevel::eDefault;
    pref.pathsToPlugins = pluginPaths;
    pref.numPathsToPlugins = 1;
    static const std::wstring logPath = (std::filesystem::current_path() / "gpu_dumps" / "sl_logs").wstring();
    pref.pathToLogsAndData = logPath.c_str();
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking
               | sl::PreferenceFlags::eUseManualHooking
               | sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad = featuresToLoad;
    pref.numFeaturesToLoad = 1;
    pref.applicationId = 0;
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = "1.0.0";
    // NGX requires a 32-char hex project ID (no runs of 4+ identical chars).
    pref.projectId = "8F3C7A1E9B4D2F6A5C0E8B3D7F1A4C9E";
    pref.renderAPI = sl::RenderAPI::eVulkan;

    const sl::Result initRes = g_state.sl_init(pref, sl::kSDKVersion);
    if (initRes != sl::Result::eOk) {
        set_error("slInit failed");
        return false;
    }

    sl::AdapterInfo adapterInfo{};
    const sl::Result supportRes = g_state.sl_is_feature_supported(sl::kFeatureDLSS, adapterInfo);
    g_state.dlss_supported = (supportRes == sl::Result::eOk);
    g_state.initialized = true;

    if (!g_state.dlss_supported) {
        set_error("DLSS feature not supported by Streamline runtime");
    } else {
        g_state.last_error.clear();
    }

    return true;
}

sl::FrameToken* ensure_frame_token(uint32_t frame_index) {
    if (g_state.sl_get_new_frame_token == nullptr) {
        return nullptr;
    }
    sl::FrameToken* new_token = nullptr;
    const uint32_t* frame_index_ptr = nullptr;
    (void)frame_index;
    if (g_state.sl_get_new_frame_token(new_token, frame_index_ptr) != sl::Result::eOk) {
        set_error("slGetNewFrameToken failed");
        return nullptr;
    }
    g_state.frame_token = new_token;
    return g_state.frame_token;
}

void release_frame_token() {
    if (g_state.frame_token != nullptr) {
        g_state.frame_token = nullptr;
    }
}

bool as_handle(const py::object& value, std::uintptr_t& out_handle) {
    try {
        out_handle = value.cast<std::uintptr_t>();
        return true;
    } catch (const py::cast_error&) {
    }

    try {
        const std::string text = py::str(value).cast<std::string>();
        const std::size_t hex_pos = text.find("0x");
        if (hex_pos == std::string::npos) {
            return false;
        }

        std::size_t end_pos = hex_pos + 2;
        while (end_pos < text.size() && std::isxdigit(static_cast<unsigned char>(text[end_pos])) != 0) {
            ++end_pos;
        }
        if (end_pos <= hex_pos + 2) {
            return false;
        }

        out_handle = static_cast<std::uintptr_t>(std::stoull(text.substr(hex_pos + 2, end_pos - (hex_pos + 2)), nullptr, 16));
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

bool run_dlss_evaluate(const py::dict& frame_payload) {
    if (!g_state.initialized || !g_state.dlss_supported) {
        return false;
    }
    if (g_state.sl_set_constants == nullptr || g_state.sl_evaluate_feature == nullptr) {
        set_error("Streamline evaluation exports unavailable");
        return false;
    }

    if (!frame_payload.contains("resources")) {
        set_error("Frame payload missing resources");
        return false;
    }

    g_state.evaluate_calls += 1;

    const py::dict resources = frame_payload["resources"].cast<py::dict>();
    if (!ensure_vulkan_info_initialized(resources)) {
        return false;
    }

    std::uintptr_t command_buffer_handle = 0;
    if (!resources.contains("command_buffer") || !as_handle(resources["command_buffer"], command_buffer_handle)) {
        set_error("Command buffer handle missing or invalid");
        return false;
    }

    std::uintptr_t input_color_handle = 0;
    std::uintptr_t output_color_handle = 0;
    std::uintptr_t depth_handle = 0;
    std::uintptr_t motion_handle = 0;
    std::uintptr_t input_color_view_handle = 0;
    std::uintptr_t output_color_view_handle = 0;
    std::uintptr_t depth_view_handle = 0;
    std::uintptr_t motion_view_handle = 0;

    const bool has_explicit_output =
        resources.contains("output_image") &&
        resources.contains("output_image_view") &&
        resources.contains("output_layout");

    if (!as_handle(resources["color_image"], input_color_handle) ||
        !(has_explicit_output
            ? as_handle(resources["output_image"], output_color_handle)
            : as_handle(resources["swapchain_image"], output_color_handle)) ||
        !as_handle(resources["depth_image"], depth_handle) ||
        !as_handle(resources["motion_image"], motion_handle) ||
        !as_handle(resources["color_image_view"], input_color_view_handle) ||
        !(has_explicit_output
            ? as_handle(resources["output_image_view"], output_color_view_handle)
            : as_handle(resources["swapchain_image_view"], output_color_view_handle)) ||
        !as_handle(resources["depth_image_view"], depth_view_handle) ||
        !as_handle(resources["motion_image_view"], motion_view_handle)) {
        set_error("One or more required Vulkan resource handles are missing");
        return false;
    }

    const uint32_t internal_width = frame_payload["internal_width"].cast<uint32_t>();
    const uint32_t internal_height = frame_payload["internal_height"].cast<uint32_t>();
    const uint32_t output_width = frame_payload["output_width"].cast<uint32_t>();
    const uint32_t output_height = frame_payload["output_height"].cast<uint32_t>();
    const uint32_t frame_index = frame_payload["frame_index"].cast<uint32_t>();

    auto make_identity_matrix = []() {
        sl::float4x4 matrix{};
        matrix.row[0] = sl::float4(1.0f, 0.0f, 0.0f, 0.0f);
        matrix.row[1] = sl::float4(0.0f, 1.0f, 0.0f, 0.0f);
        matrix.row[2] = sl::float4(0.0f, 0.0f, 1.0f, 0.0f);
        matrix.row[3] = sl::float4(0.0f, 0.0f, 0.0f, 1.0f);
        return matrix;
    };

    sl::Constants constants{};
    constants.jitterOffset = {0.0f, 0.0f};
    constants.mvecScale = {internal_width > 0 ? 1.0f / static_cast<float>(internal_width) : 1.0f,
                           internal_height > 0 ? 1.0f / static_cast<float>(internal_height) : 1.0f};
    constants.cameraViewToClip = make_identity_matrix();
    constants.clipToCameraView = constants.cameraViewToClip;
    constants.clipToLensClip = constants.cameraViewToClip;
    constants.clipToPrevClip = constants.cameraViewToClip;
    constants.prevClipToClip = constants.cameraViewToClip;
    constants.cameraPos = {0.0f, 0.0f, 0.0f};
    constants.cameraUp = {0.0f, 1.0f, 0.0f};
    constants.cameraRight = {1.0f, 0.0f, 0.0f};
    constants.cameraFwd = {0.0f, 0.0f, -1.0f};
    constants.cameraNear = 0.1f;
    constants.cameraFar = 10000.0f;
    constants.cameraFOV = 1.0f;
    constants.cameraAspectRatio = output_height > 0 ? static_cast<float>(output_width) / static_cast<float>(output_height) : 1.0f;
    // Our motion buffer is currently cleared to zero each frame; zero must remain a valid vector.
    constants.motionVectorsInvalidValue = 2.0f;
    constants.depthInverted = sl::eFalse;
    constants.cameraMotionIncluded = sl::eFalse;
    constants.motionVectors3D = sl::eFalse;
    // On ne force le reset que si l'historique n'est pas initialisé OU si la taille/qualité a changé (must_reallocate)
    bool must_reset = !g_state.dlss_history_initialized || frame_index == 0;
    const bool must_reallocate =
        !g_state.resources_allocated ||
        g_state.allocated_internal_width != internal_width ||
        g_state.allocated_internal_height != internal_height ||
        g_state.allocated_output_width != output_width ||
        g_state.allocated_output_height != output_height ||
        g_state.allocated_quality != g_state.configured_quality;
    if (must_reallocate) {
        must_reset = true;
    }
    constants.reset = must_reset ? sl::eTrue : sl::eFalse;
    if (constants.reset == sl::eTrue) {
        set_error("DLSS history reset (init ou reallocation)");
    }
    constants.orthographicProjection = sl::eFalse;
    constants.motionVectorsDilated = sl::eFalse;
    constants.motionVectorsJittered = sl::eFalse;

    sl::ViewportHandle viewport(0u);
    sl::FrameToken* frame_token = ensure_frame_token(frame_index);
    if (frame_token == nullptr) {
        return false;
    }

    const bool must_reallocate =
        !g_state.resources_allocated ||
        g_state.allocated_internal_width != internal_width ||
        g_state.allocated_internal_height != internal_height ||
        g_state.allocated_output_width != output_width ||
        g_state.allocated_output_height != output_height ||
        g_state.allocated_quality != g_state.configured_quality;

    // Some Streamline DLSS builds reject explicit slAllocateResources in this integration path.
    // Keep local allocation tracking without calling the API to avoid poisoning DLSS state.
    if (must_reallocate) {
        g_state.last_allocate_result = static_cast<int>(sl::Result::eOk);
        g_state.resources_allocated = true;
        g_state.allocated_internal_width = internal_width;
        g_state.allocated_internal_height = internal_height;
        g_state.allocated_output_width = output_width;
        g_state.allocated_output_height = output_height;
        g_state.allocated_quality = g_state.configured_quality;
    }

    const sl::Result setConstantsRes = g_state.sl_set_constants(constants, *frame_token, viewport);
    g_state.last_set_constants_result = static_cast<int>(setConstantsRes);
    if (setConstantsRes != sl::Result::eOk) {
        set_error("slSetConstants failed");
        return false;
    }

    sl::Resource input_color(sl::ResourceType::eTex2d,
                             reinterpret_cast<void*>(input_color_handle),
                             nullptr,
                             reinterpret_cast<void*>(input_color_view_handle),
                             resources["color_layout"].cast<uint32_t>());
    input_color.width = internal_width;
    input_color.height = internal_height;
    input_color.nativeFormat = resources["color_format"].cast<uint32_t>();

    sl::Resource output_color(sl::ResourceType::eTex2d,
                              reinterpret_cast<void*>(output_color_handle),
                              nullptr,
                              reinterpret_cast<void*>(output_color_view_handle),
                              (has_explicit_output ? resources["output_layout"] : resources["swapchain_layout"]).cast<uint32_t>());
    output_color.width = output_width;
    output_color.height = output_height;
    output_color.nativeFormat = has_explicit_output
        ? resources["output_format"].cast<uint32_t>()
        : (resources.contains("swapchain_format")
        ? resources["swapchain_format"].cast<uint32_t>()
        : resources["color_format"].cast<uint32_t>());

    sl::Resource depth(sl::ResourceType::eTex2d,
                       reinterpret_cast<void*>(depth_handle),
                       nullptr,
                       reinterpret_cast<void*>(depth_view_handle),
                       resources["depth_layout"].cast<uint32_t>());
    depth.width = internal_width;
    depth.height = internal_height;
    depth.nativeFormat = resources["depth_format"].cast<uint32_t>();

    sl::Resource motion(sl::ResourceType::eTex2d,
                        reinterpret_cast<void*>(motion_handle),
                        nullptr,
                        reinterpret_cast<void*>(motion_view_handle),
                        resources["motion_layout"].cast<uint32_t>());
    motion.width = internal_width;
    motion.height = internal_height;
    motion.nativeFormat = resources["motion_format"].cast<uint32_t>();

    sl::Extent input_extent{0, 0, internal_width, internal_height};
    sl::Extent output_extent{0, 0, output_width, output_height};
    sl::ResourceTag input_color_tag(&input_color, sl::kBufferTypeScalingInputColor, sl::eValidUntilEvaluate, &input_extent);
    sl::ResourceTag output_color_tag(&output_color, sl::kBufferTypeScalingOutputColor, sl::eValidUntilEvaluate, &output_extent);
    sl::ResourceTag depth_tag(&depth, sl::kBufferTypeDepth, sl::eValidUntilEvaluate, &input_extent);
    sl::ResourceTag motion_tag(&motion, sl::kBufferTypeMotionVectors, sl::eValidUntilEvaluate, &input_extent);

    sl::ResourceTag tag_inputs[] = {depth_tag, motion_tag, input_color_tag, output_color_tag};
    const sl::Result tagRes = g_state.sl_set_tag_for_frame(*frame_token,
                                                            viewport,
                                                            tag_inputs,
                                                            4,
                                                            reinterpret_cast<sl::CommandBuffer*>(command_buffer_handle));
    g_state.last_set_tag_result = static_cast<int>(tagRes);
    if (tagRes != sl::Result::eOk) {
        set_error("slSetTagForFrame failed (code=" + std::to_string(static_cast<int>(tagRes)) + ")");
        return false;
    }

    const sl::BaseStructure* eval_inputs[] = {&viewport};
    const sl::Result evalRes = g_state.sl_evaluate_feature(sl::kFeatureDLSS,
                                                           *frame_token,
                                                           eval_inputs,
                                                           1,
                                                           reinterpret_cast<sl::CommandBuffer*>(command_buffer_handle));
    g_state.last_evaluate_result = static_cast<int>(evalRes);
    if (evalRes != sl::Result::eOk) {
        set_error("slEvaluateFeature failed (code=" + std::to_string(static_cast<int>(evalRes)) + ")");
        return false;
    }

    g_state.last_error.clear();
    g_state.dlss_history_initialized = true;
    g_state.evaluate_success += 1;
    return true;
}

void maybe_set_dlss_options(const py::dict& frame_payload) {
    if (!g_state.initialized || !g_state.dlss_supported) {
        return;
    }
    if (g_state.sl_get_feature_function == nullptr) {
        return;
    }

    if (g_state.sl_dlss_set_options == nullptr) {
        void* fn = nullptr;
        const sl::Result getFnRes = g_state.sl_get_feature_function(sl::kFeatureDLSS, "slDLSSSetOptions", fn);
        if (getFnRes != sl::Result::eOk || fn == nullptr) {
            set_error("slGetFeatureFunction(slDLSSSetOptions) failed");
            return;
        }
        g_state.sl_dlss_set_options = reinterpret_cast<PFun_slDLSSSetOptions*>(fn);
    }

    sl::DLSSOptions options{};
    options.mode = map_quality_to_mode(g_state.configured_quality);
    if (frame_payload.contains("output_width")) {
        options.outputWidth = frame_payload["output_width"].cast<uint32_t>();
    }
    if (frame_payload.contains("output_height")) {
        options.outputHeight = frame_payload["output_height"].cast<uint32_t>();
    }
    options.sharpness = g_state.configured_sharpness;
    options.colorBuffersHDR = sl::Boolean::eFalse;
    options.useAutoExposure = sl::Boolean::eFalse;

    sl::ViewportHandle viewport(0u);
    const sl::Result setRes = g_state.sl_dlss_set_options(viewport, options);
    if (setRes != sl::Result::eOk) {
        set_error("slDLSSSetOptions failed");
    }
}

void shutdown_streamline() {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (g_state.initialized && g_state.sl_shutdown != nullptr) {
        g_state.sl_shutdown();
    }
#ifdef _WIN32
    if (g_state.interposer != nullptr) {
        ::FreeLibrary(g_state.interposer);
        g_state.interposer = nullptr;
    }
#endif
    g_state = StreamlineState{};
}

py::dict get_runtime_info(const py::dict& vulkan_resources) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    const bool resourcesReady = has_required_vulkan_resources(vulkan_resources);
    const bool initialized = ensure_streamline_initialized();
    if (initialized && g_state.dlss_supported && resourcesReady && !g_state.vulkan_info_initialized) {
        (void)ensure_vulkan_info_initialized(vulkan_resources);
    }
    const bool sdkAvailable = initialized && g_state.dlss_supported && resourcesReady;
    const bool runtimeLoaded = initialized && g_state.dlss_supported;
    bool dlssLoaded = false;
    if (initialized && g_state.sl_is_feature_loaded != nullptr) {
        bool loaded = false;
        if (g_state.sl_is_feature_loaded(sl::kFeatureDLSS, loaded) == sl::Result::eOk) {
            dlssLoaded = loaded;
        }
    }

    py::dict info;
    info["available"] = runtimeLoaded;
    info["backend"] = runtimeLoaded ? "streamline_sdk" : "stub_native";
    info["supports_dlss"] = runtimeLoaded;
    info["supports_dlaa"] = runtimeLoaded;
    info["resources_ready"] = resourcesReady;
    info["active"] = sdkAvailable;
    info["dlss_loaded"] = dlssLoaded;
    info["last_error"] = g_state.last_error;
    info["evaluate_calls"] = g_state.evaluate_calls;
    info["evaluate_success"] = g_state.evaluate_success;
    info["last_allocate_result"] = g_state.last_allocate_result;
    info["last_set_constants_result"] = g_state.last_set_constants_result;
    info["last_set_tag_result"] = g_state.last_set_tag_result;
    info["last_evaluate_result"] = g_state.last_evaluate_result;
    info["last_set_vulkan_info_result"] = g_state.last_set_vulkan_info_result;
    info["vulkan_info_initialized"] = g_state.vulkan_info_initialized;
    return info;
}

}  // namespace

bool is_supported(const py::dict& vulkan_resources) {
    py::dict info = get_runtime_info(vulkan_resources);
    return py::bool_(info["supports_dlss"]);
}

void configure(const py::dict& settings) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (settings.contains("quality")) {
        g_state.configured_quality = settings["quality"].cast<std::string>();
        g_state.dlss_history_initialized = false;
        g_state.resources_allocated = false;
    }
    if (settings.contains("sharpness")) {
        g_state.configured_sharpness = settings["sharpness"].cast<float>();
    }
}

void begin_frame(const py::dict& frame_payload) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (!ensure_streamline_initialized()) {
        return;
    }
    maybe_set_dlss_options(frame_payload);
}

void end_frame(const py::dict& frame_payload) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    maybe_set_dlss_options(frame_payload);
    if (frame_payload.contains("resources")) {
        const py::dict resources = frame_payload["resources"].cast<py::dict>();
        if (!resources.contains("command_buffer")) {
            return;
        }
    }
    if (!run_dlss_evaluate(frame_payload)) {
        return;
    }
}

PYBIND11_MODULE(pyvkgame_streamline_native, m) {
    m.doc() = "Pybind11 DLSS Streamline bridge for PyVkGame with real Streamline init and DLSS option calls";

    m.def("is_supported", &is_supported, py::arg("vulkan_resources"));
    m.def("get_runtime_info", &get_runtime_info, py::arg("vulkan_resources"));
    m.def("configure", &configure, py::arg("settings"));
    m.def("begin_frame", &begin_frame, py::arg("frame_payload"));
    m.def("end_frame", &end_frame, py::arg("frame_payload"));
    m.def("shutdown", &shutdown_streamline);
    m.def("init_streamline_early", &init_streamline_early);
    m.def("get_dlss_required_vk_extensions", &get_dlss_required_vk_extensions);
}
