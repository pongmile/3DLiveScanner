#pragma once

#include <algorithm>
#include <cstdint>
#include <vector>

namespace oc {

    struct CameraCandidate {
        int index;
        int texWidth;
        int texHeight;
        int imgWidth;
        int imgHeight;
        int minFps;
        int maxFps;
        bool hasDepthSensor;
        bool isFront;
    };

    namespace detail {
        inline int64_t ScoreCameraCandidate(const CameraCandidate& c, bool preferDepthSensor) {
            constexpr int64_t kMaxDim = 16384;
            constexpr int64_t kFhdPixels = 1920LL * 1080LL;
            constexpr int64_t kUhdPixels = 3840LL * 2160LL;
            constexpr int64_t kCpuSweetMin = 640LL * 480LL;
            constexpr int64_t kCpuSweetMax = 1280LL * 720LL;

            const int64_t tw = std::max<int64_t>(0, std::min<int64_t>(c.texWidth, kMaxDim));
            const int64_t th = std::max<int64_t>(0, std::min<int64_t>(c.texHeight, kMaxDim));
            const int64_t iw = std::max<int64_t>(0, std::min<int64_t>(c.imgWidth, kMaxDim));
            const int64_t ih = std::max<int64_t>(0, std::min<int64_t>(c.imgHeight, kMaxDim));

            const int64_t texPixels = tw * th;
            const int64_t imgPixels = iw * ih;

            // 1. FPS tier: strongly prefer >= 60fps for smoother tracking and lower motion blur.
            int64_t score = 0;
            if (c.maxFps >= 60) {
                score += 1000000000LL;
            } else if (c.maxFps >= 30) {
                score += 500000000LL;
            } else if (c.maxFps > 0) {
                score += static_cast<int64_t>(c.maxFps) * 10000000LL;
            }

            // 2. GPU texture resolution: prefer sharper texture up to 1080p, plus modest bonus up to 4K.
            const int64_t fhdPart = std::min(texPixels, kFhdPixels);
            const int64_t uhdPart = std::max<int64_t>(0, std::min(texPixels, kUhdPixels) - kFhdPixels);
            score += fhdPart * 100LL + uhdPart * 5LL;

            // 3. CPU image resolution: prefer 640x480..1280x720 sweet spot so ARCore VIO stays fast
            // without wasting battery/thermal budget on 4K CPU image analysis.
            if (imgPixels >= kCpuSweetMin && imgPixels <= kCpuSweetMax) {
                score += 40000000LL;
                // Gentle tie-breaker toward leaner CPU stream inside the sweet spot.
                score -= imgPixels / 1000LL;
            } else if (imgPixels > 0 && imgPixels <= kFhdPixels) {
                score += 15000000LL;
                score -= imgPixels / 1000LL;
            } else if (imgPixels > kFhdPixels) {
                score -= 50000000LL;
                score -= std::min(imgPixels, kUhdPixels) / 1000LL;
            }

            // Small tie-breakers for FPS headroom and avoiding unneeded depth sensor when not requested.
            score += static_cast<int64_t>(std::max(0, std::min(c.maxFps, 240))) * 10LL;
            score += static_cast<int64_t>(std::max(0, std::min(c.minFps, 240)));
            if (!preferDepthSensor && !c.hasDepthSensor) {
                score += 5LL;
            }
            return score;
        }
    }

    // Selects the optimal ARCore camera configuration index from supported candidates.
    // Returns candidate.index of the best configuration, or -1 if no matching camera exists.
    inline int SelectBestCameraConfig(const std::vector<CameraCandidate>& candidates,
                                      bool front,
                                      bool preferDepthSensor) {
        std::vector<const CameraCandidate*> eligible;
        eligible.reserve(candidates.size());

        bool anyDepthSensor = false;
        for (const CameraCandidate& c : candidates) {
            if (c.isFront != front) continue;
            eligible.push_back(&c);
            if (c.hasDepthSensor) anyDepthSensor = true;
        }
        if (eligible.empty()) return -1;

        const bool requireDepth = !front && preferDepthSensor && anyDepthSensor;

        int bestIndex = -1;
        int64_t bestScore = 0;
        bool hasBest = false;

        for (const CameraCandidate* c : eligible) {
            if (requireDepth && !c->hasDepthSensor) continue;
            const int64_t s = detail::ScoreCameraCandidate(*c, preferDepthSensor);
            if (!hasBest || s > bestScore) {
                hasBest = true;
                bestScore = s;
                bestIndex = c->index;
            }
        }
        return bestIndex;
    }

}
