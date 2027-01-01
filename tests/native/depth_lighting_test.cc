#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../../common/arcore/depth_guided.h"
#include "../../common/arcore/depth_lighting.h"

namespace {

    std::vector<uint8_t> MakeSolidRgba(int w, int h, uint8_t v) {
        std::vector<uint8_t> buf(static_cast<size_t>(w * h * 4), v);
        for (int i = 3; i < w * h * 4; i += 4) buf[static_cast<size_t>(i)] = 255;
        return buf;
    }

    void TestLightingClassification() {
        const int w = 64, h = 48;

        // 1. Very dark scene
        auto dark = MakeSolidRgba(w, h, 24);
        oc::RgbView darkView{dark.data(), w, h, w * 4};
        oc::LightingProfile pDark = oc::AnalyzeLighting(&darkView, 0.15f, 128, 0.72f);
        assert(pDark.condition == oc::LIGHT_VERY_DARK);
        assert(pDark.adaptiveMinConfidence < 128);
        assert(pDark.adaptiveSigmaR > 28.0f);
        assert(pDark.adaptiveTemporalDecay > 0.78f);
        assert(pDark.aiGamma < 0.65f);

        // 2. Low light scene
        auto dim = MakeSolidRgba(w, h, 62);
        oc::RgbView dimView{dim.data(), w, h, w * 4};
        oc::LightingProfile pDim = oc::AnalyzeLighting(&dimView, 0.30f, 128, 0.72f);
        assert(pDim.condition == oc::LIGHT_LOW);
        assert(pDim.adaptiveMinConfidence < 128 && pDim.adaptiveMinConfidence > pDark.adaptiveMinConfidence);
        assert(pDim.aiGamma > pDark.aiGamma && pDim.aiGamma < 0.9f);

        // 3. Normal scene
        auto normal = MakeSolidRgba(w, h, 130);
        oc::RgbView normalView{normal.data(), w, h, w * 4};
        oc::LightingProfile pNorm = oc::AnalyzeLighting(&normalView, 0.55f, 128, 0.72f);
        assert(pNorm.condition == oc::LIGHT_NORMAL);
        assert(pNorm.adaptiveMinConfidence == 128);
        assert(std::fabs(pNorm.adaptiveSigmaR - 18.0f) < 1e-4f);
        assert(std::fabs(pNorm.aiGamma - 1.0f) < 1e-4f);

        // 4. Bright glare scene (> 18% clipped highlights)
        auto glare = MakeSolidRgba(w, h, 120);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w / 3; ++x) {
                const size_t idx = static_cast<size_t>((y * w + x) * 4);
                glare[idx + 0] = glare[idx + 1] = glare[idx + 2] = 252;
            }
        }
        oc::RgbView glareView{glare.data(), w, h, w * 4};
        oc::LightingProfile pGlare = oc::AnalyzeLighting(&glareView, 0.65f, 128, 0.72f);
        assert(pGlare.condition == oc::LIGHT_BRIGHT_GLARE);
        assert(pGlare.adaptiveMinConfidence > 128);
        assert(pGlare.adaptiveSigmaR < 18.0f);
        assert(pGlare.aiGamma > 1.0f);
    }

    void TestBilateralGlareProtection() {
        const int gw = 16, gh = 16;
        const size_t total = static_cast<size_t>(gw * gh);
        std::vector<float> depth(total, 1.50f);
        std::vector<uint8_t> valid(total, 1);
        std::vector<uint8_t> conf(total, 220);
        std::vector<uint8_t> rgba(total * 4, 110);
        for (size_t i = 3; i < rgba.size(); i += 4) rgba[i] = 255;

        // Place blown-out specular glare pixel with bad depth right next to center pixel.
        const size_t center = static_cast<size_t>(8 * gw + 8);
        const size_t glareNb = static_cast<size_t>(8 * gw + 9);
        depth[glareNb] = 1.62f;
        rgba[glareNb * 4 + 0] = rgba[glareNb * 4 + 1] = rgba[glareNb * 4 + 2] = 254;

        oc::RgbView rgb{rgba.data(), gw, gh, gw * 4};
        std::vector<float> out;
        oc::ApplyJointBilateralFilter(depth, valid, conf, nullptr, &rgb, gw, gh, 1, 0.01f, out, 18.0f);
        assert(std::fabs(out[center] - 1.50f) < 0.005f);
    }

}

int main() {
    TestLightingClassification();
    TestBilateralGlareProtection();
    std::printf("depth_lighting_test: ALL PASSED\n");
    return 0;
}
