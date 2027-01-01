#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "depth_ai_fusion.h"
#include "depth_floor.h"
#include "depth_guided.h"
#include "depth_lighting.h"
#include "depth_plane.h"
#include "depth_temporal.h"
#include "depth_types.h"
#include "pose_refine.h"

namespace oc {

    struct DepthFilterParams {
        float resolution;
        float offset;
        int minConfidence;
    };

    struct DepthEnhanceOptions {
        bool guidedFilter;
        bool temporalFusion;
        bool aiFusion;
        int bilateralRadius;
        float grazingCosMin;
        float temporalDecay;
        float temporalMaxWeight;
        float maxDepthMeters;
        int maxFlagshipWidth;
        float arAmbientIntensity;
        bool adaptiveLighting;

        DepthEnhanceOptions()
            : guidedFilter(false),
              temporalFusion(false),
              aiFusion(false),
              bilateralRadius(1),
              grazingCosMin(0.1736f),
              temporalDecay(0.72f),
              temporalMaxWeight(4.5f),
              maxDepthMeters(4.5f),
              maxFlagshipWidth(480),
              arAmbientIntensity(-1.0f),
              adaptiveLighting(false) {}
    };

    // Adaptive depth grid sampling step based on target reconstruction resolution.
    // Preserves full flagship Depth API resolution (up to maxFlagshipWidth px wide) at Ultra/Fine detail,
    // 360px at Room detail, and 240px at Fast detail.
    inline int ComputeDepthStep(int depthWidth, float resolution, int maxFlagshipWidth = 480) {
        int maxWidth = 240;
        if (resolution > 0.0f && resolution <= 0.012f) {
            maxWidth = std::max(240, maxFlagshipWidth);
        } else if (resolution > 0.0f && resolution <= 0.025f) {
            maxWidth = 360;
        }
        return std::max(1, depthWidth / maxWidth);
    }

    namespace detail {
        inline int AngleBucketDeg(float dy, float dx) {
            constexpr float kRadToDeg = 57.29577951308232f;
            int deg = static_cast<int>(std::atan2(dy, dx) * kRadToDeg);
            deg %= 360;
            if (deg < 0) deg += 360;
            if (deg < 0 || deg >= 360) deg = 0;
            return deg;
        }

        inline int64_t PackDirY(int dir, int yBucket) {
            return (static_cast<int64_t>(dir) << 32) |
                   static_cast<int64_t>(static_cast<uint32_t>(yBucket));
        }

        inline int64_t PackCellXZ(int32_t cx, int32_t cz) {
            return (static_cast<int64_t>(cx) << 32) |
                   static_cast<int64_t>(static_cast<uint32_t>(cz));
        }
    }

