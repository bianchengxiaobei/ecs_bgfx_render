#include "render/debug/debug_display.h"

#include <doctest/doctest.h>

#include <string>

using namespace hbg::render;

TEST_CASE("debug display settings default to lit rendering") {
    const DebugDisplaySettings settings;
    CHECK(settings.shadows);
    CHECK(settings.reflectionProbes);
    CHECK_FALSE(settings.wireframe);
    CHECK(settings.gpuLightList);
    CHECK_FALSE(settings.hiZOcclusion);
    CHECK_FALSE(settings.freezeTime);
    CHECK(settings.showPanel);
    CHECK(settings.renderScale == doctest::Approx(1.0f));
    CHECK(settings.fullscreen == DebugDisplayMode::None);
}

TEST_CASE("debug display mode table is stable") {
    REQUIRE(debugDisplayModeCount() == 37);
    CHECK(debugDisplayModeAt(0) == DebugDisplayMode::None);
    CHECK(debugDisplayModeAt(1) == DebugDisplayMode::LightData);
    CHECK(debugDisplayModeAt(2) == DebugDisplayMode::Normal);
    CHECK(debugDisplayModeAt(3) == DebugDisplayMode::MotionVectors);
    CHECK(debugDisplayModeAt(4) == DebugDisplayMode::Depth);
    CHECK(debugDisplayModeAt(5) == DebugDisplayMode::DepthPyramid);
    CHECK(debugDisplayModeAt(6) == DebugDisplayMode::HiZ);
    CHECK(debugDisplayModeAt(7) == DebugDisplayMode::LightCluster);
    CHECK(debugDisplayModeAt(8) == DebugDisplayMode::ShadowAtlasDirectional);
    CHECK(debugDisplayModeAt(9) == DebugDisplayMode::ShadowAtlasPunctual);
    CHECK(debugDisplayModeAt(10) == DebugDisplayMode::Albedo);
    CHECK(debugDisplayModeAt(11) == DebugDisplayMode::Roughness);
    CHECK(debugDisplayModeAt(12) == DebugDisplayMode::Metallic);
    CHECK(debugDisplayModeAt(13) == DebugDisplayMode::AmbientOcclusion);
    CHECK(debugDisplayModeAt(14) == DebugDisplayMode::Emissive);
    CHECK(debugDisplayModeAt(15) == DebugDisplayMode::SSAO);
    CHECK(debugDisplayModeAt(16) == DebugDisplayMode::SSAORaw);
    CHECK(debugDisplayModeAt(17) == DebugDisplayMode::SSAOHistory);
    CHECK(debugDisplayModeAt(18) == DebugDisplayMode::SSR);
    CHECK(debugDisplayModeAt(19) == DebugDisplayMode::SSRRaw);
    CHECK(debugDisplayModeAt(20) == DebugDisplayMode::SSRHistory);
    CHECK(debugDisplayModeAt(21) == DebugDisplayMode::SSGI);
    CHECK(debugDisplayModeAt(22) == DebugDisplayMode::SSGIRaw);
    CHECK(debugDisplayModeAt(23) == DebugDisplayMode::SSGIHistory);
    CHECK(debugDisplayModeAt(24) == DebugDisplayMode::Decals);
    CHECK(debugDisplayModeAt(25) == DebugDisplayMode::Exposure);
    CHECK(debugDisplayModeAt(26) == DebugDisplayMode::ColorGrading);
    CHECK(debugDisplayModeAt(27) == DebugDisplayMode::Bloom);
    CHECK(debugDisplayModeAt(28) == DebugDisplayMode::TaaHistory);
    CHECK(debugDisplayModeAt(29) == DebugDisplayMode::Dof);
    CHECK(debugDisplayModeAt(30) == DebugDisplayMode::Fxaa);
    CHECK(debugDisplayModeAt(31) == DebugDisplayMode::ContactShadows);
    CHECK(debugDisplayModeAt(32) == DebugDisplayMode::ShadowCascade);
    CHECK(debugDisplayModeAt(33) == DebugDisplayMode::ShadowFilter);
    CHECK(debugDisplayModeAt(34) == DebugDisplayMode::ApvBrickLevel);
    CHECK(debugDisplayModeAt(35) == DebugDisplayMode::ApvProbeValidity);
    CHECK(debugDisplayModeAt(36) == DebugDisplayMode::ApvSkyOcclusion);
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::None)) == "Off");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::LightData)) == "Light Data Texture");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Normal)) == "Normal Buffer");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::MotionVectors)) == "Motion Vectors");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Depth)) == "Depth");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::DepthPyramid)) == "Depth Pyramid");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::HiZ)) == "Hi-Z Max Depth");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::LightCluster)) == "Light Cluster (Tiles)");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ShadowAtlasDirectional)) == "Directional Shadow Atlas");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ShadowAtlasPunctual)) == "Punctual Shadow Atlas");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Albedo)) == "Albedo");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Roughness)) == "Roughness");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Metallic)) == "Metallic");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::AmbientOcclusion)) == "Ambient Occlusion");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Emissive)) == "Emissive");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSAO)) ==
          "Screen Space Ambient Occlusion (Denoised)");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSAORaw)) ==
          "Screen Space Ambient Occlusion Raw");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSAOHistory)) ==
          "Screen Space Ambient Occlusion History");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSR)) ==
          "Screen Space Reflections (Denoised)");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSRRaw)) == "Screen Space Reflections Raw");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSRHistory)) == "Screen Space Reflections History");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSGI)) ==
          "Screen Space Global Illumination (Denoised)");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSGIRaw)) ==
          "Screen Space Global Illumination Raw");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::SSGIHistory)) ==
          "Screen Space Global Illumination History");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Decals)) == "Decals");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Exposure)) == "Exposure");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ColorGrading)) == "Color Grading LUT");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Bloom)) == "Bloom");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::TaaHistory)) == "TAA History");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Dof)) == "Depth of Field CoC");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::Fxaa)) == "FXAA Edges");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ContactShadows)) == "Contact Shadows");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ShadowCascade)) == "Shadow Cascade");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ShadowFilter)) == "Shadow Filter");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ApvBrickLevel)) == "APV Brick Level");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ApvProbeValidity)) == "APV Probe Validity");
    CHECK(std::string(debugDisplayModeName(DebugDisplayMode::ApvSkyOcclusion)) == "APV Sky Occlusion");
    CHECK(debugDisplayModeAt(999) == DebugDisplayMode::None);
}
