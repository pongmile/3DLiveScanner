#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "depth_floor.h"
#include "depth_types.h"

namespace oc {

    struct AiAlignmentResult {
        bool valid;
        float scaleA;
        float shiftB;
        float rmseMm;
        float inlierRatio;
        int anchorCount;
        int filledCount;

        AiAlignmentResult()
            : valid(false),
              scaleA(0.0f),
              shiftB(0.0f),
              rmseMm(-1.0f),
              inlierRatio(0.0f),
              anchorCount(0),
              filledCount(0) {}
    };

    namespace detail {
        struct AlignSample {
            float x;
            float y;
            float w0;
            float zGt;
        };

        inline bool SolveIrlsAffineHuber(const std::vector<AlignSample>& samples,
                                         bool isInverseDepth,
                                         float maxDepthMeters,
                                         float& outA,
                                         float& outB,
                                         float& outRmseMm,
                                         float& outInlierRatio) {
            const size_t n = samples.size();
            if (n < 32) return false;

            double sumW = 0.0, sumX = 0.0, sumY = 0.0;
            for (size_t i = 0; i < n; ++i) {
                const double w = samples[i].w0;
                sumW += w;
                sumX += w * samples[i].x;
                sumY += w * samples[i].y;
            }
            if (sumW <= 1e-8) return false;
            const double meanX = sumX / sumW;
            const double meanY = sumY / sumW;
            double varX = 0.0, varY = 0.0;
            for (size_t i = 0; i < n; ++i) {
                const double w = samples[i].w0;
                const double dx = samples[i].x - meanX;
                const double dy = samples[i].y - meanY;
                varX += w * dx * dx;
                varY += w * dy * dy;
            }
            varX /= sumW;
            varY /= sumW;
            if (varX <= 1e-8 || varY <= 1e-5) return false;

            double a = 1.0, b = 0.0;
            const double huberDelta = 0.08;
            for (int iter = 0; iter < 5; ++iter) {
                double sW = 0.0, sWX = 0.0, sWY = 0.0, sWXX = 0.0, sWXY = 0.0;
                for (size_t i = 0; i < n; ++i) {
                    double w = samples[i].w0;
                    if (iter > 0) {
                        const double r = std::fabs((a * samples[i].x + b) - samples[i].y);
                        if (r > huberDelta) {
                            w *= huberDelta / r;
                        }
                    }
                    const double x = samples[i].x;
                    const double y = samples[i].y;
                    sW += w;
                    sWX += w * x;
                    sWY += w * y;
                    sWXX += w * x * x;
                    sWXY += w * x * y;
                }
                const double denom = sW * sWXX - sWX * sWX;
                if (std::fabs(denom) <= 1e-12) return false;
                a = (sW * sWXY - sWX * sWY) / denom;
                b = (sWY - a * sWX) / sW;
            }

            if (!std::isfinite(a) || !std::isfinite(b) || a <= 0.0) return false;

            int inliers = 0;
            double sqErrSum = 0.0;
            int validEval = 0;
            for (size_t i = 0; i < n; ++i) {
                const double pred = a * samples[i].x + b;
                double zPred = 0.0;
                if (isInverseDepth) {
                    if (pred <= 0.05) continue;
                    zPred = 1.0 / pred;
                } else {
                    if (pred <= 0.05) continue;
                    zPred = pred;
                }
                const double zGt = samples[i].zGt;
                const double absErr = std::fabs(zPred - zGt);
                const double relErr = absErr / zGt;
                if (relErr <= 0.10) {
                    ++inliers;
                    sqErrSum += absErr * absErr;
                }
                ++validEval;
            }
            if (validEval < 32) return false;

            const float inlierRatio = static_cast<float>(inliers) / static_cast<float>(n);
            const float rmseMm = (inliers > 0)
                                     ? static_cast<float>(std::sqrt(sqErrSum / static_cast<double>(inliers)) * 1000.0)
                                     : 9999.0f;
            const float maxAllowedRmse = std::max(80.0f, 35.0f * maxDepthMeters);
            if (inlierRatio < 0.65f || rmseMm > maxAllowedRmse) {
                return false;
            }

            outA = static_cast<float>(a);
            outB = static_cast<float>(b);
            outRmseMm = rmseMm;
            outInlierRatio = inlierRatio;
            return true;
        }
    }

