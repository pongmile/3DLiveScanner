#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "../../common/arcore/depth_filter.h"

namespace {

    struct DeviceScenario {
        const char* name;
        int width;
        int height;
        float resolution;
        int bilateralRadius;
        int maxDepthWidth;
        float rawNoiseMm;
        float aiNoiseMm;
        float maxExpectedRmseMm;
    };

    oc::DepthRayBasis MakeBasis(int width, int height, oc::Vec3 cam) {
        const float halfW = 0.5f;
        const float halfH = 0.5f * static_cast<float>(height) / static_cast<float>(width);
        return {
            cam,
            {-halfW, halfH, -1.0f},
            {(2.0f * halfW) / static_cast<float>(width), 0.0f, 0.0f},
            {0.0f, -(2.0f * halfH) / static_cast<float>(height), 0.0f}
        };
    }

    // Returns ground-truth axial depth of a synthetic room corner + tabletop box.
    float SceneDepth(int x, int y, int w, int h, float camZ) {
        const float u = static_cast<float>(x) / static_cast<float>(w - 1);
        const float v = static_cast<float>(y) / static_cast<float>(h - 1);
        // Back wall sloped slightly 2.1m..2.8m relative to z=0.
        float z = 2.1f + 0.7f * u;
        // Foreground tabletop object (1.25m).
        if (u >= 0.30f && u <= 0.62f && v >= 0.42f && v <= 0.78f) {
            z = 1.25f;
        }
        return std::max(0.4f, z + camZ);
    }

    void RunScenario(const DeviceScenario& s) {
        const int w = s.width;
        const int h = s.height;
        const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h);
        const int rowStrideD = w * 2;
        const int rowStrideC = w;

        std::vector<uint8_t> rawBuf(total * 2);
        std::vector<uint8_t> smoothBuf(total * 2);
        std::vector<uint8_t> confBuf(total);
        std::vector<uint8_t> rgba(total * 4);
        std::vector<float> aiDisp(total);
        std::vector<float> gtLast(total);

        std::mt19937 rng(2027);
        std::normal_distribution<float> arNoise(0.0f, s.rawNoiseMm * 0.001f);
        std::normal_distribution<float> aiNoise(0.0f, s.aiNoiseMm * 0.001f);
        std::uniform_real_distribution<float> uni(0.0f, 1.0f);

        oc::TemporalDepthFuser temporal;
        const oc::DepthFilterParams params{s.resolution, 0.0f, 128};
        oc::DepthEnhanceOptions opts;
        opts.guidedFilter = true;
        opts.temporalFusion = true;
        opts.aiFusion = true;
        opts.bilateralRadius = s.bilateralRadius;
        opts.maxDepthMeters = 4.5f;
        opts.maxFlagshipWidth = s.maxDepthWidth;
        opts.temporalDecay = 0.78f;
        opts.temporalMaxWeight = 5.5f;

        float baseRmseMm = 0.0f;
        float enhRmseMm = 0.0f;
        float holeCoveragePct = 0.0f;
        double lastFrameMs = 0.0;