    // Enhanced LiDAR-grade hybrid depth extraction pipeline:
    // 1. Grid populate (raw, confidence, optional smoothed)
    // 2. Glossy floor repair
    // 3. Optional local AI metric alignment & blank-wall/thin-object completion
    // 4. Flying-pixel / silhouette spike outlier rejection
    // 5. Optional RGB-guided joint bilateral denoising
    // 6. Optional grazing-angle curtain rejection & calibrated point weights
    // 7. Optional multi-frame pose-reprojected temporal depth fusion
    // 8. 4-direction hole fill, smoothed noise clamp, and O(N) spatial-hash wall validation
    inline void ExtractDepthPointsEnhanced(const DepthPlane& raw,
                                           const DepthPlane& scores,
                                           const DepthPlane* smoothed,
                                           const DepthRayBasis& basis,
                                           const DepthFilterParams& params,
                                           const DepthEnhanceOptions& opts,
                                           const RgbView* rgb,
                                           const AiDepthView* ai,
                                           TemporalDepthFuser* temporal,
                                           double timestampSec,
                                           std::vector<Vec4>& outPoints,
                                           const SupportPlane* floor = nullptr,
                                           DepthAccuracyStats* stats = nullptr,
                                           PoseRefiner* refiner = nullptr) {
        outPoints.clear();
        if (stats) *stats = DepthAccuracyStats();
        if (!raw.Valid(2) || !scores.Valid(1) || !scores.Matches(raw)) return;

        const bool hasSecondary =
            (smoothed != nullptr) && smoothed->Valid(2) && smoothed->Matches(raw);

        const int depthWidth = raw.width;
        const int depthHeight = raw.height;
        const int step = ComputeDepthStep(depthWidth, params.resolution, opts.maxFlagshipWidth);
        const int gw = (depthWidth + step - 1) / step;
        const int gh = (depthHeight + step - 1) / step;
        if (gw <= 0 || gh <= 0) return;

        const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
        const float safeRes = (params.resolution > 0.0f) ? params.resolution : 0.0f;
        const float spikeThreshold = std::max(0.08f, safeRes * 4.0f);
        const float maxError = std::max(0.015f, safeRes * 3.0f);
        const float minDepth = 0.05f + params.offset;
        const bool needConf = (floor != nullptr) || opts.aiFusion || opts.guidedFilter;

        LightingProfile lightProfile;
        int effectiveMinConf = params.minConfidence;
        float effectiveSigmaR = 18.0f;
        float effectiveTemporalDecay = opts.temporalDecay;
        if (opts.adaptiveLighting) {
            lightProfile = AnalyzeLighting(rgb, opts.arAmbientIntensity,
                                           params.minConfidence, opts.temporalDecay);
            effectiveMinConf = lightProfile.adaptiveMinConfidence;
            effectiveSigmaR = lightProfile.adaptiveSigmaR;
            effectiveTemporalDecay = lightProfile.adaptiveTemporalDecay;
        }

        // Step A: Populate flat contiguous grid buffers for cache-friendly access.
        std::vector<float> rawDepth(total);
        std::vector<uint8_t> valid(total, 0);
        std::vector<float> smoothDepth;
        std::vector<uint8_t> confidence;
        if (hasSecondary) {
            smoothDepth.resize(total);
        }
        if (needConf) {
            confidence.resize(total);
        }

        int rawValidCount = 0;
        for (int gy = 0; gy < gh; ++gy) {
            const int y = gy * step;
            const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                const int x = gx * step;
                const size_t idx = rowBase + static_cast<size_t>(gx);
                const float d = static_cast<float>(raw.Millimeters(x, y)) * 0.001f;
                rawDepth[idx] = d;
                const uint8_t score = scores.Confidence(x, y);
                if (static_cast<int>(score) > effectiveMinConf && d > 0.0f) {
                    valid[idx] = 1;
                    ++rawValidCount;
                }
                if (needConf) {
                    confidence[idx] = score;
                }
                if (hasSecondary) {
                    smoothDepth[idx] = static_cast<float>(smoothed->Millimeters(x, y)) * 0.001f;
                }
            }
        }
        if (stats) stats->rawValidCount = rawValidCount;

        // Step A2: Replace unusable depth of a glossy floor before anything relies on it.
        std::vector<uint8_t> floorState;
        if (floor) {
            RepairFloorDepth(*floor, basis, safeRes, gw, gh, step, confidence, smoothDepth,
                             rawDepth, valid, floorState);
        }

        // Step A3: Local AI metric scale-shift alignment & blank-wall/thin-object completion.
        if (opts.aiFusion && ai != nullptr && ai->Valid()) {
            const AiAlignmentResult aiRes = FuseAiDepth(
                *ai, rawDepth, valid, confidence, floor ? &floorState : nullptr,
                gw, gh, opts.maxDepthMeters, safeRes);
            if (stats) {
                stats->aiApplied = aiRes.valid;
                stats->aiFilledCount = aiRes.filledCount;
                stats->aiAlignRmseMm = aiRes.rmseMm;
                stats->aiInlierRatio = aiRes.inlierRatio;
            }
        }