    // Aligns a monocular AI depth/disparity map to high-confidence metric ARCore depth anchors
    // using 5-iteration IRLS Huber regression, then completes missing regions and gently refines
    // valid depths without touching FLOOR_REPAIRED cells.
    inline AiAlignmentResult FuseAiDepth(const AiDepthView& ai,
                                         std::vector<float>& depth,
                                         std::vector<uint8_t>& valid,
                                         std::vector<uint8_t>& confidence,
                                         const std::vector<uint8_t>* floorState,
                                         int gw,
                                         int gh,
                                         float maxDepthMeters,
                                         float resolution) {
        (void)resolution;
        AiAlignmentResult result;
        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        if (!ai.Valid() || gw <= 0 || gh <= 0 || depth.size() != total ||
            valid.size() != total || confidence.size() != total) {
            return result;
        }
        const float maxD = std::max(0.5f, maxDepthMeters);
        const bool hasFloor = (floorState != nullptr) && (floorState->size() == total);

        // Step 1: Resample AI map onto (gw, gh).
        std::vector<float> aiSample(total, 0.0f);
        const float invW = (gw > 1) ? (1.0f / static_cast<float>(gw - 1)) : 0.0f;
        const float invH = (gh > 1) ? (1.0f / static_cast<float>(gh - 1)) : 0.0f;
        for (int gy = 0; gy < gh; ++gy) {
            const float v = static_cast<float>(gy) * invH;
            const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                const float u = static_cast<float>(gx) * invW;
                const float val = ai.SampleBilinear(u, v);
                aiSample[rowBase + static_cast<size_t>(gx)] = (std::isfinite(val) && val > 0.0f) ? val : 0.0f;
            }
        }

        // Step 2: Gather reliable metric anchors (stride-sampled up to 2048).
        std::vector<size_t> candidateIndices;
        candidateIndices.reserve(total / 2 + 1);
        for (size_t i = 0; i < total; ++i) {
            if (!valid[i]) continue;
            if (hasFloor && (*floorState)[i] != FLOOR_UNTOUCHED) continue;
            if (confidence[i] < 160) continue;
            const float z = depth[i];
            if (z < 0.2f || z > maxD) continue;
            if (aiSample[i] <= 0.0f) continue;
            candidateIndices.push_back(i);
        }
        if (candidateIndices.size() < 32) return result;

        const size_t kMaxAnchors = 2048;
        const size_t stride = std::max<size_t>(1, candidateIndices.size() / kMaxAnchors);
        std::vector<detail::AlignSample> anchors;
        std::vector<float> anchorZs;
        anchors.reserve(std::min(candidateIndices.size(), kMaxAnchors + 64));
        anchorZs.reserve(std::min(candidateIndices.size(), kMaxAnchors + 64));
        for (size_t k = 0; k < candidateIndices.size(); k += stride) {
            const size_t idx = candidateIndices[k];
            const float z = depth[idx];
            const float y = ai.isInverseDepth ? (1.0f / z) : z;
            const float w0 = static_cast<float>(confidence[idx]) * (1.0f / 255.0f);
            anchors.push_back({aiSample[idx], y, w0, z});
            anchorZs.push_back(z);
        }
        result.anchorCount = static_cast<int>(anchors.size());

        float scaleA = 0.0f, shiftB = 0.0f, rmseMm = -1.0f, inlierRatio = 0.0f;
        if (!detail::SolveIrlsAffineHuber(anchors, ai.isInverseDepth, maxD,
                                          scaleA, shiftB, rmseMm, inlierRatio)) {
            return result;
        }

        // Compute conservative anchor depth bounds (5th..95th percentile expanded slightly).
        std::sort(anchorZs.begin(), anchorZs.end());
        const float p5 = anchorZs[anchorZs.size() / 20];
        const float p95 = anchorZs[std::min(anchorZs.size() - 1, (anchorZs.size() * 19) / 20)];
        const float minAnchorZ = std::max(0.15f, p5 * 0.7f);
        const float maxAnchorZ = std::min(maxD, p95 * 1.25f);

        // Step 3: Confidence-guided hybrid fusion & blank-wall/thin-object completion.
        int filled = 0;
        for (size_t i = 0; i < total; ++i) {
            const float x = aiSample[i];
            if (x <= 0.0f) continue;
            const float pred = scaleA * x + shiftB;
            if (!std::isfinite(pred) || pred <= 0.05f) continue;
            const float zAi = ai.isInverseDepth ? (1.0f / pred) : pred;
            if (!std::isfinite(zAi) || zAi < 0.15f || zAi > maxD) continue;

            if (valid[i]) {
                if (hasFloor && (*floorState)[i] == FLOOR_REPAIRED) continue;
                const float zCur = depth[i];
                const float gate = std::max(0.05f, 0.07f * zCur);
                if (std::fabs(zCur - zAi) <= gate) {
                    const float beta = (confidence[i] >= 220) ? 0.15f : 0.30f;
                    depth[i] = (1.0f - beta) * zCur + beta * zAi;
                }
            } else if (zAi >= minAnchorZ && zAi <= maxAnchorZ) {
                depth[i] = zAi;
                valid[i] = 1;
                confidence[i] = 145;
                ++filled;
            }
        }

