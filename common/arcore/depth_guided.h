#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "depth_floor.h"
#include "depth_types.h"

namespace oc {

    // RGB-guided joint bilateral filter that suppresses high-frequency depth noise on flat walls
    // and tabletops while strictly preserving sharp depth discontinuities and color edges.
    inline void ApplyJointBilateralFilter(const std::vector<float>& inDepth,
                                          const std::vector<uint8_t>& valid,
                                          const std::vector<uint8_t>& confidence,
                                          const std::vector<uint8_t>* floorState,
                                          const RgbView* rgb,
                                          int gw,
                                          int gh,
                                          int radius,
                                          float resolution,
                                          std::vector<float>& outDepth,
                                          float sigmaR = 18.0f) {
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        outDepth = inDepth;
        if (gw <= 0 || gh <= 0 || inDepth.size() != total || valid.size() != total) return;

        const int r = std::max(1, std::min(2, radius));
        const float safeRes = (resolution > 0.0f) ? resolution : 0.01f;
        const bool hasRgb = (rgb != nullptr) && rgb->Valid();
        const bool hasConf = confidence.size() == total;
        const bool hasFloor = (floorState != nullptr) && (floorState->size() == total);

        std::vector<float> luma;
        if (hasRgb) {
            luma.resize(total);
            const float invW = (gw > 1) ? (1.0f / static_cast<float>(gw - 1)) : 0.0f;
            const float invH = (gh > 1) ? (1.0f / static_cast<float>(gh - 1)) : 0.0f;
            for (int gy = 0; gy < gh; ++gy) {
                const float v = static_cast<float>(gy) * invH;
                const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
                for (int gx = 0; gx < gw; ++gx) {
                    const float u = static_cast<float>(gx) * invW;
                    luma[rowBase + static_cast<size_t>(gx)] = static_cast<float>(rgb->LumaNormalized(u, v));
                }
            }
        }

        const float sigmaS = (r <= 1) ? 1.0f : 1.5f;
        const float invTwoSigmaS2 = 1.0f / (2.0f * sigmaS * sigmaS);
        const float safeSigmaR = std::max(8.0f, std::min(50.0f, sigmaR));
        const float invTwoSigmaR2 = 1.0f / (2.0f * safeSigmaR * safeSigmaR);

        // Precompute spatial Gaussian kernel weights for the (2r+1)x(2r+1) window.
        float spatialKernel[25];
        const int side = 2 * r + 1;
        for (int dy = -r; dy <= r; ++dy) {
            for (int dx = -r; dx <= r; ++dx) {
                const float d2 = static_cast<float>(dx * dx + dy * dy);
                spatialKernel[(dy + r) * side + (dx + r)] = std::exp(-d2 * invTwoSigmaS2);
            }
        }

        for (int gy = 0; gy < gh; ++gy) {
            const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
            const int yMin = std::max(0, gy - r);
            const int yMax = std::min(gh - 1, gy + r);
            for (int gx = 0; gx < gw; ++gx) {
                const size_t idx = rowBase + static_cast<size_t>(gx);
                if (!valid[idx]) continue;
                if (hasFloor && (*floorState)[idx] == FLOOR_REPAIRED) continue;

                const float dCenter = inDepth[idx];
                if (dCenter <= 0.0f) continue;

                const float sigmaD = std::max(0.038f, std::max(safeRes * 2.5f, 0.032f * dCenter));
                const float maxDiff = 3.0f * sigmaD;
                const float invTwoSigmaD2 = 1.0f / (2.0f * sigmaD * sigmaD);
                const float lCenter = hasRgb ? luma[idx] : 0.0f;

                const int xMin = std::max(0, gx - r);
                const int xMax = std::min(gw - 1, gx + r);

                float sumW = 0.0f;
                float sumD = 0.0f;
                for (int ny = yMin; ny <= yMax; ++ny) {
                    const size_t nRow = static_cast<size_t>(ny) * static_cast<size_t>(gw);
                    const int kRow = (ny - gy + r) * side;
                    for (int nx = xMin; nx <= xMax; ++nx) {
                        const size_t nIdx = nRow + static_cast<size_t>(nx);
                        if (!valid[nIdx]) continue;
                        const float dn = inDepth[nIdx];
                        if (dn <= 0.0f) continue;
                        const float dd = dn - dCenter;
                        if (std::fabs(dd) > maxDiff) continue;

                        float w = spatialKernel[kRow + (nx - gx + r)] *
                                  std::exp(-(dd * dd) * invTwoSigmaD2);
                        if (hasRgb) {
                            const float ln = luma[nIdx];
                            const float dl = ln - lCenter;
                            w *= std::exp(-(dl * dl) * invTwoSigmaR2);
                            // Glare protection: avoid bleeding blown-out specular highlights or windows.
                            if (ln >= 248.0f && lCenter < 240.0f) {
                                w *= 0.2f;
                            }
                        }
                        if (hasConf) {
                            w *= 0.25f + 0.75f * (static_cast<float>(confidence[nIdx]) * (1.0f / 255.0f));
                        }
                        sumW += w;
                        sumD += w * dn;
                    }
                }
                if (sumW > 1e-6f) {
                    outDepth[idx] = sumD / sumW;
                }
            }
        }
    }

