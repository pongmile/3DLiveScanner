#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

#include "../../common/arcore/depth_temporal.h"

namespace {

    oc::DepthRayBasis MakeBasis(int width, int height, oc::Vec3 cam, bool rotated90 = false) {
        const float halfW = 0.5f;
        const float halfH = 0.5f * static_cast<float>(height) / static_cast<float>(width);
        if (!rotated90) {
            return {
                cam,
                {-halfW, halfH, -1.0f},
                {(2.0f * halfW) / static_cast<float>(width), 0.0f, 0.0f},
                {0.0f, -(2.0f * halfH) / static_cast<float>(height), 0.0f}
            };
        }
        // Rotated 90 deg basis simulating a portrait/rotated foldable display.
        return {
            cam,
            {-halfH, -halfW, -1.0f},
            {0.0f, (2.0f * halfW) / static_cast<float>(width), 0.0f},
            {(2.0f * halfH) / static_cast<float>(height), 0.0f, 0.0f}
        };
    }

    void TestRayBasisProjectorRoundTrip() {
        const int w = 64;
        const int h = 48;
        for (int rot = 0; rot < 2; ++rot) {
            const oc::DepthRayBasis basis = MakeBasis(w, h, {0.3f, -0.1f, 0.2f}, rot == 1);
            const oc::RayBasisProjector proj(basis);
            assert(proj.valid);
            for (int y = 2; y < h - 2; y += 7) {
                for (int x = 2; x < w - 2; x += 9) {
                    const float zGt = 1.85f + 0.01f * static_cast<float>(x);
                    const float fx = static_cast<float>(x) + 0.5f;
                    const float fy = static_cast<float>(y) + 0.5f;
                    const oc::Vec3 pWorld{
                        basis.cam.x + (basis.origin.x + basis.dx.x * fx + basis.dy.x * fy) * zGt,
                        basis.cam.y + (basis.origin.y + basis.dx.y * fx + basis.dy.y * fy) * zGt,
                        basis.cam.z + (basis.origin.z + basis.dx.z * fx + basis.dy.z * fy) * zGt
                    };
                    float px = 0.0f, py = 0.0f, pz = 0.0f;
                    assert(proj.Project(pWorld, px, py, pz));
                    assert(std::fabs(px - static_cast<float>(x)) < 1e-3f);
                    assert(std::fabs(py - static_cast<float>(y)) < 1e-3f);
                    assert(std::fabs(pz - zGt) < 1e-3f);
                }
            }
        }
    }

    void TestMultiFrameNoiseReduction() {
        const int gw = 48;
        const int gh = 36;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        const float wallZ = -2.20f;

        std::mt19937 rng(1337);
        std::normal_distribution<float> noise(0.0f, 0.029f); // ~29mm ARCore raw noise

        oc::TemporalDepthFuser fuser;
        float firstRmseMm = 0.0f;
        float lastRmseMm = 0.0f;
        int lastFused = 0;

        for (int frame = 0; frame < 10; ++frame) {
            const float camZ = static_cast<float>(frame) * 0.02f; // smooth forward dolly
            const float camX = static_cast<float>(frame) * 0.015f;
            const oc::DepthRayBasis basis = MakeBasis(gw, gh, {camX, 0.0f, camZ}, false);
            const float gtDepth = camZ - wallZ;

            std::vector<float> depth(total);
            std::vector<uint8_t> valid(total, 1);
            std::vector<float> weight(total, 1.0f);
            for (size_t i = 0; i < total; ++i) {
                depth[i] = gtDepth + noise(rng);
            }

            if (frame == 0) {
                double sq = 0.0;
                for (size_t i = 0; i < total; ++i) {
                    const double e = depth[i] - gtDepth;
                    sq += e * e;
                }
                firstRmseMm = static_cast<float>(std::sqrt(sq / static_cast<double>(total)) * 1000.0);
            }

            fuser.Fuse(depth, valid, weight, nullptr, basis, gw, gh, 1,
                       frame * 0.066, 0.80f, 6.0f, lastFused);

            if (frame == 9) {
                double sq = 0.0;
                int n = 0;
                for (int y = 2; y < gh - 2; ++y) {
                    for (int x = 2; x < gw - 2; ++x) {
                        const size_t idx = static_cast<size_t>(y * gw + x);
                        const double e = depth[idx] - gtDepth;
                        sq += e * e;
                        ++n;
                    }
                }
                lastRmseMm = static_cast<float>(std::sqrt(sq / static_cast<double>(n)) * 1000.0);
            }
        }

        std::printf("depth_temporal_test: frame0=%.2f mm -> frame9=%.2f mm (fused=%d)\n",
                    firstRmseMm, lastRmseMm, lastFused);
        assert(firstRmseMm > 24.0f);
        assert(lastRmseMm < 15.0f);
        assert(lastFused > static_cast<int>(total / 2));
    }

    void TestDynamicObjectNoGhosting() {
        const int gw = 20;
        const int gh = 20;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        const oc::DepthRayBasis basis = MakeBasis(gw, gh, {0.0f, 0.0f, 0.0f}, false);
        oc::TemporalDepthFuser fuser;
        int fused = 0;

        // Frame 0: wall at 2.00m.
        std::vector<float> d0(total, 2.00f);
        std::vector<uint8_t> v0(total, 1);
        std::vector<float> w0(total, 1.0f);
        fuser.Fuse(d0, v0, w0, nullptr, basis, gw, gh, 1, 0.0, 0.75f, 4.5f, fused);

        // Frame 1: dynamic person steps in front at 1.10m inside center patch.
        std::vector<float> d1(total, 2.00f);
        std::vector<uint8_t> v1(total, 1);
        std::vector<float> w1(total, 1.0f);
        for (int y = 6; y <= 13; ++y) {
            for (int x = 6; x <= 13; ++x) {
                d1[static_cast<size_t>(y * gw + x)] = 1.10f;
            }
        }
        fuser.Fuse(d1, v1, w1, nullptr, basis, gw, gh, 1, 0.05, 0.75f, 4.5f, fused);

        // Center patch MUST remain exactly 1.10m (no 2.0m ghost average).
        assert(std::fabs(d1[static_cast<size_t>(10 * gw + 10)] - 1.10f) < 1e-4f);
        assert(w1[static_cast<size_t>(10 * gw + 10)] <= 1.05f);
    }

}

int main() {
    TestRayBasisProjectorRoundTrip();
    TestMultiFrameNoiseReduction();
    TestDynamicObjectNoGhosting();
    std::printf("depth_temporal_test: ALL PASSED\n");
    return 0;
}
