#include "streamline/streamline.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <mutex>
#include <string_view>
#include <type_traits>

#if PYVKGAME_HAS_STREAMLINE
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#pragma warning(push, 0)
#include <sl.h>
#include <sl_dlss.h>
#include <sl_pcl.h>
#include <sl_reflex.h>
#pragma warning(pop)
#endif

namespace pvk {
namespace {

std::mutex g_paths_mutex;
std::vector<std::filesystem::path> g_search_paths;

constexpr const char* kCoreFiles[] = {"sl.interposer.dll", "sl.common.dll"};
constexpr const char* kReflexFiles[] = {"sl.reflex.dll", "sl.pcl.dll"};
constexpr const char* kDlssFiles[] = {"sl.dlss.dll", "nvngx_dlss.dll"};

std::string to_utf8(const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return {s.begin(), s.end()};
}

[[maybe_unused]] std::filesystem::path from_utf8(std::string_view s) {
    return std::filesystem::path(std::u8string(s.begin(), s.end()));
}

bool file_exists(const std::filesystem::path& p) {
    std::error_code ec;
    return std::filesystem::is_regular_file(p, ec);
}

bool all_present(const std::filesystem::path& dir, std::initializer_list<const char*> names) {
    return std::all_of(names.begin(), names.end(),
                       [&](const char* n) { return file_exists(dir / n); });
}

/// First folder holding the core Streamline DLLs.
std::filesystem::path find_runtime_dir() {
    std::vector<std::filesystem::path> candidates;
    if (const char* env = std::getenv("PYVKGAME_STREAMLINE_DIR"); env && *env)
        candidates.emplace_back(env);
    {
        std::lock_guard lock(g_paths_mutex);
        candidates.insert(candidates.end(), g_search_paths.begin(), g_search_paths.end());
    }
#ifdef PYVKGAME_STREAMLINE_DEFAULT_DIR
    candidates.push_back(from_utf8(PYVKGAME_STREAMLINE_DEFAULT_DIR));
#endif
    for (const auto& dir : candidates) {
        if (all_present(dir, {kCoreFiles[0], kCoreFiles[1]})) return dir;
    }
    return {};
}

}  // namespace

float dlss_scale_factor(DlssQuality quality) noexcept {
    switch (quality) {
        case DlssQuality::UltraPerformance: return 3.0f;
        case DlssQuality::Performance: return 2.0f;
        case DlssQuality::Balanced: return 1.0f / 0.58f;
        case DlssQuality::Quality: return 1.5f;
        case DlssQuality::Dlaa: return 1.0f;
    }
    return 1.0f;
}

DlssQuality dlss_quality_for_ratio(float ratio) noexcept {
    DlssQuality best = DlssQuality::Dlaa;
    float best_error = 1e9f;
    for (DlssQuality q : {DlssQuality::Dlaa, DlssQuality::Quality, DlssQuality::Balanced,
                          DlssQuality::Performance, DlssQuality::UltraPerformance}) {
        const float error = std::fabs(std::log(std::max(ratio, 1.0f) / dlss_scale_factor(q)));
        if (error < best_error) {
            best_error = error;
            best = q;
        }
    }
    return best;
}

const char* dlss_quality_name(DlssQuality quality) noexcept {
    switch (quality) {
        case DlssQuality::UltraPerformance: return "ultra_performance";
        case DlssQuality::Performance: return "performance";
        case DlssQuality::Balanced: return "balanced";
        case DlssQuality::Quality: return "quality";
        case DlssQuality::Dlaa: return "dlaa";
    }
    return "?";
}

void streamline_set_search_paths(std::vector<std::filesystem::path> paths) {
    std::lock_guard lock(g_paths_mutex);
    g_search_paths = std::move(paths);
}

StreamlineRuntimeInfo streamline_runtime_info() {
    StreamlineRuntimeInfo info;
#if PYVKGAME_HAS_STREAMLINE
    info.compiled = true;
    info.sdk_version = std::to_string(SL_VERSION_MAJOR) + "." + std::to_string(SL_VERSION_MINOR) +
                       "." + std::to_string(SL_VERSION_PATCH);
#endif
    const std::filesystem::path dir = find_runtime_dir();
    if (!dir.empty()) info.runtime_dir = to_utf8(dir);
    auto check = [&](const char* name) {
        const bool present = !dir.empty() && file_exists(dir / name);
        info.files.emplace_back(name, present);
        return present;
    };
    bool core = true, reflex = true, dlss = true;
    for (const char* n : kCoreFiles) core = check(n) && core;
    for (const char* n : kReflexFiles) reflex = check(n) && reflex;
    for (const char* n : kDlssFiles) dlss = check(n) && dlss;
    info.core = core;
    info.reflex = core && reflex;
    info.dlss = core && dlss;
    return info;
}

Streamline& Streamline::instance() {
    static Streamline s;
    return s;
}

void Streamline::fail(std::string message) { last_error_ = std::move(message); }

#if !PYVKGAME_HAS_STREAMLINE

// ------------------------------------------------------------------ stub (no SDK)
struct Streamline::Api {};

PFN_vkGetInstanceProcAddr Streamline::initialize() {
    fail("PyVkGame was built without the NVIDIA Streamline SDK (set PYVKGAME_STREAMLINE_SDK)");
    return nullptr;
}
void Streamline::device_created(VkPhysicalDevice) {}
void Streamline::shutdown() noexcept {}
void Streamline::new_frame(std::uint64_t) {}
void Streamline::marker(LatencyMarker) {}
void Streamline::reflex_sleep() {}
bool Streamline::set_reflex_options(ReflexMode, std::uint32_t) { return false; }
LatencyReport Streamline::latency_report() { return {}; }
bool Streamline::reflex_low_latency_available() { return false; }
bool Streamline::dlss_render_size(DlssQuality, std::uint32_t, std::uint32_t, RenderSize&) {
    return false;
}
bool Streamline::dlss_evaluate(VkCommandBuffer, const DlssInputs&) { return false; }
void Streamline::dlss_free() noexcept {}

#else

// ------------------------------------------------------------------ Streamline SDK
struct Streamline::Api {
    PFun_slInit* init = nullptr;
    PFun_slShutdown* shutdown = nullptr;
    PFun_slIsFeatureSupported* is_feature_supported = nullptr;
    PFun_slIsFeatureLoaded* is_feature_loaded = nullptr;
    PFun_slGetFeatureFunction* get_feature_function = nullptr;
    PFun_slGetNewFrameToken* get_new_frame_token = nullptr;
    PFun_slSetConstants* set_constants = nullptr;
    PFun_slSetTagForFrame* set_tag_for_frame = nullptr;
    PFun_slEvaluateFeature* evaluate_feature = nullptr;
    PFun_slFreeResources* free_resources = nullptr;
    PFN_vkGetInstanceProcAddr vk_get_instance_proc_addr = nullptr;
    // Feature functions (fetched once the device exists).
    PFun_slReflexSetOptions* reflex_set_options = nullptr;
    PFun_slReflexSleep* reflex_sleep = nullptr;
    PFun_slReflexGetState* reflex_get_state = nullptr;
    PFun_slPCLSetMarker* pcl_set_marker = nullptr;
    PFun_slDLSSGetOptimalSettings* dlss_get_optimal_settings = nullptr;
    PFun_slDLSSSetOptions* dlss_set_options = nullptr;
};

namespace {

/// GUID identifying PyVkGame to NGX (override with PYVKGAME_STREAMLINE_PROJECT_ID).
constexpr const char* kProjectId = "6c3a2f1e-8b4d-4e7a-9f05-2d1b7c9e4a83";

const char* result_name(sl::Result r) {
    switch (r) {
        case sl::Result::eOk: return "eOk";
        case sl::Result::eErrorIO: return "eErrorIO";
        case sl::Result::eErrorDriverOutOfDate: return "eErrorDriverOutOfDate";
        case sl::Result::eErrorOSOutOfDate: return "eErrorOSOutOfDate";
        case sl::Result::eErrorOSDisabledHWS: return "eErrorOSDisabledHWS";
        case sl::Result::eErrorDeviceNotCreated: return "eErrorDeviceNotCreated";
        case sl::Result::eErrorNoSupportedAdapterFound: return "eErrorNoSupportedAdapterFound";
        case sl::Result::eErrorAdapterNotSupported: return "eErrorAdapterNotSupported";
        case sl::Result::eErrorNoPlugins: return "eErrorNoPlugins";
        case sl::Result::eErrorVulkanAPI: return "eErrorVulkanAPI";
        case sl::Result::eErrorReflexAPI: return "eErrorReflexAPI";
        case sl::Result::eErrorNGXFailed: return "eErrorNGXFailed";
        case sl::Result::eErrorMissingResourceState: return "eErrorMissingResourceState";
        case sl::Result::eErrorInvalidIntegration: return "eErrorInvalidIntegration";
        case sl::Result::eErrorMissingInputParameter: return "eErrorMissingInputParameter";
        case sl::Result::eErrorNotInitialized: return "eErrorNotInitialized";
        case sl::Result::eErrorInitNotCalled: return "eErrorInitNotCalled";
        case sl::Result::eErrorInvalidParameter: return "eErrorInvalidParameter";
        case sl::Result::eErrorMissingConstants: return "eErrorMissingConstants";
        case sl::Result::eErrorFeatureMissing: return "eErrorFeatureMissing";
        case sl::Result::eErrorFeatureNotSupported: return "eErrorFeatureNotSupported";
        case sl::Result::eErrorFeatureMissingHooks: return "eErrorFeatureMissingHooks";
        case sl::Result::eErrorFeatureFailedToLoad: return "eErrorFeatureFailedToLoad";
        case sl::Result::eErrorFeatureMissingDependency: return "eErrorFeatureMissingDependency";
        case sl::Result::eErrorInvalidState: return "eErrorInvalidState";
        case sl::Result::eWarnOutOfVRAM: return "eWarnOutOfVRAM";
        default: return "error";
    }
}

std::string describe(const char* call, sl::Result r) {
    return std::string(call) + " failed: " + result_name(r) + " (" +
           std::to_string(static_cast<int>(r)) + ")";
}

bool env_flag(const char* name) {
    const char* v = std::getenv(name);
    return v != nullptr && (std::string_view(v) == "1" || std::string_view(v) == "true");
}

void on_log(sl::LogType type, const char* message) {
    const bool verbose = env_flag("PYVKGAME_STREAMLINE_VERBOSE");
    if (type == sl::LogType::eInfo && !verbose) return;
    std::string_view text = message ? message : "";
    auto space = [](char ch) { return ch == '\n' || ch == '\r' || ch == ' '; };
    while (!text.empty() && space(text.back())) text.remove_suffix(1);
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    if (!verbose) {
        // Expected with this integration: unrequested plugins next to the interposer, and
        // command-list state tracking hooks (off: PyVkGame rebinds its own state after DLSS).
        for (std::string_view noise : {"since it is was not requested by the host",
                                       "Vulkan:CmdBindPipeline is NOT supported",
                                       "Vulkan:CmdBindDescriptorSets is NOT supported",
                                       "Vulkan:BeginCommandBuffer is NOT supported"}) {
            if (text.find(noise) != std::string_view::npos) return;
        }
    }
    const char* level = type == sl::LogType::eError  ? "error"
                        : type == sl::LogType::eWarn ? "warning"
                                                     : "info";
    std::fprintf(stderr, "[pyvkgame][streamline %s] %.*s\n", level, int(text.size()), text.data());
}

/// "major.minor.patch" from a DLL's version resource ("" when it has none).
std::string file_version(const std::filesystem::path& path) {
    DWORD handle = 0;
    const DWORD size = ::GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) return {};
    std::vector<std::uint8_t> data(size);
    if (!::GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    VS_FIXEDFILEINFO* info = nullptr;
    UINT len = 0;
    if (!::VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &len) || !info)
        return {};
    return std::to_string(HIWORD(info->dwFileVersionMS)) + "." +
           std::to_string(LOWORD(info->dwFileVersionMS)) + "." +
           std::to_string(HIWORD(info->dwFileVersionLS));
}

template <typename T>
bool resolve(HMODULE module, const char* name, T*& out) {
    out = reinterpret_cast<T*>(reinterpret_cast<void*>(::GetProcAddress(module, name)));
    return out != nullptr;
}

sl::DLSSMode to_sl(DlssQuality q) {
    switch (q) {
        case DlssQuality::UltraPerformance: return sl::DLSSMode::eUltraPerformance;
        case DlssQuality::Performance: return sl::DLSSMode::eMaxPerformance;
        case DlssQuality::Balanced: return sl::DLSSMode::eBalanced;
        case DlssQuality::Quality: return sl::DLSSMode::eMaxQuality;
        case DlssQuality::Dlaa: return sl::DLSSMode::eDLAA;
    }
    return sl::DLSSMode::eMaxQuality;
}

sl::PCLMarker to_sl(LatencyMarker m) {
    switch (m) {
        case LatencyMarker::SimulationStart: return sl::PCLMarker::eSimulationStart;
        case LatencyMarker::SimulationEnd: return sl::PCLMarker::eSimulationEnd;
        case LatencyMarker::RenderSubmitStart: return sl::PCLMarker::eRenderSubmitStart;
        case LatencyMarker::RenderSubmitEnd: return sl::PCLMarker::eRenderSubmitEnd;
        case LatencyMarker::PresentStart: return sl::PCLMarker::ePresentStart;
        case LatencyMarker::PresentEnd: return sl::PCLMarker::ePresentEnd;
    }
    return sl::PCLMarker::eSimulationStart;
}

sl::float4x4 identity() {
    sl::float4x4 m;
    m.row[0] = sl::float4(1.0f, 0.0f, 0.0f, 0.0f);
    m.row[1] = sl::float4(0.0f, 1.0f, 0.0f, 0.0f);
    m.row[2] = sl::float4(0.0f, 0.0f, 1.0f, 0.0f);
    m.row[3] = sl::float4(0.0f, 0.0f, 0.0f, 1.0f);
    return m;
}

sl::Resource to_sl(const DlssImage& img) {
    sl::Resource r(sl::ResourceType::eTex2d, reinterpret_cast<void*>(img.image), nullptr,
                   reinterpret_cast<void*>(img.view), static_cast<std::uint32_t>(img.layout));
    r.width = img.width;
    r.height = img.height;
    r.nativeFormat = static_cast<std::uint32_t>(img.format);
    r.mipLevels = 1;
    r.arrayLayers = 1;
    r.flags = 0;
    r.usage = img.usage;
    return r;
}

const sl::FrameToken& token_ref(const void* token) {
    return *static_cast<const sl::FrameToken*>(token);
}

}  // namespace

