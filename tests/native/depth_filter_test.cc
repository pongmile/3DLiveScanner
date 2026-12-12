#include <cassert>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../../common/arcore/depth_filter.h"

namespace {

    struct SyntheticFrame {
        int width;
        int height;
        int depthPixelStride;
        int depthRowStride;
        int confPixelStride;
        int confRowStride;
        std::vector<uint8_t> rawBuf;
        std::vector<uint8_t> smoothBuf;
        std::vector<uint8_t> confBuf;

        SyntheticFrame(int w, int h, int dPixelStride = 2, int dRowPad = 0,
                       int cPixelStride = 1, int cRowPad = 0)
            : width(w),
              height(h),
              depthPixelStride(dPixelStride),
              depthRowStride(w * dPixelStride + dRowPad),
              confPixelStride(cPixelStride),
              confRowStride(w * cPixelStride + cRowPad),
              rawBuf(static_cast<size_t>(h) * static_cast<size_t>(depthRowStride), 0xA5),
              smoothBuf(static_cast<size_t>(h) * static_cast<size_t>(depthRowStride), 0x5A),
              confBuf(static_cast<size_t>(h) * static_cast<size_t>(confRowStride), 0xFF) {
            for (int y = 0; y < height; ++y) {
                for (int x = 0; x < width; ++x) {
                    SetRawMm(x, y, 0);
                    SetSmoothMm(x, y, 0);
                    SetConf(x, y, 0);
                }
            }
        }

        void SetRawMm(int x, int y, uint16_t mm) {
            uint8_t* p = rawBuf.data() + y * depthRowStride + x * depthPixelStride;
            p[0] = static_cast<uint8_t>(mm & 0xFF);
            p[1] = static_cast<uint8_t>((mm >> 8) & 0xFF);
        }

        void SetSmoothMm(int x, int y, uint16_t mm) {
            uint8_t* p = smoothBuf.data() + y * depthRowStride + x * depthPixelStride;
            p[0] = static_cast<uint8_t>(mm & 0xFF);
            p[1] = static_cast<uint8_t>((mm >> 8) & 0xFF);
        }

        void SetConf(int x, int y, uint8_t c) {
            confBuf[static_cast<size_t>(y * confRowStride + x * confPixelStride)] = c;
        }

        oc::DepthPlane RawPlane() const {
            return {rawBuf.data(), static_cast<int32_t>(rawBuf.size()),
                    width, height, depthRowStride, depthPixelStride};
        }

        oc::DepthPlane SmoothPlane() const {
            return {smoothBuf.data(), static_cast<int32_t>(smoothBuf.size()),
                    width, height, depthRowStride, depthPixelStride};
        }

        oc::DepthPlane ConfPlane() const {
            return {confBuf.data(), static_cast<int32_t>(confBuf.size()),
                    width, height, confRowStride, confPixelStride};
        }
    };

    // Simple camera at origin looking along -Z; x increases right, y decreases downward in world.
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

    void TestComputeDepthStep() {
        // Ultra (5mm) and Fine (1cm): max width 480
        assert(oc::ComputeDepthStep(160, 0.005f) == 1);
        assert(oc::ComputeDepthStep(480, 0.005f) == 1);
        assert(oc::ComputeDepthStep(480, 0.010f) == 1);
        assert(oc::ComputeDepthStep(480, 0.012f) == 1);
        assert(oc::ComputeDepthStep(960, 0.005f) == 2);

        // Room (2cm): max width 360
        assert(oc::ComputeDepthStep(360, 0.020f) == 1);
        assert(oc::ComputeDepthStep(480, 0.020f) == 1);
        assert(oc::ComputeDepthStep(720, 0.020f) == 2);

        // Fast (4cm / 8cm / unset <= 0): max width 240
        assert(oc::ComputeDepthStep(240, 0.040f) == 1);
        assert(oc::ComputeDepthStep(480, 0.040f) == 2);
        assert(oc::ComputeDepthStep(480, 0.080f) == 2);
        assert(oc::ComputeDepthStep(720, 0.080f) == 3);
        assert(oc::ComputeDepthStep(480, 0.0f) == 2);
        assert(oc::ComputeDepthStep(480, -0.01f) == 2);
        assert(oc::ComputeDepthStep(0, 0.01f) == 1);
    }

