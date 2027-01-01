#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace oc {

    struct Vec2 {
        float x;
        float y;
    };

    struct Vec3 {
        float x;
        float y;
        float z;
    };

    struct Vec4 {
        float x;
        float y;
        float z;
        float w;
    };

    // Column-major 4x4 matrix matching OpenGL / GLM layout.
    struct Mat4 {
        float m[16];
    };

    // World space ray of the depth pixel (x, y): origin + dx * (x + 0.5) + dy * (y + 0.5).
    // Rays have a unit length along the camera axis, multiply them by the axial depth.
    struct DepthRayBasis {
        Vec3 cam;
        Vec3 origin;
        Vec3 dx;
        Vec3 dy;
    };

    // Non-owning view over an RGBA8 guide image aligned with the depth camera frame.
    struct RgbView {
        const uint8_t* rgba;
        int width;
        int height;
        int rowStride;

        bool Valid() const {
            return rgba != nullptr && width > 0 && height > 0 && rowStride >= width * 4;
        }

        uint8_t LumaNormalized(float u, float v) const {
            if (!Valid()) return 0;
            const float cu = std::max(0.0f, std::min(1.0f, u));
            const float cv = std::max(0.0f, std::min(1.0f, v));
            const float fx = cu * static_cast<float>(width - 1);
            const float fy = cv * static_cast<float>(height - 1);
            const int x0 = static_cast<int>(fx);
            const int y0 = static_cast<int>(fy);
            const int x1 = std::min(width - 1, x0 + 1);
            const int y1 = std::min(height - 1, y0 + 1);
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);

            auto lumaAt = [&](int px, int py) -> float {
                const uint8_t* p = rgba + static_cast<size_t>(py) * static_cast<size_t>(rowStride) +
                                   static_cast<size_t>(px) * 4;
                return static_cast<float>((77 * static_cast<int>(p[0]) +
                                           150 * static_cast<int>(p[1]) +
                                           29 * static_cast<int>(p[2])) >> 8);
            };

            const float l00 = lumaAt(x0, y0);
            const float l10 = lumaAt(x1, y0);
            const float l01 = lumaAt(x0, y1);
            const float l11 = lumaAt(x1, y1);
            const float top = l00 + (l10 - l00) * tx;
            const float bot = l01 + (l11 - l01) * tx;
            const float val = top + (bot - top) * ty;
            return static_cast<uint8_t>(std::max(0.0f, std::min(255.0f, val + 0.5f)));
        }
    };

    // Non-owning view over a monocular AI depth/disparity map.
    // backendCode: 5 = NPU, 6 = GPU, 7 = CPU.
    struct AiDepthView {
        const float* data;
        int width;
        int height;
        bool isInverseDepth;
        int backendCode;
        float inferenceMs;

        bool Valid() const {
            return data != nullptr && width > 0 && height > 0;
        }

        float SampleBilinear(float u, float v) const {
            if (!Valid()) return 0.0f;
            const float cu = std::max(0.0f, std::min(1.0f, u));
            const float cv = std::max(0.0f, std::min(1.0f, v));
            const float fx = cu * static_cast<float>(width - 1);
            const float fy = cv * static_cast<float>(height - 1);
            const int x0 = static_cast<int>(fx);
            const int y0 = static_cast<int>(fy);
            const int x1 = std::min(width - 1, x0 + 1);
            const int y1 = std::min(height - 1, y0 + 1);
            const float tx = fx - static_cast<float>(x0);
            const float ty = fy - static_cast<float>(y0);

            const float v00 = data[static_cast<size_t>(y0) * static_cast<size_t>(width) + static_cast<size_t>(x0)];
            const float v10 = data[static_cast<size_t>(y0) * static_cast<size_t>(width) + static_cast<size_t>(x1)];
            const float v01 = data[static_cast<size_t>(y1) * static_cast<size_t>(width) + static_cast<size_t>(x0)];
            const float v11 = data[static_cast<size_t>(y1) * static_cast<size_t>(width) + static_cast<size_t>(x1)];
            if (!std::isfinite(v00) || !std::isfinite(v10) ||
                !std::isfinite(v01) || !std::isfinite(v11)) {
                return std::isfinite(v00) ? v00 : 0.0f;
            }
            const float top = v00 + (v10 - v00) * tx;
            const float bot = v01 + (v11 - v01) * tx;
            return top + (bot - top) * ty;
        }
    };

    struct DepthAccuracyStats {
        int rawValidCount;
        int aiFilledCount;
        int temporalFusedCount;
        int grazingRejectedCount;
        int spikeRejectedCount;
        float aiAlignRmseMm;
        float aiInlierRatio;
        float poseRefineShiftMm;
        bool aiApplied;

        DepthAccuracyStats()
            : rawValidCount(0),
              aiFilledCount(0),
              temporalFusedCount(0),
              grazingRejectedCount(0),
              spikeRejectedCount(0),
              aiAlignRmseMm(-1.0f),
              aiInlierRatio(0.0f),
              poseRefineShiftMm(0.0f),
              aiApplied(false) {}
    };

    // Closed-form inverse of M = [dx, dy, origin] used to project world points back into a
    // DepthRayBasis grid without any NDC/UV Y-flip ambiguity across display rotations or foldables.
    struct RayBasisProjector {
        float inv[9]; // row-major 3x3 inverse of columns (dx, dy, origin)
        Vec3 cam;
        bool valid;

        explicit RayBasisProjector(const DepthRayBasis& basis) : cam(basis.cam), valid(false) {
            const float a00 = basis.dx.x, a01 = basis.dy.x, a02 = basis.origin.x;
            const float a10 = basis.dx.y, a11 = basis.dy.y, a12 = basis.origin.y;
            const float a20 = basis.dx.z, a21 = basis.dy.z, a22 = basis.origin.z;

            const float c00 = a11 * a22 - a12 * a21;
            const float c01 = a12 * a20 - a10 * a22;
            const float c02 = a10 * a21 - a11 * a20;

            const float det = a00 * c00 + a01 * c01 + a02 * c02;
            if (!std::isfinite(det) || std::fabs(det) < 1e-12f) {
                for (int i = 0; i < 9; ++i) inv[i] = 0.0f;
                return;
            }
            const float invDet = 1.0f / det;

            inv[0] = c00 * invDet;
            inv[1] = (a02 * a21 - a01 * a22) * invDet;
            inv[2] = (a01 * a12 - a02 * a11) * invDet;
            inv[3] = c01 * invDet;
            inv[4] = (a00 * a22 - a02 * a20) * invDet;
            inv[5] = (a02 * a10 - a00 * a12) * invDet;
            inv[6] = c02 * invDet;
            inv[7] = (a01 * a20 - a00 * a21) * invDet;
            inv[8] = (a00 * a11 - a01 * a10) * invDet;
            valid = true;
        }

        // Projects a world-space point into continuous pixel coordinates (outPx, outPy) and
        // axial depth outZ. Returns false if behind the camera or degenerate.
        bool Project(const Vec3& pWorld, float& outPx, float& outPy, float& outZ) const {
            if (!valid) return false;
            const float rx = pWorld.x - cam.x;
            const float ry = pWorld.y - cam.y;
            const float rz = pWorld.z - cam.z;
            const float z = inv[6] * rx + inv[7] * ry + inv[8] * rz;
            if (z <= 0.05f || !std::isfinite(z)) return false;
            const float fx = (inv[0] * rx + inv[1] * ry + inv[2] * rz) / z - 0.5f;
            const float fy = (inv[3] * rx + inv[4] * ry + inv[5] * rz) / z - 0.5f;
            if (!std::isfinite(fx) || !std::isfinite(fy)) return false;
            outPx = fx;
            outPy = fy;
            outZ = z;
            return true;
        }
    };
}
