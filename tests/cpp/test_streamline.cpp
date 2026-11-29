#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "render2d/scaling.hpp"
#include "streamline/streamline.hpp"

using namespace pvk;

TEST_CASE("DLSS modes follow the usual scale factors") {
    CHECK(dlss_scale_factor(DlssQuality::Dlaa) == 1.0f);
    CHECK(dlss_scale_factor(DlssQuality::Quality) == 1.5f);
    CHECK(dlss_scale_factor(DlssQuality::Performance) == 2.0f);
    CHECK(dlss_scale_factor(DlssQuality::UltraPerformance) == 3.0f);
    CHECK(dlss_scale_factor(DlssQuality::Balanced) > 1.5f);
    CHECK(dlss_scale_factor(DlssQuality::Balanced) < 2.0f);

    CHECK(dlss_quality_for_ratio(1.0f) == DlssQuality::Dlaa);
    CHECK(dlss_quality_for_ratio(0.5f) == DlssQuality::Dlaa);  // downscaling: DLAA at best
    CHECK(dlss_quality_for_ratio(1.5f) == DlssQuality::Quality);
    CHECK(dlss_quality_for_ratio(1920.0f / 1280.0f) == DlssQuality::Quality);
    CHECK(dlss_quality_for_ratio(1.72f) == DlssQuality::Balanced);
    CHECK(dlss_quality_for_ratio(2.0f) == DlssQuality::Performance);
    CHECK(dlss_quality_for_ratio(3.0f) == DlssQuality::UltraPerformance);
    CHECK(dlss_quality_for_ratio(5.0f) == DlssQuality::UltraPerformance);

    CHECK(std::string(dlss_quality_name(DlssQuality::Quality)) == "quality");
    CHECK(std::string(dlss_quality_name(DlssQuality::UltraPerformance)) == "ultra_performance");
}

TEST_CASE("the DLSS scale mode lays the canvas out like fit") {
    for (auto [lw, lh, fw, fh] : {std::array<std::uint32_t, 4>{1280, 720, 1920, 1080},
                                  std::array<std::uint32_t, 4>{640, 360, 2560, 1600},
                                  std::array<std::uint32_t, 4>{1920, 1080, 1280, 720}}) {
        const Viewport fit = compute_viewport(lw, lh, fw, fh, ScaleMode::Fit);
        const Viewport dlss = compute_viewport(lw, lh, fw, fh, ScaleMode::Dlss);
        CHECK(dlss.x == fit.x);
        CHECK(dlss.y == fit.y);
        CHECK(dlss.width == fit.width);
        CHECK(dlss.height == fit.height);
    }
}

TEST_CASE("the Streamline runtime is searched in the given folders") {
    if (std::getenv("PYVKGAME_STREAMLINE_DIR") != nullptr) SKIP("PYVKGAME_STREAMLINE_DIR is set");
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "pyvkgame_test_streamline";
    fs::remove_all(dir);
    fs::create_directories(dir);
    auto touch = [&](const char* name) { std::ofstream(dir / name) << "stub"; };

    // Core only: found, but neither Reflex nor DLSS is complete.
    touch("sl.interposer.dll");
    touch("sl.common.dll");
    streamline_set_search_paths({dir});
    StreamlineRuntimeInfo info = streamline_runtime_info();
    CHECK(fs::path(info.runtime_dir) == dir);
    CHECK(info.core);
    CHECK_FALSE(info.reflex);
    CHECK_FALSE(info.dlss);
    REQUIRE(info.files.size() == 6);

    touch("sl.reflex.dll");
    touch("sl.pcl.dll");
    touch("sl.dlss.dll");
    info = streamline_runtime_info();
    CHECK(info.reflex);
    CHECK_FALSE(info.dlss);  // nvngx_dlss.dll is missing
    touch("nvngx_dlss.dll");
    CHECK(streamline_runtime_info().dlss);

    streamline_set_search_paths({});
    fs::remove_all(dir);
#if !PYVKGAME_HAS_STREAMLINE
    CHECK_FALSE(info.compiled);
#else
    CHECK(info.compiled);
    CHECK(info.sdk_version.size() >= 5);
#endif
}

TEST_CASE("without slInit the Streamline calls are harmless no-ops") {
    Streamline& sl = Streamline::instance();
    REQUIRE_FALSE(sl.initialized());
    CHECK_FALSE(sl.reflex_supported());
    CHECK_FALSE(sl.dlss_supported());
    sl.new_frame(0);
    CHECK_FALSE(sl.has_frame());
    sl.marker(LatencyMarker::SimulationStart);
    sl.reflex_sleep();
    CHECK_FALSE(sl.set_reflex_options(ReflexMode::LowLatency, 0));
    CHECK_FALSE(sl.latency_report().available);
    Streamline::RenderSize rs;
    CHECK_FALSE(sl.dlss_render_size(DlssQuality::Quality, 1920, 1080, rs));
    CHECK_FALSE(sl.dlss_evaluate(VK_NULL_HANDLE, DlssInputs{}));
    sl.dlss_free();
    sl.shutdown();
#if !PYVKGAME_HAS_STREAMLINE
    CHECK(sl.initialize() == nullptr);
    CHECK(sl.last_error().find("without the NVIDIA Streamline SDK") != std::string::npos);
#endif
}