    void TestHoleFillingOnSyntheticPlane() {
        const int w = 12;
        const int h = 12;
        SyntheticFrame f(w, h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const uint16_t mm = static_cast<uint16_t>(1500 + x * 40);
                f.SetRawMm(x, y, mm);
                f.SetSmoothMm(x, y, mm);
                f.SetConf(x, y, 220);
            }
        }

        // Carve a 3x3 interior low-confidence hole that agrees with the sloped plane.
        for (int y = 4; y <= 6; ++y) {
            for (int x = 4; x <= 6; ++x) {
                f.SetRawMm(x, y, 0);
                f.SetConf(x, y, 10);
            }
        }

        // Carve another pixel whose smoothed depth disagrees strongly with linear interpolation.
        f.SetRawMm(9, 9, 0);
        f.SetConf(9, 9, 10);
        f.SetSmoothMm(9, 9, 4500);

        const oc::DepthPlane raw = f.RawPlane();
        const oc::DepthPlane scores = f.ConfPlane();
        const oc::DepthPlane smooth = f.SmoothPlane();
        const oc::DepthRayBasis basis = MakePinHoleBasis(w, h);
        const oc::DepthFilterParams params{0.01f, 0.0f, 128};

        std::vector<oc::Vec4> pts;
        oc::ExtractDepthPoints(raw, scores, &smooth, basis, params, pts);

        // 144 total pixels: 9 hole pixels should be filled, (9,9) should be refused -> 143 points.
        assert(pts.size() == 143);
        for (const oc::Vec4& p : pts) {
            assert(p.w == 1.0f);
            assert(p.z < -1.4f && p.z > -2.1f);
        }

