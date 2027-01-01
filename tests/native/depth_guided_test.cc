#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "../../common/arcore/depth_guided.h"

namespace {

    oc::DepthRayBasis MakePinHoleBasis(int width, int height) {
        const float halfW = 0.5f;
        const float halfH = 0.5f * static_cast<float>(height) / static_cast<float>(width);
        return {
            {0.0f, 0.0f, 0.0f},
            {-halfW, halfH, -1.0f},
            {(2.0f * halfW) / static_cast<float>(width), 0.0f, 0.0f},
            {0.0f, -(2.0f * halfH) / static_cast<float>(height), 0.0f}
        };
    }

    float ComputeRmseMm(const std::vector<float>& pred,
                        const std::vector<float>& gt,
                        const std::vector<uint8_t>& valid) {
        double sq = 0.0;
        int n = 0;
        for (size_t i = 0; i < pred.size(); ++i) {
            if (!valid[i]) continue;
            const double e = static_cast<double>(pred[i] - gt[i]);
            sq += e * e;
            ++n;
        }
        return n > 0 ? static_cast<float>(std::sqrt(sq / static_cast<double>(n)) * 1000.0) : 0.0f;
    }

    void TestBilateralDenoisesAndPreservesSharpEdge() {
        const int gw = 64;
        const int gh = 48;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        std::vector<float> gt(total);
        std::vector<float> noisy(total);
        std::vector<uint8_t> valid(total, 1);
        std::vector<uint8_t> conf(total, 220);
        std::vector<uint8_t> rgba(total * 4, 255);

        std::mt19937 rng(42);
        std::normal_distribution<float> noise(0.0f, 0.032f); // 32mm Gaussian noise

        // Left half: foreground wall at 1.20m (bright RGB 210); Right half: background at 2.00m (dark RGB 50).
        for (int y = 0; y < gh; ++y) {
            for (int x = 0; x < gw; ++x) {
                const size_t idx = static_cast<size_t>(y * gw + x);
                const bool isFg = (x < gw / 2);
                gt[idx] = isFg ? 1.20f : 2.00f;
                noisy[idx] = gt[idx] + noise(rng);
                const uint8_t c = isFg ? 210 : 50;
                rgba[idx * 4 + 0] = c;
                rgba[idx * 4 + 1] = c;
                rgba[idx * 4 + 2] = c;
                rgba[idx * 4 + 3] = 255;
            }
        }

        const oc::RgbView rgb{rgba.data(), gw, gh, gw * 4};
        std::vector<float> filtered;
        oc::ApplyJointBilateralFilter(noisy, valid, conf, nullptr, &rgb, gw, gh, 2, 0.01f, filtered);

        const float rawRmse = ComputeRmseMm(noisy, gt, valid);
        const float filtRmse = ComputeRmseMm(filtered, gt, valid);
        std::printf("depth_guided_test: raw=%.2f mm -> filtered=%.2f mm (%.1f%% reduction)\n",
                    rawRmse, filtRmse, 100.0f * (1.0f - filtRmse / rawRmse));
        assert(filtRmse <= rawRmse * 0.50f);

        // Verify sharp 0.8m step edge has minimal bleed across the boundary.
        double fgEdgeErr = 0.0;
        double bgEdgeErr = 0.0;
        for (int y = 4; y < gh - 4; ++y) {
            const size_t fgIdx = static_cast<size_t>(y * gw + (gw / 2 - 1));
            const size_t bgIdx = static_cast<size_t>(y * gw + (gw / 2));
            fgEdgeErr += std::fabs(filtered[fgIdx] - 1.20f);
            bgEdgeErr += std::fabs(filtered[bgIdx] - 2.00f);
        }
        fgEdgeErr = (fgEdgeErr / (gh - 8)) * 1000.0;
        bgEdgeErr = (bgEdgeErr / (gh - 8)) * 1000.0;
        std::printf("depth_guided_test: edge error fg=%.2f mm, bg=%.2f mm\n", fgEdgeErr, bgEdgeErr);
        // No bleed from the opposite 2.0m/1.2m surface (well under 20mm residual noise).
        assert(fgEdgeErr < 20.0);
        assert(bgEdgeErr < 20.0);
    }

    void TestFloorRepairedUntouched() {
        const int gw = 16;
        const int gh = 16;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        std::vector<float> depth(total, 1.50f);
        std::vector<uint8_t> valid(total, 1);
        std::vector<uint8_t> conf(total, 200);
        std::vector<uint8_t> floorState(total, oc::FLOOR_UNTOUCHED);

        const size_t center = static_cast<size_t>(8 * gw + 8);
        depth[center] = 1.54f;
        floorState[center] = oc::FLOOR_REPAIRED;

        std::vector<float> filtered;
        oc::ApplyJointBilateralFilter(depth, valid, conf, &floorState, nullptr, gw, gh, 2, 0.01f, filtered);
        assert(std::fabs(filtered[center] - 1.54f) < 1e-6f);

        std::vector<float> weights;
        const oc::DepthRayBasis basis = MakePinHoleBasis(gw, gh);
        oc::RejectGrazingAndComputeWeights(depth, valid, conf, &floorState, basis, gw, gh, 1, 0.01f, 0.1736f, weights);
        assert(valid[center] == 1);
        assert(std::fabs(weights[center] - 0.85f) < 1e-5f);
    }

    void TestGrazingAngleCurtainRejection() {
        const int gw = 24;
        const int gh = 24;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        std::vector<float> depth(total, 1.50f);
        std::vector<uint8_t> valid(total, 1);
        std::vector<uint8_t> conf(total, 220);

        // Inject a steep silhouette curtain spanning 1.0m -> 2.8m across column 12.
        for (int y = 0; y < gh; ++y) {
            for (int x = 0; x < 12; ++x) depth[static_cast<size_t>(y * gw + x)] = 1.00f;
            depth[static_cast<size_t>(y * gw + 12)] = 1.90f;
            for (int x = 13; x < gw; ++x) depth[static_cast<size_t>(y * gw + x)] = 2.80f;
        }

        const oc::DepthRayBasis basis = MakePinHoleBasis(gw, gh);
        std::vector<float> weights;
        const int rejected = oc::RejectGrazingAndComputeWeights(
            depth, valid, conf, nullptr, basis, gw, gh, 1, 0.01f, 0.1736f, weights);
        std::printf("depth_guided_test: grazing rejected=%d\n", rejected);
        assert(rejected >= 16);
        assert(valid[static_cast<size_t>(12 * gw + 12)] == 0);
        // Flat wall interiors remain untouched with valid positive weights.
        assert(valid[static_cast<size_t>(12 * gw + 4)] == 1);
        assert(weights[static_cast<size_t>(12 * gw + 4)] >= 0.35f);
        assert(weights[static_cast<size_t>(12 * gw + 4)] <= 1.0f);
    }

}

int main() {
    TestBilateralDenoisesAndPreservesSharpEdge();
    TestFloorRepairedUntouched();
    TestGrazingAngleCurtainRejection();
    std::printf("depth_guided_test: ALL PASSED\n");
    return 0;
}