        result.valid = true;
        result.scaleA = scaleA;
        result.shiftB = shiftB;
        result.rmseMm = rmseMm;
        result.inlierRatio = inlierRatio;
        result.filledCount = filled;
        return result;
    }

    // Fallback path for devices without ARCore Depth API: aligns local AI depth to sparse VIO
    // 3D points projected through RayBasisProjector and emits a dense metric point cloud.
    inline AiAlignmentResult AlignAiToSparsePoints(const AiDepthView& ai,
                                                   const std::vector<Vec4>& sparsePoints,
                                                   const DepthRayBasis& basis,
                                                   int depthWidth,
                                                   int depthHeight,
                                                   int step,
                                                   float maxDepthMeters,
                                                   std::vector<Vec4>& outPoints) {
        AiAlignmentResult result;
        if (!ai.Valid() || sparsePoints.size() < 32 || depthWidth <= 0 || depthHeight <= 0 || step <= 0) {
            return result;
        }
        const RayBasisProjector projector(basis);
        if (!projector.valid) return result;
        const float maxD = std::max(0.5f, maxDepthMeters);

        std::vector<detail::AlignSample> anchors;
        anchors.reserve(sparsePoints.size());
        std::vector<float> anchorZs;
        anchorZs.reserve(sparsePoints.size());

        const float invW = 1.0f / static_cast<float>(depthWidth);
        const float invH = 1.0f / static_cast<float>(depthHeight);
        for (size_t i = 0; i < sparsePoints.size(); ++i) {
            const Vec4& sp = sparsePoints[i];
            float px = 0.0f, py = 0.0f, z = 0.0f;
            if (!projector.Project({sp.x, sp.y, sp.z}, px, py, z)) continue;
            if (z < 0.2f || z > maxD) continue;
            if (px < 0.0f || px >= static_cast<float>(depthWidth) ||
                py < 0.0f || py >= static_cast<float>(depthHeight)) {
                continue;
            }
            const float u = px * invW;
            const float v = py * invH;
            const float aiVal = ai.SampleBilinear(u, v);
            if (!std::isfinite(aiVal) || aiVal <= 0.0f) continue;
            const float y = ai.isInverseDepth ? (1.0f / z) : z;
            const float w0 = std::max(0.25f, std::min(1.0f, sp.w));
            anchors.push_back({aiVal, y, w0, z});
            anchorZs.push_back(z);
        }
        result.anchorCount = static_cast<int>(anchors.size());
        if (anchors.size() < 32) return result;

        float scaleA = 0.0f, shiftB = 0.0f, rmseMm = -1.0f, inlierRatio = 0.0f;
        if (!detail::SolveIrlsAffineHuber(anchors, ai.isInverseDepth, maxD,
                                          scaleA, shiftB, rmseMm, inlierRatio)) {
            return result;
        }

        std::sort(anchorZs.begin(), anchorZs.end());
        const float minZ = std::max(0.15f, anchorZs[anchorZs.size() / 20] * 0.7f);
        const float maxZ = std::min(maxD, anchorZs[std::min(anchorZs.size() - 1, (anchorZs.size() * 19) / 20)] * 1.25f);

        const int gw = (depthWidth + step - 1) / step;
        const int gh = (depthHeight + step - 1) / step;
        outPoints.clear();
        outPoints.reserve(static_cast<size_t>(gw) * static_cast<size_t>(gh));
        int filled = 0;

        for (int gy = 0; gy < gh; ++gy) {
            const int y = gy * step;
            const float fy = static_cast<float>(y) + 0.5f;
            const float v = fy * invH;
            for (int gx = 0; gx < gw; ++gx) {
                const int x = gx * step;
                const float fx = static_cast<float>(x) + 0.5f;
                const float u = fx * invW;
                const float aiVal = ai.SampleBilinear(u, v);
                if (!std::isfinite(aiVal) || aiVal <= 0.0f) continue;
                const float pred = scaleA * aiVal + shiftB;
                if (!std::isfinite(pred) || pred <= 0.05f) continue;
                const float z = ai.isInverseDepth ? (1.0f / pred) : pred;
                if (z < minZ || z > maxZ) continue;
                outPoints.push_back({
                    basis.cam.x + (basis.origin.x + basis.dx.x * fx + basis.dy.x * fy) * z,
                    basis.cam.y + (basis.origin.y + basis.dx.y * fx + basis.dy.y * fy) * z,
                    basis.cam.z + (basis.origin.z + basis.dx.z * fx + basis.dy.z * fy) * z,
                    0.55f
                });
                ++filled;
            }
        }

        result.valid = true;
        result.scaleA = scaleA;
        result.shiftB = shiftB;
        result.rmseMm = rmseMm;
        result.inlierRatio = inlierRatio;
        result.filledCount = filled;
        return result;
    }

}