        // Without secondary smoothed depth, all 10 low-confidence pixels are skipped -> 134 points.
        oc::ExtractDepthPoints(raw, scores, nullptr, basis, params, pts);
        assert(pts.size() == 134);
    }

    void TestFlyingPixelOutlierRejection() {
        const int w = 10;
        const int h = 10;
        SyntheticFrame f(w, h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                f.SetRawMm(x, y, 2000);
                f.SetSmoothMm(x, y, 2000);
                f.SetConf(x, y, 240);
            }
        }

        // 1. Isolated high-confidence flying pixel spike at (5,5): 2.0m neighbors vs 2.6m spike.
        f.SetRawMm(5, 5, 2600);
        f.SetSmoothMm(5, 5, 2600);

        // 2. Silhouette discontinuity: left half at 1.0m, right half at 2.0m,
        //    mixed pixel at (2, 5) set to 1.5m (exact midpoint between 1.0m and 2.0m!).
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < 2; ++x) {
                f.SetRawMm(x, y, 1000);
                f.SetSmoothMm(x, y, 1000);
            }
        }
        // Make (2, 5) have left=(1,5)=1.0m, right=(3,5)=2.0m, up=(2,4)=2.0m, down=(2,6)=2.0m,
        // and pixel itself at 1.5m -> differs from all 4 valid neighbors by 0.5m > 0.08m!
        f.SetRawMm(2, 5, 1500);
        f.SetSmoothMm(2, 5, 1500);

        const oc::DepthPlane raw = f.RawPlane();
        const oc::DepthPlane scores = f.ConfPlane();
        const oc::DepthPlane smooth = f.SmoothPlane();
        const oc::DepthRayBasis basis = MakePinHoleBasis(w, h);
        const oc::DepthFilterParams params{0.01f, 0.0f, 128};

        // Test without smoothed depth: 2 spikes rejected -> 98 points.
        std::vector<oc::Vec4> pts;
        oc::ExtractDepthPoints(raw, scores, nullptr, basis, params, pts);
        assert(pts.size() == 98);
        for (const oc::Vec4& p : pts) {
            assert(std::fabs(p.z + 1.0f) < 0.01f || std::fabs(p.z + 2.0f) < 0.01f);
        }

        // Test WITH smoothed depth: neither spike nor mixed silhouette pixel is resurrected!
        oc::ExtractDepthPoints(raw, scores, &smooth, basis, params, pts);
        assert(pts.size() == 98);
        for (const oc::Vec4& p : pts) {
            assert(std::fabs(p.z + 1.0f) < 0.01f || std::fabs(p.z + 2.0f) < 0.01f);
        }

        // Thin 1-pixel vertical pole (isolated from background) must NOT be erased!
        SyntheticFrame pole(7, 7);
        for (int y = 1; y <= 5; ++y) {
            pole.SetRawMm(3, y, 1200);
            pole.SetConf(3, y, 240);
        }
        // Also an isolated single valid pixel with 0 neighbors must NOT be erased.
        pole.SetRawMm(0, 0, 1800);
        pole.SetConf(0, 0, 240);

        oc::ExtractDepthPoints(pole.RawPlane(), pole.ConfPlane(), nullptr,
                               MakePinHoleBasis(7, 7), params, pts);
        assert(pts.size() == 6);
    }

    void TestSpatialGridWallValidation() {
        // Construct a synthetic scene with:
        // - A vertical wall at constant z = -2.0m along columns x = 4..6:
        //   - Bottom rows y = 7..9 have high confidence (valid anchors -> mark edge at y = 7).
        //   - Upper rows y = 3..6 have low confidence and smoothed depth = 2.0m (same x, z!).
        // - A high reference ceiling feature at x = 0, y = 0, z = -2.0m so maxY is above the wall.
        // - An unanchored refused point at x = 11, y = 4 with smoothed depth = 3.5m (far in XZ
        //   from all edges) that must NOT be accepted.
        const int w = 12;
        const int h = 10;
        SyntheticFrame f(w, h);

        // Ceiling reference point establishing maxY above row 3.
        f.SetRawMm(0, 0, 2000);
        f.SetSmoothMm(0, 0, 2000);
        f.SetConf(0, 0, 240);

        // Lower high-confidence wall band (rows 7..9, cols 4..6).
        for (int y = 7; y <= 9; ++y) {
            for (int x = 4; x <= 6; ++x) {
                f.SetRawMm(x, y, 2000);
                f.SetSmoothMm(x, y, 2000);
                f.SetConf(x, y, 240);
            }
        }

        // Upper low-confidence wall band (rows 3..6, cols 4..6) — only `down` neighbor exists.
        for (int y = 3; y <= 6; ++y) {
            for (int x = 4; x <= 6; ++x) {
                f.SetRawMm(x, y, 0);
                f.SetSmoothMm(x, y, 2000);
                f.SetConf(x, y, 10);
            }
        }

        // Distant unanchored low-confidence point at (11, 4) with z = -3.5m.
        f.SetRawMm(11, 4, 0);
        f.SetSmoothMm(11, 4, 3500);
        f.SetConf(11, 4, 10);

        const oc::DepthRayBasis basis = MakePinHoleBasis(w, h);
        const oc::DepthFilterParams params{0.02f, 0.0f, 128};

        std::vector<oc::Vec4> pts;
        oc::ExtractDepthPoints(f.RawPlane(), f.ConfPlane(), nullptr, basis, params, pts);
        // Without secondary depth: 1 ceiling + 9 lower wall = 10 points.
        assert(pts.size() == 10);

        // With secondary depth: upper wall points (rows 3..6, cols 4..6 = 12 points)
        // share identical X and Z with edge anchors at row 7 (within maxError = 0.06m),
        // have r.y > edge.y and r.y < maxY, so they are validated via the spatial hash grid!
        // Meanwhile (11, 4) at z = -3.5m has no nearby edge anchor and must be rejected.
        const oc::DepthPlane smooth = f.SmoothPlane();
        oc::ExtractDepthPoints(f.RawPlane(), f.ConfPlane(), &smooth, basis, params, pts);
        assert(pts.size() == 22);
        for (const oc::Vec4& p : pts) {
            assert(std::fabs(p.z + 2.0f) < 0.02f);
        }
    }

    void TestZeroConfidenceInvalidAndStridePadding() {
        // 1. All zero confidence -> 0 points.
        SyntheticFrame empty(8, 8);
        std::vector<oc::Vec4> pts;
        const oc::DepthFilterParams params{0.01f, 0.0f, 128};
        oc::ExtractDepthPoints(empty.RawPlane(), empty.ConfPlane(), nullptr,
                               MakePinHoleBasis(8, 8), params, pts);
        assert(pts.empty());

        // 2. Mismatched dimensions -> safely returns 0 points.
        SyntheticFrame other(6, 8);
        oc::ExtractDepthPoints(empty.RawPlane(), other.ConfPlane(), nullptr,
                               MakePinHoleBasis(8, 8), params, pts);
        assert(pts.empty());

        // 3. Stride-padded buffers (depth pixelStride=3, rowPad=7; conf pixelStride=2, rowPad=5).
        //    Padding bytes are initialized to 0xA5/0x5A/0xFF so any stride bug corrupts values!
        SyntheticFrame padded(8, 6, 3, 7, 2, 5);
        for (int y = 0; y < 6; ++y) {
            for (int x = 0; x < 8; ++x) {
                padded.SetRawMm(x, y, 1750);
                padded.SetSmoothMm(x, y, 1760);
                padded.SetConf(x, y, 200);
            }
        }
        const oc::DepthPlane smooth = padded.SmoothPlane();
        oc::ExtractDepthPoints(padded.RawPlane(), padded.ConfPlane(), &smooth,
                               MakePinHoleBasis(8, 6), params, pts);
        assert(pts.size() == 48);
        for (const oc::Vec4& p : pts) {
            // Smoothed noise filter pulls 1.75m -> 1.76m since |1.75 - 1.76| = 0.01 < maxError (0.03).
            assert(std::fabs(p.z + 1.76f) < 1e-4f);
        }
    }

    void TestLargeFramePerformance() {
        const int w = 480;
        const int h = 360;
        SyntheticFrame f(w, h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const uint16_t mm = static_cast<uint16_t>(1200 + (x / 2));
                f.SetRawMm(x, y, mm);
                f.SetSmoothMm(x, y, mm);
                // Put realistic interior holes and top-corner wall regions across the frame.
                const bool isHole = (x >= 180 && x < 240 && y >= 100 && y < 220);
                const bool isTopWall = (x >= 0 && x < 80 && y >= 0 && y < 80);
                if (isHole || isTopWall) {
                    f.SetRawMm(x, y, 0);
                    f.SetConf(x, y, 32);
                } else {
                    f.SetConf(x, y, 220);
                }
            }
        }
        // Inject a few flying pixels.
        f.SetRawMm(300, 180, 4500);
        f.SetRawMm(350, 200, 4800);

        const oc::DepthPlane raw = f.RawPlane();
        const oc::DepthPlane scores = f.ConfPlane();
        const oc::DepthPlane smooth = f.SmoothPlane();
        const oc::DepthRayBasis basis = MakePinHoleBasis(w, h);
        const oc::DepthFilterParams params{0.005f, 0.0f, 128};

        std::vector<oc::Vec4> pts;
        const auto t0 = std::chrono::steady_clock::now();
        oc::ExtractDepthPoints(raw, scores, &smooth, basis, params, pts);
        const auto t1 = std::chrono::steady_clock::now();
        const double ms =
            std::chrono::duration<double, std::milli>(t1 - t0).count();

        // Full 480x360 = 172,800 pixels minus 2 flying pixels (and top wall holes may be partially
        // validated); must produce > 165,000 points cleanly and quickly.
        assert(pts.size() > 165000);
        assert(pts.size() <= static_cast<size_t>(w * h - 2));
        // Sanity upper bound (even under unoptimized -O0 debug builds on CI, O(W*H) completes fast).
        assert(ms < 5000.0);
        std::printf("depth_filter_test: 480x360 extracted %zu points in %.2f ms\n",
                    pts.size(), ms);
    }

}

int main() {
    TestComputeDepthStep();
    TestHoleFillingOnSyntheticPlane();
    TestFlyingPixelOutlierRejection();
    TestSpatialGridWallValidation();
    TestZeroConfidenceInvalidAndStridePadding();
    TestLargeFramePerformance();
    std::printf("depth_filter_test: ALL PASSED\n");
    return 0;
}
