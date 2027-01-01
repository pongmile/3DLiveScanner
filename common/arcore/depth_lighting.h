#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "depth_types.h"

namespace oc {

    enum LightCondition {
        LIGHT_NORMAL = 0,
        LIGHT_LOW = 1,
        LIGHT_VERY_DARK = 2,
        LIGHT_BRIGHT_GLARE = 3
    };

    struct LightingProfile {
        float meanLuma;
        float darkFraction;
        float brightClipFraction;
        float ambientIntensity;
        LightCondition condition;
        float adaptiveSigmaR;
        int adaptiveMinConfidence;
        float adaptiveTemporalDecay;
        float aiGamma;

        LightingProfile()
            : meanLuma(128.0f),
              darkFraction(0.0f),
              brightClipFraction(0.0f),
              ambientIntensity(-1.0f),
              condition(LIGHT_NORMAL),
              adaptiveSigmaR(18.0f),
              adaptiveMinConfidence(128),
              adaptiveTemporalDecay(0.72f),
              aiGamma(1.0f) {}
    };

    // Samples the guide RGB frame on a fast 32x24 grid and combines it with ARCore's
    // ambient pixel intensity estimate to adapt bilateral filtering, confidence gates,
    // temporal smoothing, and local AI input gamma across dark, normal, and bright/glare scenes.
    inline LightingProfile AnalyzeLighting(const RgbView* rgb,
                                           float arAmbientIntensity,
                                           int baseMinConfidence,
                                           float baseTemporalDecay) {
        LightingProfile out;
        out.ambientIntensity = arAmbientIntensity;
        out.adaptiveMinConfidence = baseMinConfidence;
        out.adaptiveTemporalDecay = baseTemporalDecay;

        const bool hasRgb = (rgb != nullptr) && rgb->Valid();
        if (hasRgb) {
            constexpr int kCols = 32;
            constexpr int kRows = 24;
            constexpr int kTotal = kCols * kRows;
            double sumLuma = 0.0;
            int darkCount = 0;
            int brightCount = 0;
            for (int r = 0; r < kRows; ++r) {
                const float v = (static_cast<float>(r) + 0.5f) / static_cast<float>(kRows);
                for (int c = 0; c < kCols; ++c) {
                    const float u = (static_cast<float>(c) + 0.5f) / static_cast<float>(kCols);
                    const uint8_t l = rgb->LumaNormalized(u, v);
                    sumLuma += static_cast<double>(l);
                    if (l < 32) ++darkCount;
                    if (l > 245) ++brightCount;
                }
            }
            out.meanLuma = static_cast<float>(sumLuma / static_cast<double>(kTotal));
            out.darkFraction = static_cast<float>(darkCount) / static_cast<float>(kTotal);
            out.brightClipFraction = static_cast<float>(brightCount) / static_cast<float>(kTotal);
        }

        const bool hasAmbient = std::isfinite(arAmbientIntensity) && arAmbientIntensity >= 0.0f;

        if ((hasRgb && out.meanLuma < 45.0f) || (hasAmbient && arAmbientIntensity < 0.22f)) {
            out.condition = LIGHT_VERY_DARK;
            out.adaptiveSigmaR = 34.0f;
            out.adaptiveMinConfidence = std::max(64, baseMinConfidence - 36);
            out.adaptiveTemporalDecay = std::min(0.84f, baseTemporalDecay + 0.10f);
            out.aiGamma = 0.58f;
        } else if ((hasRgb && out.meanLuma < 80.0f) || (hasAmbient && arAmbientIntensity < 0.38f)) {
            out.condition = LIGHT_LOW;
            out.adaptiveSigmaR = 26.0f;
            out.adaptiveMinConfidence = std::max(88, baseMinConfidence - 20);
            out.adaptiveTemporalDecay = std::min(0.80f, baseTemporalDecay + 0.06f);
            out.aiGamma = 0.72f;
        } else if ((hasRgb && (out.brightClipFraction > 0.18f || out.meanLuma > 220.0f)) ||
                   (hasAmbient && arAmbientIntensity >= 0.92f)) {
            out.condition = LIGHT_BRIGHT_GLARE;
            out.adaptiveSigmaR = 14.0f;
            out.adaptiveMinConfidence = std::min(192, baseMinConfidence + 20);
            out.adaptiveTemporalDecay = baseTemporalDecay;
            out.aiGamma = 1.15f;
        } else {
            out.condition = LIGHT_NORMAL;
            out.adaptiveSigmaR = 18.0f;
            out.adaptiveMinConfidence = baseMinConfidence;
            out.adaptiveTemporalDecay = baseTemporalDecay;
            out.aiGamma = 1.0f;
        }
        return out;
    }

}