        for (int f = 0; f < 6; ++f) {
            const float camZ = static_cast<float>(f) * 0.015f;
            const oc::DepthRayBasis basis = MakeBasis(w, h, {0.0f, 0.0f, camZ});

            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const size_t idx = static_cast<size_t>(y * w + x);
                    const float zGt = SceneDepth(x, y, w, h, camZ);
                    gtLast[idx] = zGt;

                    // Crisp RGB contrast matches tabletop object boundary.
                    const bool isObj = (x >= w * 30 / 100 && x <= w * 62 / 100 &&
                                        y >= h * 42 / 100 && y <= h * 78 / 100);
                    const uint8_t luma = isObj ? 210 : 65;
                    rgba[idx * 4 + 0] = luma;
                    rgba[idx * 4 + 1] = luma;
                    rgba[idx * 4 + 2] = luma;
                    rgba[idx * 4 + 3] = 255;

                    // Blank wall hole region (15% of frame) where ARCore loses confidence.
                    const bool isBlankHole = (x >= w * 8 / 100 && x < w * 24 / 100 &&
                                              y >= h * 15 / 100 && y < h * 55 / 100);
                    uint16_t mm = 0;
                    uint8_t c = 0;
                    if (!isBlankHole) {
                        float zNoisy = zGt + arNoise(rng);
                        if (uni(rng) < 0.01f) {
                            zNoisy += 0.45f; // flying pixel
                        }
                        mm = static_cast<uint16_t>(std::max(100.0f, std::min(6000.0f, zNoisy * 1000.0f)));
                        c = 220;
                    }
                    rawBuf[idx * 2 + 0] = static_cast<uint8_t>(mm & 0xFF);
                    rawBuf[idx * 2 + 1] = static_cast<uint8_t>((mm >> 8) & 0xFF);
                    smoothBuf[idx * 2 + 0] = rawBuf[idx * 2 + 0];
                    smoothBuf[idx * 2 + 1] = rawBuf[idx * 2 + 1];
                    confBuf[idx] = c;

                    const float zAi = std::max(0.3f, zGt + aiNoise(rng));
                    aiDisp[idx] = (1.0f / zAi - 0.06f) / 0.45f;
                }
            }

            const oc::DepthPlane rawP{rawBuf.data(), static_cast<int32_t>(rawBuf.size()), w, h, rowStrideD, 2};
            const oc::DepthPlane smoothP{smoothBuf.data(), static_cast<int32_t>(smoothBuf.size()), w, h, rowStrideD, 2};
            const oc::DepthPlane confP{confBuf.data(), static_cast<int32_t>(confBuf.size()), w, h, rowStrideC, 1};
            const oc::RgbView rgb{rgba.data(), w, h, w * 4};
            const oc::AiDepthView ai{aiDisp.data(), w, h, true, 5, 18.0f};

            if (f == 5) {
                std::vector<oc::Vec4> basePts;
                oc::ExtractDepthPoints(rawP, confP, &smoothP, basis, params, basePts);
                double sq = 0.0;
                int n = 0;
                for (const oc::Vec4& pt : basePts) {
                    const float zPred = camZ - pt.z;
                    const oc::RayBasisProjector proj(basis);
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    if (!proj.Project({pt.x, pt.y, pt.z}, px, py, pz)) continue;
                    const int ix = std::max(0, std::min(w - 1, static_cast<int>(px + 0.5f)));
                    const int iy = std::max(0, std::min(h - 1, static_cast<int>(py + 0.5f)));
                    const double e = zPred - SceneDepth(ix, iy, w, h, camZ);
                    sq += e * e;
                    ++n;
                }
                baseRmseMm = n > 0 ? static_cast<float>(std::sqrt(sq / n) * 1000.0) : 0.0f;
            }

            std::vector<oc::Vec4> enhPts;
            oc::DepthAccuracyStats stats;
            const auto t0 = std::chrono::steady_clock::now();
            oc::ExtractDepthPointsEnhanced(rawP, confP, &smoothP, basis, params, opts,
                                           &rgb, &ai, &temporal, f * 0.066, enhPts, nullptr, &stats);
            const auto t1 = std::chrono::steady_clock::now();
            lastFrameMs = std::chrono::duration<double, std::milli>(t1 - t0).count();

            if (f == 5) {
                double sq = 0.0;
                int n = 0;
                const oc::RayBasisProjector proj(basis);
                for (const oc::Vec4& pt : enhPts) {
                    const float zPred = camZ - pt.z;
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    if (!proj.Project({pt.x, pt.y, pt.z}, px, py, pz)) continue;
                    const int ix = std::max(0, std::min(w - 1, static_cast<int>(px + 0.5f)));
                    const int iy = std::max(0, std::min(h - 1, static_cast<int>(py + 0.5f)));
                    const double e = zPred - SceneDepth(ix, iy, w, h, camZ);
                    sq += e * e;
                    ++n;
                }
                enhRmseMm = n > 0 ? static_cast<float>(std::sqrt(sq / n) * 1000.0) : 0.0f;
                const int step = oc::ComputeDepthStep(w, s.resolution, s.maxDepthWidth);
                const size_t expectedCells = static_cast<size_t>((w + step - 1) / step) *
                                             static_cast<size_t>((h + step - 1) / step);
                holeCoveragePct = 100.0f * static_cast<float>(enhPts.size()) / static_cast<float>(expectedCells);
                std::printf("[diag] raw=%d aiOk=%d aiFilled=%d spike=%d grazing=%d fused=%d rmse=%.1f inl=%.2f\n",
                            stats.rawValidCount, stats.aiApplied ? 1 : 0, stats.aiFilledCount,
                            stats.spikeRejectedCount, stats.grazingRejectedCount, stats.temporalFusedCount,
                            stats.aiAlignRmseMm, stats.aiInlierRatio);
                std::fflush(stdout);
            }
        }

        std::printf("%-34s | %6.1f mm | %6.1f mm | %6.1f%% | %6.2f ms\n",
                    s.name, baseRmseMm, enhRmseMm, holeCoveragePct, lastFrameMs);
        std::fflush(stdout);
        assert(enhRmseMm <= s.maxExpectedRmseMm);
        assert(enhRmseMm < baseRmseMm);
        assert(holeCoveragePct >= 95.0f);
    }

}

int main() {
    std::printf("Device Profile                     | Base RMSE | v3.3 RMSE | Coverage| Time/Frame\n");
    std::printf("-----------------------------------+-----------+-----------+---------+-----------\n");
    const DeviceScenario scenarios[] = {
        {"Galaxy S26 Ultra (SD8E5, DA3)",     640, 480, 0.005f, 2, 640, 42.0f, 16.0f, 20.0f},
        {"Galaxy S26 (Exynos 2600, DA3)",     480, 360, 0.010f, 2, 640, 46.0f, 18.0f, 20.0f},
        {"Galaxy Z Fold 8 (Unfolded, DA3)",   640, 480, 0.005f, 2, 640, 42.0f, 16.0f, 20.0f},
        {"Galaxy Z Fold 8 (Cover, DA2)",      480, 360, 0.010f, 2, 480, 48.0f, 20.0f, 22.0f},
        {"Pixel 10 Pro (Tensor G5, DA2)",     480, 360, 0.010f, 2, 480, 50.0f, 20.0f, 22.0f},
        {"Mid-range (SD7G4, MiDaS W8A8)",     320, 240, 0.020f, 1, 360, 56.0f, 24.0f, 24.0f},
    };
    for (const DeviceScenario& s : scenarios) {
        RunScenario(s);
    }
    std::printf("-----------------------------------+-----------+-----------+---------+-----------\n");
    std::printf("Reference: Apple LiDAR (0.3-3m)    | 10-30 mm typical RMSE\n");
    std::printf("device_benchmark_test: ALL PASSED\n");
    return 0;
}
