#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "depth_floor.h"
#include "depth_types.h"

namespace oc {

    // Multi-frame pose-reprojected temporal depth fusion.
    // Uses closed-form 3x3 ray-basis inversion (RayBasisProjector) so reprojection works identically
    // across portrait, landscape, display rotations, and foldable aspect-ratio transitions.
    class TemporalDepthFuser {
    public:
        TemporalDepthFuser()
            : prevGw_(0), prevGh_(0), prevStep_(1), prevTimestampSec_(0.0), hasPrev_(false) {
            prevBasis_ = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
        }

        void Reset() {
            prevDepth_.clear();
            prevWeight_.clear();
            prevGw_ = 0;
            prevGh_ = 0;
            prevStep_ = 1;
            prevTimestampSec_ = 0.0;
            hasPrev_ = false;
        }

        void Fuse(std::vector<float>& depth,
                  std::vector<uint8_t>& valid,
                  std::vector<float>& weight,
                  const std::vector<uint8_t>* floorState,
                  const DepthRayBasis& curBasis,
                  int gw,
                  int gh,
                  int step,
                  double timestampSec,
                  float decayAlpha,
                  float maxWeight,
                  int& outFusedCount) {
            outFusedCount = 0;
            const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
            if (gw <= 0 || gh <= 0 || step <= 0 || depth.size() != total || valid.size() != total) {
                return;
            }
            if (weight.size() != total) {
                weight.assign(total, 1.0f);
            }

            const float alpha = std::max(0.0f, std::min(0.95f, decayAlpha));
            const float capW = std::max(1.0f, maxWeight);
            const bool hasFloor = (floorState != nullptr) && (floorState->size() == total);

            bool canFuse = hasPrev_ && prevGw_ > 0 && prevGh_ > 0 && !prevDepth_.empty();
            if (canFuse) {
                const double dt = timestampSec - prevTimestampSec_;
                if (dt <= 0.0 || dt > 0.6) {
                    canFuse = false;
                }
            }
            if (canFuse) {
                const float dcx = curBasis.cam.x - prevBasis_.cam.x;
                const float dcy = curBasis.cam.y - prevBasis_.cam.y;
                const float dcz = curBasis.cam.z - prevBasis_.cam.z;
                if (dcx * dcx + dcy * dcy + dcz * dcz > 0.36f) { // > 0.6m jump
                    canFuse = false;
                }
            }

            if (canFuse) {
                const RayBasisProjector projector(curBasis);
                if (projector.valid) {
                    std::vector<float> reprojDepth(total, 0.0f);
                    std::vector<float> reprojWeight(total, 0.0f);
                    const float invStep = 1.0f / static_cast<float>(step);

                    for (int py = 0; py < prevGh_; ++py) {
                        const size_t pRow = static_cast<size_t>(py) * static_cast<size_t>(prevGw_);
                        const float fpy = static_cast<float>(py * prevStep_) + 0.5f;
                        for (int px = 0; px < prevGw_; ++px) {
                            const size_t pIdx = pRow + static_cast<size_t>(px);
                            const float pw = prevWeight_[pIdx];
                            const float pd = prevDepth_[pIdx];
                            if (pw <= 0.0f || pd <= 0.0f) continue;

                            const float fpx = static_cast<float>(px * prevStep_) + 0.5f;
                            const Vec3 world{
                                prevBasis_.cam.x + (prevBasis_.origin.x + prevBasis_.dx.x * fpx + prevBasis_.dy.x * fpy) * pd,
                                prevBasis_.cam.y + (prevBasis_.origin.y + prevBasis_.dx.y * fpx + prevBasis_.dy.y * fpy) * pd,
                                prevBasis_.cam.z + (prevBasis_.origin.z + prevBasis_.dx.z * fpx + prevBasis_.dy.z * fpy) * pd
                            };

                            float cpx = 0.0f, cpy = 0.0f, cz = 0.0f;
                            if (!projector.Project(world, cpx, cpy, cz)) continue;
                            const int gx = static_cast<int>(std::floor(cpx * invStep + 0.5f));
                            const int gy = static_cast<int>(std::floor(cpy * invStep + 0.5f));
                            if (gx < 0 || gx >= gw || gy < 0 || gy >= gh) continue;

                            const size_t cIdx = static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx);
                            // Z-buffer with same-surface merge: avoid min-noise bias when multiple
                            // previous cells map to the same destination cell, while keeping true
                            // closer foreground occluders.
                            if (reprojDepth[cIdx] <= 0.0f) {
                                reprojDepth[cIdx] = cz;
                                reprojWeight[cIdx] = pw;
                            } else {
                                const float occludeGate = std::max(0.05f, 0.03f * reprojDepth[cIdx]);
                                if (cz < reprojDepth[cIdx] - occludeGate) {
                                    reprojDepth[cIdx] = cz;
                                    reprojWeight[cIdx] = pw;
                                } else if (std::fabs(cz - reprojDepth[cIdx]) <= occludeGate) {
                                    const float wSum = reprojWeight[cIdx] + pw;
                                    reprojDepth[cIdx] = (reprojDepth[cIdx] * reprojWeight[cIdx] + cz * pw) / wSum;
                                    reprojWeight[cIdx] = wSum;
                                }
                            }
                        }
                    }

                    // Snapshot current validity so carry-forward neighbor checks don't cascade.
                    const std::vector<uint8_t> curValid = valid;
                    const std::vector<float> curDepth = depth;
                    const std::vector<float> curWeight = weight;

                    for (int gy = 0; gy < gh; ++gy) {
                        const size_t rowBase = static_cast<size_t>(gy) * static_cast<size_t>(gw);
                        for (int gx = 0; gx < gw; ++gx) {
                            const size_t idx = rowBase + static_cast<size_t>(gx);
                            if (hasFloor && (*floorState)[idx] == FLOOR_REPAIRED) continue;

                            const float zPrev = reprojDepth[idx];
                            const float wPrevRaw = reprojWeight[idx];
                            if (zPrev <= 0.0f || wPrevRaw <= 0.0f) continue;

                            const float wPrev = alpha * wPrevRaw;
                            if (curValid[idx]) {
                                const float zCur = curDepth[idx];
                                const float wCur = std::max(0.1f, curWeight[idx]);
                                const float tau = std::max(0.035f, 0.032f * zCur);
                                if (std::fabs(zCur - zPrev) <= tau) {
                                    const float wSum = wCur + wPrev;
                                    depth[idx] = (wCur * zCur + wPrev * zPrev) / wSum;
                                    weight[idx] = std::min(capW, wSum);
                                    ++outFusedCount;
                                }
                            } else if (wPrevRaw >= 1.4f) {
                                // Carry forward only reliably observed points anchored to a nearby valid neighbor.
                                const float tau2 = 2.0f * std::max(0.03f, 0.025f * zPrev);
                                bool supported = false;
                                if (gx > 0 && curValid[idx - 1] && std::fabs(curDepth[idx - 1] - zPrev) <= tau2) supported = true;
                                if (!supported && gx + 1 < gw && curValid[idx + 1] && std::fabs(curDepth[idx + 1] - zPrev) <= tau2) supported = true;
                                if (!supported && gy > 0 && curValid[idx - static_cast<size_t>(gw)] && std::fabs(curDepth[idx - static_cast<size_t>(gw)] - zPrev) <= tau2) supported = true;
                                if (!supported && gy + 1 < gh && curValid[idx + static_cast<size_t>(gw)] && std::fabs(curDepth[idx + static_cast<size_t>(gw)] - zPrev) <= tau2) supported = true;
                                if (supported) {
                                    depth[idx] = zPrev;
                                    valid[idx] = 1;
                                    weight[idx] = std::min(capW, wPrev);
                                    ++outFusedCount;
                                }
                            }
                        }
                    }
                }
            }

            // Store fused state for the next frame.
            prevDepth_.resize(total);
            prevWeight_.resize(total);
            for (size_t i = 0; i < total; ++i) {
                if (valid[i] && depth[i] > 0.0f) {
                    prevDepth_[i] = depth[i];
                    prevWeight_[i] = std::max(0.1f, weight[i]);
                } else {
                    prevDepth_[i] = 0.0f;
                    prevWeight_[i] = 0.0f;
                }
            }
            prevGw_ = gw;
            prevGh_ = gh;
            prevStep_ = step;
            prevBasis_ = curBasis;
            prevTimestampSec_ = timestampSec;
            hasPrev_ = true;
        }

    private:
        std::vector<float> prevDepth_;
        std::vector<float> prevWeight_;
        int prevGw_;
        int prevGh_;
        int prevStep_;
        DepthRayBasis prevBasis_;
        double prevTimestampSec_;
        bool hasPrev_;
    };

}