    // Rejects stretched silhouette curtains at extreme grazing angles and computes calibrated
    // per-point fusion weights in [0.35, 1.0] from confidence, range, and surface incidence angle.
    inline int RejectGrazingAndComputeWeights(const std::vector<float>& depth,
                                              std::vector<uint8_t>& valid,
                                              const std::vector<uint8_t>& confidence,
                                              const std::vector<uint8_t>* floorState,
                                              const DepthRayBasis& basis,
                                              int gw,
                                              int gh,
                                              int step,
                                              float resolution,
                                              float grazingCosMin,
                                              std::vector<float>& outWeights) {
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        outWeights.assign(total, 0.0f);
        if (gw <= 0 || gh <= 0 || depth.size() != total || valid.size() != total) return 0;

        const bool hasConf = confidence.size() == total;
        const bool hasFloor = (floorState != nullptr) && (floorState->size() == total);
        const float safeRes = (resolution > 0.0f) ? resolution : 0.01f;
        const float baseMinSpan = std::max(0.08f, 4.0f * safeRes);

        auto toPoint = [&](int gx, int gy, float d) -> Vec3 {
            const float fx = static_cast<float>(gx * step) + 0.5f;
            const float fy = static_cast<float>(gy * step) + 0.5f;
            return {
                basis.cam.x + (basis.origin.x + basis.dx.x * fx + basis.dy.x * fy) * d,
                basis.cam.y + (basis.origin.y + basis.dx.y * fx + basis.dy.y * fy) * d,
                basis.cam.z + (basis.origin.z + basis.dx.z * fx + basis.dy.z * fy) * d
            };
        };

        std::vector<uint8_t> toReject(total, 0);
        int rejected = 0;

        for (int gy = 0; gy < gh; ++gy) {
            const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                const size_t idx = rowBase + static_cast<size_t>(gx);
                if (!valid[idx]) continue;
                const float d = depth[idx];
                if (d <= 0.0f) continue;

                if (hasFloor && (*floorState)[idx] == FLOOR_REPAIRED) {
                    outWeights[idx] = 0.85f;
                    continue;
                }

                const bool hasL = (gx > 0) && valid[idx - 1];
                const bool hasR = (gx + 1 < gw) && valid[idx + 1];
                const bool hasU = (gy > 0) && valid[idx - static_cast<size_t>(gw)];
                const bool hasD = (gy + 1 < gh) && valid[idx + static_cast<size_t>(gw)];

                float cosTheta = 1.0f;
                bool hasNormal = false;
                if ((hasL || hasR) && (hasU || hasD)) {
                    const Vec3 pC = toPoint(gx, gy, d);
                    const Vec3 pX1 = hasL ? toPoint(gx - 1, gy, depth[idx - 1]) : pC;
                    const Vec3 pX2 = hasR ? toPoint(gx + 1, gy, depth[idx + 1]) : pC;
                    const Vec3 pY1 = hasU ? toPoint(gx, gy - 1, depth[idx - static_cast<size_t>(gw)]) : pC;
                    const Vec3 pY2 = hasD ? toPoint(gx, gy + 1, depth[idx + static_cast<size_t>(gw)]) : pC;

                    const float txX = pX2.x - pX1.x, txY = pX2.y - pX1.y, txZ = pX2.z - pX1.z;
                    const float tyX = pY2.x - pY1.x, tyY = pY2.y - pY1.y, tyZ = pY2.z - pY1.z;
                    const float nx = txY * tyZ - txZ * tyY;
                    const float ny = txZ * tyX - txX * tyZ;
                    const float nz = txX * tyY - txY * tyX;
                    const float nLenSq = nx * nx + ny * ny + nz * nz;

                    const float vx = basis.cam.x - pC.x;
                    const float vy = basis.cam.y - pC.y;
                    const float vz = basis.cam.z - pC.z;
                    const float vLenSq = vx * vx + vy * vy + vz * vz;

                    if (nLenSq > 1e-12f && vLenSq > 1e-12f) {
                        cosTheta = std::fabs(nx * vx + ny * vy + nz * vz) /
                                   std::sqrt(nLenSq * vLenSq);
                        hasNormal = true;
                    }
                }

                if (hasNormal && cosTheta < grazingCosMin) {
                    float dMin = d;
                    float dMax = d;
                    if (hasL) { dMin = std::min(dMin, depth[idx - 1]); dMax = std::max(dMax, depth[idx - 1]); }
                    if (hasR) { dMin = std::min(dMin, depth[idx + 1]); dMax = std::max(dMax, depth[idx + 1]); }
                    if (hasU) {
                        const float du = depth[idx - static_cast<size_t>(gw)];
                        dMin = std::min(dMin, du);
                        dMax = std::max(dMax, du);
                    }
                    if (hasD) {
                        const float dd = depth[idx + static_cast<size_t>(gw)];
                        dMin = std::min(dMin, dd);
                        dMax = std::max(dMax, dd);
                    }
                    const float minSpan = std::max(baseMinSpan, 0.045f * d);
                    if ((dMax - dMin) > minSpan) {
                        toReject[idx] = 1;
                        ++rejected;
                        continue;
                    }
                }

                const float confNorm = hasConf ? (static_cast<float>(confidence[idx]) * (1.0f / 255.0f)) : 1.0f;
                const float confFactor = 0.45f + 0.55f * confNorm;
                const float distFactor = std::max(0.5f, std::min(1.0f, 1.0f / (1.0f + 0.08f * d * d)));
                const float clampedCos = std::max(0.0f, std::min(1.0f, cosTheta));
                const float angleFactor = 0.65f + 0.35f * clampedCos;
                const float w = confFactor * distFactor * angleFactor;
                outWeights[idx] = std::max(0.35f, std::min(1.0f, w));
            }
        }

        for (size_t i = 0; i < total; ++i) {
            if (toReject[i]) {
                valid[i] = 0;
                outWeights[i] = 0.0f;
            }
        }
        return rejected;
    }

}
