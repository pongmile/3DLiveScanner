#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "../../common/arcore/depth_ai_fusion.h"

namespace {

    oc::DepthRayBasis MakeBasis(int width, int height) {
        const float halfW = 0.5f;
        const float halfH = 0.5f * static_cast<float>(height) / static_cast<float>(width);
        return {
            {0.0f, 0.0f, 0.0f},
            {-halfW, halfH, -1.0f},
            {(2.0f * halfW) / static_cast<float>(width), 0.0f, 0.0f},
            {0.0f, -(2.0f * halfH) / static_cast<float>(height), 0.0f}
        };
    }

    void TestIrlsHuberAlignmentAndHoleFill() {
        const int gw = 60;
        const int gh = 40;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);

        std::vector<float> gt(total);
        std::vector<float> aiDisp(total);
        std::vector<float> depth(total, 0.0f);
        std::vector<uint8_t> valid(total, 0);
        std::vector<uint8_t> conf(total, 0);

        std::mt19937 rng(2026);
        std::normal_distribution<float> arNoise(0.0f, 0.014f);
        std::uniform_real_distribution<float> uni(0.0f, 1.0f);

        // Affine disparity parameters simulating Depth Anything V3 output:
        // true_inv_z = 0.42 * disp + 0.08  =>  disp = (1/Z - 0.08) / 0.42
        const float trueA = 0.42f;
        const float trueB = 0.08f;

        for (int y = 0; y < gh; ++y) {
            for (int x = 0; x < gw; ++x) {
                const size_t idx = static_cast<size_t>(y * gw + x);
                const float z = 1.2f + 2.2f * (static_cast<float>(x) / static_cast<float>(gw - 1));
                gt[idx] = z;
                aiDisp[idx] = (1.0f / z - trueB) / trueA;

                // Large blank textureless wall hole in center (30% of frame).
                const bool isHole = (x >= 18 && x < 42 && y >= 10 && y < 30);
                if (!isHole) {
                    valid[idx] = 1;
                    conf[idx] = 220;
                    if (uni(rng) < 0.20f) {
                        // 20% heavy outliers
                        depth[idx] = z + (uni(rng) < 0.5f ? 0.65f : -0.45f);
                    } else {
                        depth[idx] = z + arNoise(rng);
                    }
                }
            }
        }

        const oc::AiDepthView ai{aiDisp.data(), gw, gh, true, 5, 19.5f};
        const oc::AiAlignmentResult res = oc::FuseAiDepth(
            ai, depth, valid, conf, nullptr, gw, gh, 5.0f, 0.01f);

        assert(res.valid);
        assert(res.filledCount == 24 * 20); // 100% of blank-wall hole filled!

        double sq = 0.0;
        int n = 0;
        for (int y = 10; y < 30; ++y) {
            for (int x = 18; x < 42; ++x) {
                const size_t idx = static_cast<size_t>(y * gw + x);
                assert(valid[idx] == 1);
                assert(conf[idx] == 145);
                const double e = depth[idx] - gt[idx];
                sq += e * e;
                ++n;
            }
        }
        const float holeRmseMm = static_cast<float>(std::sqrt(sq / static_cast<double>(n)) * 1000.0);
        std::printf("depth_ai_fusion_test: alignRmse=%.2f mm, holeRmse=%.2f mm, inliers=%.2f, filled=%d\n",
                    res.rmseMm, holeRmseMm, res.inlierRatio, res.filledCount);
        assert(holeRmseMm < 15.0f);
    }

    void TestGarbageAiMapRejectedSafely() {
        const int gw = 32;
        const int gh = 24;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        std::vector<float> depth(total, 2.0f);
        std::vector<uint8_t> valid(total, 1);
        std::vector<uint8_t> conf(total, 220);
        std::vector<float> garbage(total);

        std::mt19937 rng(99);
        std::uniform_real_distribution<float> uni(0.1f, 5.0f);
        for (size_t i = 0; i < total; ++i) {
            garbage[i] = uni(rng);
            depth[i] = 1.0f + 2.5f * static_cast<float>(i % gw) / static_cast<float>(gw - 1);
            if (i % 5 == 0) {
                valid[i] = 0;
                depth[i] = 0.0f;
            }
        }
        const std::vector<float> depthBefore = depth;
        const std::vector<uint8_t> validBefore = valid;

        const oc::AiDepthView ai{garbage.data(), gw, gh, true, 6, 35.0f};
        const oc::AiAlignmentResult res = oc::FuseAiDepth(
            ai, depth, valid, conf, nullptr, gw, gh, 5.0f, 0.01f);
        assert(!res.valid);
        assert(depth == depthBefore);
        assert(valid == validBefore);
    }

    void TestSparsePointCloudAlignment() {
        const int w = 64;
        const int h = 48;
        const oc::DepthRayBasis basis = MakeBasis(w, h);
        const float trueA = 0.50f;
        const float trueB = 0.05f;

        std::vector<float> aiDisp(static_cast<size_t>(w * h));
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const float z = 1.5f + 1.5f * (static_cast<float>(x) / static_cast<float>(w - 1));
                aiDisp[static_cast<size_t>(y * w + x)] = (1.0f / z - trueB) / trueA;
            }
        }

        // Generate 60 sparse VIO 3D points lying on the exact same room wall.
        std::vector<oc::Vec4> sparse;
        for (int k = 0; k < 60; ++k) {
            const int x = 4 + (k * 7) % (w - 8);
            const int y = 4 + (k * 11) % (h - 8);
            const float z = 1.5f + 1.5f * (static_cast<float>(x) / static_cast<float>(w - 1));
            const float fx = static_cast<float>(x) + 0.5f;
            const float fy = static_cast<float>(y) + 0.5f;
            sparse.push_back({
                basis.cam.x + (basis.origin.x + basis.dx.x * fx + basis.dy.x * fy) * z,
                basis.cam.y + (basis.origin.y + basis.dx.y * fx + basis.dy.y * fy) * z,
                basis.cam.z + (basis.origin.z + basis.dx.z * fx + basis.dy.z * fy) * z,
                0.9f
            });
        }

        const oc::AiDepthView ai{aiDisp.data(), w, h, true, 5, 22.0f};
        std::vector<oc::Vec4> dense;
        const oc::AiAlignmentResult res = oc::AlignAiToSparsePoints(
            ai, sparse, basis, w, h, 2, 5.0f, dense);
        assert(res.valid);
        assert(dense.size() > 600);
        assert(res.rmseMm < 15.0f);
        std::printf("depth_ai_fusion_test: sparse->dense=%zu pts, alignRmse=%.2f mm\n",
                    dense.size(), res.rmseMm);
    }

}

int main() {
    TestIrlsHuberAlignmentAndHoleFill();
    TestGarbageAiMapRejectedSafely();
    TestSparsePointCloudAlignment();
    std::printf("depth_ai_fusion_test: ALL PASSED\n");
    return 0;
}