        // Step B: Flying-pixel / silhouette edge discontinuity outlier rejection.
        // Reject isolated high-confidence pixels that differ from ALL valid 4-neighbors
        // by more than spikeThreshold (only when >= 2 valid 4-neighbors exist).
        std::vector<uint8_t> rejected(total, 0);
        int spikeRejected = 0;
        for (int gy = 0; gy < gh; ++gy) {
            const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                const size_t idx = rowBase + static_cast<size_t>(gx);
                if (floor && floorState[idx] != FLOOR_UNTOUCHED) {
                    rejected[idx] = floorState[idx] == FLOOR_REFLECTION;
                    continue;
                }
                if (!valid[idx]) continue;

                const float d = rawDepth[idx];
                int validNeighbors = 0;
                bool allDiffer = true;

                auto checkNeighbor = [&](size_t nIdx) {
                    if (!valid[nIdx]) return;
                    ++validNeighbors;
                    if (std::fabs(d - rawDepth[nIdx]) <= spikeThreshold) {
                        allDiffer = false;
                    }
                };

                if (gx > 0) checkNeighbor(idx - 1);
                if (gx + 1 < gw) checkNeighbor(idx + 1);
                if (gy > 0) checkNeighbor(idx - static_cast<size_t>(gw));
                if (gy + 1 < gh) checkNeighbor(idx + static_cast<size_t>(gw));

                if (validNeighbors >= 2 && allDiffer) {
                    rejected[idx] = 1;
                    ++spikeRejected;
                }
            }
        }
        for (size_t i = 0; i < total; ++i) {
            if (rejected[i]) valid[i] = 0;
        }
        if (stats) stats->spikeRejectedCount = spikeRejected;

        // Step B2: Optional RGB-guided joint bilateral denoising & grazing-angle curtain rejection.
        std::vector<float> pointWeights;
        if (opts.guidedFilter) {
            std::vector<float> filteredDepth;
            ApplyJointBilateralFilter(rawDepth, valid, confidence,
                                      floor ? &floorState : nullptr, rgb,
                                      gw, gh, opts.bilateralRadius, safeRes, filteredDepth,
                                      effectiveSigmaR);
            rawDepth.swap(filteredDepth);

            const int grazingRejected = RejectGrazingAndComputeWeights(
                rawDepth, valid, confidence, floor ? &floorState : nullptr,
                basis, gw, gh, step, safeRes, opts.grazingCosMin, pointWeights);
            if (stats) stats->grazingRejectedCount = grazingRejected;
        }

        // Step B2.5: Optional 6-DOF projective point-to-plane pose refinement.
        DepthRayBasis activeBasis = basis;
        if (refiner != nullptr) {
            const PoseRefineResult pr = refiner->Refine(
                rawDepth, valid, activeBasis, gw, gh, step, timestampSec);
            if (pr.applied) {
                activeBasis = ApplyRigidToBasis(activeBasis, pr.deltaWorld);
                if (stats) stats->poseRefineShiftMm = pr.shiftMm;
            }
        }

        // Step B3: Optional multi-frame pose-reprojected temporal depth fusion.
        if (opts.temporalFusion && temporal != nullptr) {
            if (pointWeights.empty()) {
                pointWeights.assign(total, 1.0f);
            }
            int temporalFused = 0;
            temporal->Fuse(rawDepth, valid, pointWeights, floor ? &floorState : nullptr,
                           activeBasis, gw, gh, step, timestampSec,
                           effectiveTemporalDecay, opts.temporalMaxWeight, temporalFused);
            if (stats) stats->temporalFusedCount = temporalFused;
        }

        // Step C: O(gw * gh) 4-direction nearest valid anchor tables (only needed for secondary depth).
        std::vector<int> leftX;
        std::vector<int> rightX;
        std::vector<int> upY;
        std::vector<int> downY;
        if (hasSecondary) {
            leftX.assign(total, -1);
            rightX.assign(total, -1);
            upY.assign(total, -1);
            downY.assign(total, -1);

            for (int gy = 0; gy < gh; ++gy) {
                const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
                int last = -1;
                for (int gx = 0; gx < gw; ++gx) {
                    const size_t idx = rowBase + static_cast<size_t>(gx);
                    if (valid[idx]) last = gx;
                    leftX[idx] = last;
                }
                last = -1;
                for (int gx = gw - 1; gx >= 0; --gx) {
                    const size_t idx = rowBase + static_cast<size_t>(gx);
                    if (valid[idx]) last = gx;
                    rightX[idx] = last;
                }
            }

            for (int gx = 0; gx < gw; ++gx) {
                upY[static_cast<size_t>(gx)] = valid[static_cast<size_t>(gx)] ? 0 : -1;
            }
            for (int gy = 1; gy < gh; ++gy) {
                const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
                const size_t prevRowBase = static_cast<size_t>(gy - 1) * static_cast<size_t>(gw);
                for (int gx = 0; gx < gw; ++gx) {
                    const size_t idx = rowBase + static_cast<size_t>(gx);
                    upY[idx] = valid[idx] ? gy : upY[prevRowBase + static_cast<size_t>(gx)];
                }
            }

            const size_t lastRowBase = static_cast<size_t>(gh - 1) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                const size_t idx = lastRowBase + static_cast<size_t>(gx);
                downY[idx] = valid[idx] ? (gh - 1) : -1;
            }
            for (int gy = gh - 2; gy >= 0; --gy) {
                const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
                const size_t nextRowBase = static_cast<size_t>(gy + 1) * static_cast<size_t>(gw);
                for (int gx = 0; gx < gw; ++gx) {
                    const size_t idx = rowBase + static_cast<size_t>(gx);
                    downY[idx] = valid[idx] ? gy : downY[nextRowBase + static_cast<size_t>(gx)];
                }
            }
        }

        auto toPoint3 = [&](int x, int y, float depth) -> Vec3 {
            const float fx = static_cast<float>(x) + 0.5f;
            const float fy = static_cast<float>(y) + 0.5f;
            const float dirX = activeBasis.origin.x + activeBasis.dx.x * fx + activeBasis.dy.x * fy;
            const float dirY = activeBasis.origin.y + activeBasis.dx.y * fx + activeBasis.dy.y * fy;
            const float dirZ = activeBasis.origin.z + activeBasis.dx.z * fx + activeBasis.dy.z * fy;
            return {
                activeBasis.cam.x + dirX * depth,
                activeBasis.cam.y + dirY * depth,
                activeBasis.cam.z + dirZ * depth
            };
        };

        // Step D: Hole filling, noise filtering, and point emission.
        outPoints.reserve(total);

        std::vector<Vec3> refused;
        std::vector<uint8_t> edgeMarked;
        std::vector<size_t> edgeIndices;
        bool hasDistByDeg[360] = {};
        float minDistByDeg[360] = {};
        std::unordered_map<int64_t, float> distancesLocal;
        bool hasAnyPoint = false;
        float maxY = 0.0f;

        if (hasSecondary) {
            edgeMarked.assign(total, 0);
        }

        const bool hasWeights = pointWeights.size() == total;
        for (int gy = 0; gy < gh; ++gy) {
            const int y = gy * step;
            const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
            for (int gx = 0; gx < gw; ++gx) {
                const size_t idx = rowBase + static_cast<size_t>(gx);
                if (rejected[idx]) continue;

                const int x = gx * step;
                float depth = rawDepth[idx];
                float ptW = hasWeights ? std::max(0.35f, std::min(1.0f, pointWeights[idx])) : 1.0f;

                if (!valid[idx]) {
                    if (!hasSecondary) continue;
                    const float cz = smoothDepth[idx];
                    if (cz <= minDepth) continue;

                    const int lx = leftX[idx];
                    const int rx = rightX[idx];
                    const int uy = upY[idx];
                    const int dy = downY[idx];

                    bool horizontal = false;
                    bool vertical = false;

                    if (lx >= 0 && rx >= 0 && rx > lx) {
                        const float lz = rawDepth[rowBase + static_cast<size_t>(lx)];
                        const float rz = rawDepth[rowBase + static_cast<size_t>(rx)];
                        const float t = static_cast<float>(gx - lx) / static_cast<float>(rx - lx);
                        const float interpZ = lz + (rz - lz) * t;
                        if (std::fabs(interpZ - cz) < maxError) {
                            horizontal = true;
                        }
                    }
                    if (uy >= 0 && dy >= 0 && dy > uy) {
                        const float uz = rawDepth[static_cast<size_t>(uy) * static_cast<size_t>(gw) +
                                                  static_cast<size_t>(gx)];
                        const float dz = rawDepth[static_cast<size_t>(dy) * static_cast<size_t>(gw) +
                                                  static_cast<size_t>(gx)];
                        const float t = static_cast<float>(gy - uy) / static_cast<float>(dy - uy);
                        const float interpZ = uz + (dz - uz) * t;
                        if (std::fabs(interpZ - cz) < maxError) {
                            vertical = true;
                        }
                    }

                    if (horizontal || vertical) {
                        depth = cz;
                        ptW = hasWeights ? 0.6f : 1.0f;
                    } else {
                        refused.push_back(toPoint3(x, y, cz - params.offset));

                        auto markEdge = [&](int egx, int egy) {
                            const size_t eIdx = static_cast<size_t>(egy) * static_cast<size_t>(gw) +
                                                static_cast<size_t>(egx);
                            if (!edgeMarked[eIdx]) {
                                edgeMarked[eIdx] = 1;
                                edgeIndices.push_back(eIdx);
                            }
                        };

                        const bool hasUp = (uy >= 0);
                        const bool hasDown = (dy >= 0);
                        const bool hasLeft = (lx >= 0);
                        const bool hasRight = (rx >= 0);
                        if (hasUp && !hasDown) markEdge(gx, uy);
                        if (!hasUp && hasDown) markEdge(gx, dy);
                        if (hasLeft && !hasRight) markEdge(lx, gy);
                        if (!hasLeft && hasRight) markEdge(rx, gy);
                        continue;
                    }
                } else if (hasSecondary && depth > 0.0f &&
                           !(floor && floorState[idx] == FLOOR_REPAIRED) &&
                           !opts.guidedFilter && !opts.temporalFusion) {
                    const float filtered = smoothDepth[idx];
                    if (filtered > 0.0f && std::fabs(depth - filtered) < maxError) {
                        depth = filtered;
                    }
                }

                if (depth > minDepth) {
                    const Vec3 p = toPoint3(x, y, depth - params.offset);
                    if (!hasAnyPoint || p.y > maxY) {
                        maxY = p.y;
                        hasAnyPoint = true;
                    }
                    outPoints.push_back({p.x, p.y, p.z, ptW});

                    if (hasSecondary) {
                        const int dir = detail::AngleBucketDeg(p.y - basis.cam.y, p.x - basis.cam.x);
                        const float ddx = p.x - basis.cam.x;
                        const float ddy = p.y - basis.cam.y;
                        const float ddz = p.z - basis.cam.z;
                        const float dst = std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
                        if (!hasDistByDeg[dir] || dst < minDistByDeg[dir]) {
                            hasDistByDeg[dir] = true;
                            minDistByDeg[dir] = dst;
                        }
                        const int yBucket = static_cast<int>(p.y * 10.0f);
                        const int64_t key = detail::PackDirY(dir, yBucket);
                        auto it = distancesLocal.find(key);
                        if (it == distancesLocal.end()) {
                            distancesLocal.emplace(key, dst);
                        } else if (dst < it->second) {
                            it->second = dst;
                        }
                    }
                }
            }
        }

        // Step E: O(N) XZ spatial hash grid for vertical wall validation.
        if (!hasSecondary || !hasAnyPoint || refused.empty() || edgeIndices.empty()) {
            return;
        }

        std::vector<Vec3> edges3d;
        edges3d.reserve(edgeIndices.size());
        for (size_t eIdx : edgeIndices) {
            const int egy = static_cast<int>(eIdx / static_cast<size_t>(gw));
            const int egx = static_cast<int>(eIdx - static_cast<size_t>(egy) * static_cast<size_t>(gw));
            const float eDepth = rawDepth[eIdx];
            if (eDepth > minDepth) {
                edges3d.push_back(toPoint3(egx * step, egy * step, eDepth - params.offset));
            }
        }
        if (edges3d.empty()) return;

        const float cell = std::max(0.015f, maxError);
        const float invCell = 1.0f / cell;
        std::unordered_map<int64_t, int> gridHead;
        gridHead.reserve(edges3d.size() * 2);
        std::vector<int> gridNext(edges3d.size(), -1);

        for (size_t i = 0; i < edges3d.size(); ++i) {
            const int32_t cx = static_cast<int32_t>(std::floor(edges3d[i].x * invCell));
            const int32_t cz = static_cast<int32_t>(std::floor(edges3d[i].z * invCell));
            const int64_t key = detail::PackCellXZ(cx, cz);
            auto it = gridHead.find(key);
            if (it == gridHead.end()) {
                gridHead.emplace(key, static_cast<int>(i));
            } else {
                gridNext[i] = it->second;
                it->second = static_cast<int>(i);
            }
        }

        const float maxErrorSq = maxError * maxError;
        for (const Vec3& r : refused) {
            if (r.y >= maxY) continue;

            const int32_t cx = static_cast<int32_t>(std::floor(r.x * invCell));
            const int32_t cz = static_cast<int32_t>(std::floor(r.z * invCell));
            bool ok = false;
            Vec3 bestV{0.0f, 0.0f, 0.0f};

            for (int32_t dz = -1; dz <= 1; ++dz) {
                for (int32_t dxCell = -1; dxCell <= 1; ++dxCell) {
                    auto it = gridHead.find(detail::PackCellXZ(cx + dxCell, cz + dz));
                    if (it == gridHead.end()) continue;
                    for (int e = it->second; e >= 0; e = gridNext[static_cast<size_t>(e)]) {
                        const Vec3& p = edges3d[static_cast<size_t>(e)];
                        if (r.y > p.y) {
                            const float ddx = p.x - r.x;
                            const float ddz = p.z - r.z;
                            if (ddx * ddx + ddz * ddz < maxErrorSq) {
                                if (!ok || bestV.y < p.y) {
                                    ok = true;
                                    bestV = p;
                                }
                            }
                        }
                    }
                }
            }

            if (ok) {
                const int dir = detail::AngleBucketDeg(bestV.y - basis.cam.y, bestV.x - basis.cam.x);
                if (hasDistByDeg[dir]) {
                    const float ddx = bestV.x - basis.cam.x;
                    const float ddy = bestV.y - basis.cam.y;
                    const float ddz = bestV.z - basis.cam.z;
                    const float dst = std::sqrt(ddx * ddx + ddy * ddy + ddz * ddz);
                    if (minDistByDeg[dir] - maxError < dst) {
                        const int yBucket = static_cast<int>(r.y * 10.0f);
                        const int64_t key = detail::PackDirY(dir, yBucket);
                        auto lit = distancesLocal.find(key);
                        if (lit == distancesLocal.end() || lit->second + maxError > dst) {
                            outPoints.push_back({r.x, r.y, r.z, hasWeights ? 0.55f : 1.0f});
                        }
                    }
                }
            }
        }
    }

    // O(W * H) depth extraction, optional glossy floor repair, flying-pixel rejection,
    // 4-direction hole filling, noise filtering, and O(N) spatial-hash-grid wall validation.
    inline void ExtractDepthPoints(const DepthPlane& raw,
                                   const DepthPlane& scores,
                                   const DepthPlane* smoothed,
                                   const DepthRayBasis& basis,
                                   const DepthFilterParams& params,
                                   std::vector<Vec4>& outPoints,
                                   const SupportPlane* floor = nullptr) {
        const DepthEnhanceOptions defaults;
        ExtractDepthPointsEnhanced(raw, scores, smoothed, basis, params, defaults,
                                   nullptr, nullptr, nullptr, 0.0, outPoints, floor, nullptr);
    }

}