PFN_vkGetInstanceProcAddr Streamline::initialize() {
    if (initialized_) return api_->vk_get_instance_proc_addr;
    last_error_.clear();
    const std::filesystem::path dir = find_runtime_dir();
    if (dir.empty()) {
        fail("Streamline runtime not found (sl.interposer.dll + sl.common.dll); set "
             "PYVKGAME_STREAMLINE_DIR to the SDK's bin\\x64 folder");
        return nullptr;
    }
    if (module_ == nullptr) {
        const std::filesystem::path dll = dir / "sl.interposer.dll";
        HMODULE m = ::LoadLibraryExW(dll.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (m == nullptr) {
            fail("Could not load " + to_utf8(dll) + " (error " +
                 std::to_string(::GetLastError()) + ")");
            return nullptr;
        }
        module_ = m;
    }
    if (api_ == nullptr) api_ = new Api{};
    HMODULE m = static_cast<HMODULE>(module_);
    Api& a = *api_;
    if (!resolve(m, "slInit", a.init) || !resolve(m, "slShutdown", a.shutdown) ||
        !resolve(m, "slIsFeatureSupported", a.is_feature_supported) ||
        !resolve(m, "slIsFeatureLoaded", a.is_feature_loaded) ||
        !resolve(m, "slGetFeatureFunction", a.get_feature_function) ||
        !resolve(m, "slGetNewFrameToken", a.get_new_frame_token) ||
        !resolve(m, "slSetConstants", a.set_constants) ||
        !resolve(m, "slSetTagForFrame", a.set_tag_for_frame) ||
        !resolve(m, "slEvaluateFeature", a.evaluate_feature) ||
        !resolve(m, "slFreeResources", a.free_resources) ||
        !resolve(m, "vkGetInstanceProcAddr", a.vk_get_instance_proc_addr)) {
        fail("sl.interposer.dll lacks expected exports (incompatible Streamline version?)");
        return nullptr;
    }

    // Plugins from another Streamline release crash the interposer: require one version.
    const std::string core_version = file_version(dir / "sl.interposer.dll");
    auto same_version = [&](std::initializer_list<const char*> names) {
        for (const char* n : names) {
            const std::string v = file_version(dir / n);
            if (v != core_version) {
                std::fprintf(stderr,
                             "[pyvkgame][streamline warning] %s is version %s but "
                             "sl.interposer.dll is %s: ignored (Streamline DLLs must come from "
                             "the same release)\n",
                             n, v.c_str(), core_version.c_str());
                return false;
            }
        }
        return true;
    };
    if (!same_version({"sl.common.dll"})) {
        fail("sl.common.dll and sl.interposer.dll come from different Streamline releases");
        return nullptr;
    }
    std::vector<sl::Feature> features;
    reflex_requested_ = all_present(dir, {kReflexFiles[0], kReflexFiles[1]}) &&
                        same_version({kReflexFiles[0], kReflexFiles[1]});
    dlss_requested_ = all_present(dir, {kDlssFiles[0], kDlssFiles[1]}) &&
                      same_version({kDlssFiles[0]});
    if (reflex_requested_) {
        features.push_back(sl::kFeatureReflex);
        features.push_back(sl::kFeaturePCL);
    }
    if (dlss_requested_) features.push_back(sl::kFeatureDLSS);

    static std::wstring plugin_dir;
    static std::wstring log_dir;
    static std::string project_id;
    plugin_dir = dir.wstring();
    const wchar_t* plugin_paths[] = {plugin_dir.c_str()};
    const char* project_env = std::getenv("PYVKGAME_STREAMLINE_PROJECT_ID");
    project_id = project_env && *project_env ? project_env : kProjectId;

    sl::Preferences pref{};
    pref.showConsole = false;
    pref.logLevel = env_flag("PYVKGAME_STREAMLINE_VERBOSE") ? sl::LogLevel::eVerbose
                                                             : sl::LogLevel::eDefault;
    pref.logMessageCallback = &on_log;
    pref.pathsToPlugins = plugin_paths;
    pref.numPathsToPlugins = 1;
    if (const char* logs = std::getenv("PYVKGAME_STREAMLINE_LOGS"); logs && *logs) {
        log_dir = from_utf8(logs).wstring();
        pref.pathToLogsAndData = log_dir.c_str();
    }
    // No over-the-air plugin updates: the DLLs next to the interposer are the ones used.
    pref.flags = sl::PreferenceFlags::eDisableCLStateTracking |
                 sl::PreferenceFlags::eUseFrameBasedResourceTagging;
    pref.featuresToLoad = features.data();
    pref.numFeaturesToLoad = static_cast<std::uint32_t>(features.size());
    pref.engine = sl::EngineType::eCustom;
    pref.engineVersion = PYVKGAME_VERSION;
    pref.projectId = project_id.c_str();
    pref.renderAPI = sl::RenderAPI::eVulkan;

    if (const sl::Result r = a.init(pref, sl::kSDKVersion); r != sl::Result::eOk) {
        fail(describe("slInit", r));
        return nullptr;
    }
    initialized_ = true;
    reflex_supported_ = dlss_supported_ = false;
    token_ = nullptr;
    options_mode_ = -1;
    return a.vk_get_instance_proc_addr;
}

void Streamline::device_created(VkPhysicalDevice physical_device) {
    if (!initialized_) return;
    Api& a = *api_;
    sl::AdapterInfo adapter{};
    adapter.vkPhysicalDevice = physical_device;
    auto usable = [&](sl::Feature f) {
        bool loaded = false;
        return a.is_feature_loaded(f, loaded) == sl::Result::eOk && loaded &&
               a.is_feature_supported(f, adapter) == sl::Result::eOk;
    };
    auto fetch = [&](sl::Feature f, const char* name, auto*& out) {
        void* fn = nullptr;
        if (a.get_feature_function(f, name, fn) != sl::Result::eOk || fn == nullptr) return false;
        out = reinterpret_cast<std::remove_reference_t<decltype(out)>>(fn);
        return true;
    };
    if (reflex_requested_ && usable(sl::kFeatureReflex) && usable(sl::kFeaturePCL)) {
        reflex_supported_ = fetch(sl::kFeatureReflex, "slReflexSetOptions", a.reflex_set_options) &&
                            fetch(sl::kFeatureReflex, "slReflexSleep", a.reflex_sleep) &&
                            fetch(sl::kFeatureReflex, "slReflexGetState", a.reflex_get_state) &&
                            fetch(sl::kFeaturePCL, "slPCLSetMarker", a.pcl_set_marker);
        if (!reflex_supported_) fail("Reflex functions unavailable");
    }
    if (dlss_requested_ && usable(sl::kFeatureDLSS)) {
        dlss_supported_ =
            fetch(sl::kFeatureDLSS, "slDLSSGetOptimalSettings", a.dlss_get_optimal_settings) &&
            fetch(sl::kFeatureDLSS, "slDLSSSetOptions", a.dlss_set_options);
        if (!dlss_supported_) fail("DLSS functions unavailable");
    }
}

void Streamline::shutdown() noexcept {
    if (!initialized_) return;
    dlss_free();
    api_->shutdown();
    Api fresh{};
    fresh.init = api_->init;  // keep the core exports: the DLL stays loaded
    fresh.shutdown = api_->shutdown;
    *api_ = fresh;
    initialized_ = reflex_supported_ = dlss_supported_ = false;
    token_ = nullptr;
    options_mode_ = -1;
}

void Streamline::new_frame(std::uint64_t frame_index) {
    token_ = nullptr;
    if (!initialized_) return;
    sl::FrameToken* token = nullptr;
    const auto index = static_cast<std::uint32_t>(frame_index);
    if (const sl::Result r = api_->get_new_frame_token(token, &index); r != sl::Result::eOk) {
        fail(describe("slGetNewFrameToken", r));
        return;
    }
    token_ = token;
}

void Streamline::marker(LatencyMarker marker) {
    if (!reflex_supported_ || token_ == nullptr) return;
    api_->pcl_set_marker(to_sl(marker), token_ref(token_));
}

void Streamline::reflex_sleep() {
    if (!reflex_supported_ || token_ == nullptr) return;
    api_->reflex_sleep(token_ref(token_));
}

bool Streamline::set_reflex_options(ReflexMode mode, std::uint32_t frame_limit_us) {
    if (!reflex_supported_) return false;
    sl::ReflexOptions options{};
    options.mode = mode == ReflexMode::Boost        ? sl::ReflexMode::eLowLatencyWithBoost
                   : mode == ReflexMode::LowLatency ? sl::ReflexMode::eLowLatency
                                                    : sl::ReflexMode::eOff;
    options.frameLimitUs = frame_limit_us;
    if (const sl::Result r = api_->reflex_set_options(options); r != sl::Result::eOk) {
        fail(describe("slReflexSetOptions", r));
        return false;
    }
    return true;
}

bool Streamline::reflex_low_latency_available() {
    if (!reflex_supported_) return false;
    static sl::ReflexState state{};  // large (~10 KB): keep it off the stack
    state = sl::ReflexState{};
    return api_->reflex_get_state(state) == sl::Result::eOk && state.lowLatencyAvailable;
}

LatencyReport Streamline::latency_report() {
    LatencyReport out;
    if (!reflex_supported_) return out;
    static sl::ReflexState state{};
    state = sl::ReflexState{};
    if (api_->reflex_get_state(state) != sl::Result::eOk || !state.latencyReportAvailable) return out;
    // The newest complete report: highest frame id with a GPU end time.
    const sl::ReflexReport* best = nullptr;
    for (const sl::ReflexReport& r : state.frameReport) {
        if (r.frameID == 0 || r.gpuRenderEndTime == 0 || r.simStartTime == 0) continue;
        if (best == nullptr || r.frameID > best->frameID) best = &r;
    }
    if (best == nullptr) return out;
    auto ms = [](std::uint64_t start, std::uint64_t end) {
        return end > start ? double(end - start) / 1000.0 : 0.0;  // reports are in µs
    };
    out.available = true;
    out.frame_id = best->frameID;
    out.simulation_ms = ms(best->simStartTime, best->simEndTime);
    out.render_submit_ms = ms(best->renderSubmitStartTime, best->renderSubmitEndTime);
    out.present_ms = ms(best->presentStartTime, best->presentEndTime);
    out.driver_ms = ms(best->driverStartTime, best->driverEndTime);
    out.os_queue_ms = ms(best->osRenderQueueStartTime, best->osRenderQueueEndTime);
    out.gpu_render_ms = ms(best->gpuRenderStartTime, best->gpuRenderEndTime);
    out.gpu_frame_ms = double(best->gpuFrameTimeUs) / 1000.0;
    out.total_ms = ms(best->simStartTime, best->gpuRenderEndTime);
    return out;
}

bool Streamline::dlss_render_size(DlssQuality quality, std::uint32_t output_width,
                                  std::uint32_t output_height, RenderSize& out) {
    if (!dlss_supported_) return false;
    sl::DLSSOptions options{};
    options.mode = to_sl(quality);
    options.outputWidth = output_width;
    options.outputHeight = output_height;
    options.colorBuffersHDR = sl::Boolean::eFalse;
    sl::DLSSOptimalSettings settings{};
    if (const sl::Result r = api_->dlss_get_optimal_settings(options, settings);
        r != sl::Result::eOk) {
        fail(describe("slDLSSGetOptimalSettings", r));
        return false;
    }
    out.width = settings.optimalRenderWidth;
    out.height = settings.optimalRenderHeight;
    out.min_width = settings.renderWidthMin;
    out.min_height = settings.renderHeightMin;
    out.max_width = settings.renderWidthMax;
    out.max_height = settings.renderHeightMax;
    return out.width > 0 && out.height > 0;
}

bool Streamline::dlss_evaluate(VkCommandBuffer cmd, const DlssInputs& in) {
    if (!dlss_supported_) return false;
    if (token_ == nullptr) {
        fail("DLSS evaluated without a Streamline frame");
        return false;
    }
    Api& a = *api_;
    const sl::ViewportHandle viewport(0u);
    const sl::FrameToken& token = token_ref(token_);

    const int mode = static_cast<int>(in.quality);
    if (mode != options_mode_ || in.output.width != options_width_ ||
        in.output.height != options_height_) {
        sl::DLSSOptions options{};
        options.mode = to_sl(in.quality);
        options.outputWidth = in.output.width;
        options.outputHeight = in.output.height;
        options.colorBuffersHDR = sl::Boolean::eFalse;  // display-referred [0, 1] colours
        options.useAutoExposure = sl::Boolean::eFalse;
        if (const sl::Result r = a.dlss_set_options(viewport, options); r != sl::Result::eOk) {
            fail(describe("slDLSSSetOptions", r));
            return false;
        }
        options_mode_ = mode;
        options_width_ = in.output.width;
        options_height_ = in.output.height;
    }

    // A 2D orthographic "camera": no projection, no jitter. Camera motion is already in the
    // motion vectors (in render pixels, scaled to [-1, 1] by mvecScale).
    sl::Constants c{};
    c.cameraViewToClip = identity();
    c.clipToCameraView = identity();
    c.clipToLensClip = identity();
    c.clipToPrevClip = identity();
    c.prevClipToClip = identity();
    c.jitterOffset = sl::float2(0.0f, 0.0f);
    c.mvecScale = sl::float2(1.0f / float(in.color.width), 1.0f / float(in.color.height));
    c.cameraPinholeOffset = sl::float2(0.0f, 0.0f);
    c.cameraPos = sl::float3(0.0f, 0.0f, 0.0f);
    c.cameraUp = sl::float3(0.0f, 1.0f, 0.0f);
    c.cameraRight = sl::float3(1.0f, 0.0f, 0.0f);
    c.cameraFwd = sl::float3(0.0f, 0.0f, 1.0f);
    c.cameraNear = 0.0f;
    c.cameraFar = 1.0f;
    c.cameraFOV = 1.0f;
    c.cameraAspectRatio = float(in.output.width) / float(in.output.height);
    c.motionVectorsInvalidValue = sl::INVALID_FLOAT;
    c.depthInverted = sl::Boolean::eFalse;
    c.cameraMotionIncluded = sl::Boolean::eTrue;
    c.motionVectors3D = sl::Boolean::eFalse;
    c.reset = in.reset ? sl::Boolean::eTrue : sl::Boolean::eFalse;
    c.orthographicProjection = sl::Boolean::eTrue;
    c.motionVectorsDilated = sl::Boolean::eFalse;
    c.motionVectorsJittered = sl::Boolean::eFalse;
    if (const sl::Result r = a.set_constants(c, token, viewport); r != sl::Result::eOk) {
        fail(describe("slSetConstants", r));
        return false;
    }

    sl::Resource color = to_sl(in.color);
    sl::Resource depth = to_sl(in.depth);
    sl::Resource motion = to_sl(in.motion);
    sl::Resource output = to_sl(in.output);
    const sl::Extent render{0, 0, in.color.width, in.color.height};
    const sl::Extent display{0, 0, in.output.width, in.output.height};
    // Our images live across frames, so they stay valid until present: no copies needed.
    const sl::ResourceTag tags[] = {
        sl::ResourceTag(&color, sl::kBufferTypeScalingInputColor, sl::eValidUntilPresent, &render),
        sl::ResourceTag(&depth, sl::kBufferTypeDepth, sl::eValidUntilPresent, &render),
        sl::ResourceTag(&motion, sl::kBufferTypeMotionVectors, sl::eValidUntilPresent, &render),
        sl::ResourceTag(&output, sl::kBufferTypeScalingOutputColor, sl::eValidUntilPresent, &display),
    };
    if (const sl::Result r = a.set_tag_for_frame(token, viewport, tags, 4, cmd);
        r != sl::Result::eOk) {
        fail(describe("slSetTagForFrame", r));
        return false;
    }
    const sl::BaseStructure* inputs[] = {&viewport};
    if (const sl::Result r = a.evaluate_feature(sl::kFeatureDLSS, token, inputs, 1, cmd);
        r != sl::Result::eOk) {
        fail(describe("slEvaluateFeature(DLSS)", r));
        return false;
    }
    dlss_allocated_ = true;
    return true;
}

void Streamline::dlss_free() noexcept {
    if (!initialized_ || !dlss_allocated_) return;
    const sl::ViewportHandle viewport(0u);
    if (token_ != nullptr) {
        // eValidUntilPresent tags hold references: null them before the images go away.
        const sl::ResourceTag tags[] = {
            sl::ResourceTag(nullptr, sl::kBufferTypeScalingInputColor, sl::eValidUntilPresent),
            sl::ResourceTag(nullptr, sl::kBufferTypeDepth, sl::eValidUntilPresent),
            sl::ResourceTag(nullptr, sl::kBufferTypeMotionVectors, sl::eValidUntilPresent),
            sl::ResourceTag(nullptr, sl::kBufferTypeScalingOutputColor, sl::eValidUntilPresent),
        };
        api_->set_tag_for_frame(token_ref(token_), viewport, tags, 4, nullptr);
    }
    api_->free_resources(sl::kFeatureDLSS, viewport);
    dlss_allocated_ = false;
    options_mode_ = -1;
}

#endif  // PYVKGAME_HAS_STREAMLINE

}  // namespace pvk
