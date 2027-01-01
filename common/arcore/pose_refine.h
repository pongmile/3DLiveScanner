#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "depth_types.h"
#include "tracking_guard.h"

namespace oc {

    struct PoseRefineResult {
        bool applied;
        RigidPose deltaWorld;
        float beforeRmseMm;
        float afterRmseMm;
        float shiftMm;
        float rotDeg;
        int correspondences;

        PoseRefineResult()
            : applied(false),
              deltaWorld(RigidIdentity()),
              beforeRmseMm(0.0f),
              afterRmseMm(0.0f),
              shiftMm(0.0f),
              rotDeg(0.0f),
              correspondences(0) {}
    };

    inline DepthRayBasis ApplyRigidToBasis(const DepthRayBasis& b, const RigidPose& delta) {
        const Vec3 rc = QuatRotate(delta.q, b.cam);
        return {
            {rc.x + delta.t.x, rc.y + delta.t.y, rc.z + delta.t.z},
            QuatRotate(delta.q, b.origin),
            QuatRotate(delta.q, b.dx),
            QuatRotate(delta.q, b.dy)
        };
    }

    // Real-time 6-DOF projective point-to-plane Huber Gauss-Newton pose refiner.
    // Aligns each frame's filtered depth grid against the previous frame with strict
    // safety caps (±20 mm, ±1.2 deg) and requires >=8% RMSE reduction before applying.
    class PoseRefiner {
    public:
        PoseRefiner()
            : prevGw_(0), prevGh_(0), prevStep_(1), prevTimestamp_(0.0), hasPrev_(false) {
            prevBasis_ = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}};
        }

        void Reset() {
            prevDepth_.clear();
            prevValid_.clear();
            prevGw_ = 0;
            prevGh_ = 0;
            prevStep_ = 1;
            prevTimestamp_ = 0.0;
            hasPrev_ = false;
        }

        PoseRefineResult Refine(const std::vector<float>& curDepth,
                                const std::vector<uint8_t>& curValid,
                                const DepthRayBasis& curBasis,
                                int gw,
                                int gh,
                                int step,
                                double timestampSec) {
            PoseRefineResult result;
            const size_t total = static_cast<size_t>(gw) * static_cast<size_t>(gh);
            if (gw <= 0 || gh <= 0 || step <= 0 ||
                curDepth.size() != total || curValid.size() != total) {
                return result;
            }

            bool canRun = hasPrev_ && prevGw_ >= 4 && prevGh_ >= 4 && !prevDepth_.empty();
            if (canRun) {
                const double dt = timestampSec - prevTimestamp_;
                if (dt <= 0.0 || dt > 0.5) canRun = false;
            }
            if (canRun) {
                const float dx = curBasis.cam.x - prevBasis_.cam.x;
                const float dy = curBasis.cam.y - prevBasis_.cam.y;
                const float dz = curBasis.cam.z - prevBasis_.cam.z;
                if (dx * dx + dy * dy + dz * dz > 0.1225f) canRun = false; // > 0.35m jump
            }

            DepthRayBasis snapshotBasis = curBasis;

            if (canRun) {
                const RayBasisProjector prevProj(prevBasis_);
                if (prevProj.valid) {
                    std::vector<Vec3> samples;
                    samples.reserve(480);
                    const int stride = std::max(1, static_cast<int>(std::sqrt(static_cast<double>(total) / 400.0)));
                    for (int gy = 0; gy < gh; gy += stride) {
                        const size_t row = static_cast<size_t>(gy) * static_cast<size_t>(gw);
                        const float fy = static_cast<float>(gy * step) + 0.5f;
                        for (int gx = 0; gx < gw; gx += stride) {
                            const size_t idx = row + static_cast<size_t>(gx);
                            if (!curValid[idx]) continue;
                            const float d = curDepth[idx];
                            if (d < 0.25f || d > 4.5f) continue;
                            const float fx = static_cast<float>(gx * step) + 0.5f;
                            samples.push_back({
                                curBasis.cam.x + (curBasis.origin.x + curBasis.dx.x * fx + curBasis.dy.x * fy) * d,
                                curBasis.cam.y + (curBasis.origin.y + curBasis.dx.y * fx + curBasis.dy.y * fy) * d,
                                curBasis.cam.z + (curBasis.origin.z + curBasis.dx.z * fx + curBasis.dy.z * fy) * d
                            });
                        }
                    }

                    if (samples.size() >= 64) {
                        RigidPose delta = RigidIdentity();
                        const float invPrevStep = 1.0f / static_cast<float>(prevStep_);
                        int lastCorr = 0;

                        for (int iter = 0; iter < 4; ++iter) {
                            double H[6][6] = {};
                            double g[6] = {};
                            int corr = 0;

                            for (size_t i = 0; i < samples.size(); ++i) {
                                const Vec3 rp = QuatRotate(delta.q, samples[i]);
                                const Vec3 p = {rp.x + delta.t.x, rp.y + delta.t.y, rp.z + delta.t.z};

                                Vec3 qPrev, nPrev;
                                if (!LookupPlane(prevProj, invPrevStep, p, qPrev, nPrev)) continue;

                                const float rx = p.x - qPrev.x;
                                const float ry = p.y - qPrev.y;
                                const float rz = p.z - qPrev.z;
                                const float r = nPrev.x * rx + nPrev.y * ry + nPrev.z * rz;
                                const float absR = std::fabs(r);
                                if (absR > 0.08f) continue;

                                const float w = (absR <= 0.015f) ? 1.0f : (0.015f / absR);
                                // Cross(p, nPrev) for rotation Jacobian n^T (omega x p) = (p x n)^T omega.
                                const float J[6] = {
                                    nPrev.x,
                                    nPrev.y,
                                    nPrev.z,
                                    p.y * nPrev.z - p.z * nPrev.y,
                                    p.z * nPrev.x - p.x * nPrev.z,
                                    p.x * nPrev.y - p.y * nPrev.x
                                };
                                for (int a = 0; a < 6; ++a) {
                                    g[a] -= static_cast<double>(w * J[a] * r);
                                    for (int b = 0; b < 6; ++b) {
                                        H[a][b] += static_cast<double>(w * J[a] * J[b]);
                                    }
                                }
                                ++corr;
                            }

                            lastCorr = corr;
                            if (corr < 64) break;
                            for (int a = 0; a < 6; ++a) H[a][a] += 1e-3;

                            double xi[6] = {};
                            if (!Solve6x6(H, g, xi)) break;

                            const Vec3 tStep = {
                                static_cast<float>(xi[0]),
                                static_cast<float>(xi[1]),
                                static_cast<float>(xi[2])
                            };
                            const Vec3 wStep = {
                                static_cast<float>(xi[3]),
                                static_cast<float>(xi[4]),
                                static_cast<float>(xi[5])
                            };
                            const RigidPose stepPose = {tStep, QuatFromRotVec(wStep)};
                            delta = RigidCompose(stepPose, delta);

                            const float tNorm = std::sqrt(tStep.x * tStep.x + tStep.y * tStep.y + tStep.z * tStep.z);
                            const float wNorm = std::sqrt(wStep.x * wStep.x + wStep.y * wStep.y + wStep.z * wStep.z);
                            if (tNorm < 0.0002f && wNorm < 0.0002f) break;
                        }

                        const float shiftMm = std::sqrt(
                            delta.t.x * delta.t.x + delta.t.y * delta.t.y + delta.t.z * delta.t.z) * 1000.0f;
                        const float rotDeg = QuatAngleDeg(QuatIdentity(), delta.q);

                        result.correspondences = lastCorr;
                        result.shiftMm = shiftMm;
                        result.rotDeg = rotDeg;

                        if (lastCorr >= 64 && shiftMm <= 20.0f && rotDeg <= 1.2f) {
                            double sumSqBefore = 0.0;
                            double sumSqAfter = 0.0;
                            int evalCount = 0;
                            for (size_t i = 0; i < samples.size(); ++i) {
                                Vec3 qPrev, nPrev;
                                if (!LookupPlane(prevProj, invPrevStep, samples[i], qPrev, nPrev)) continue;
                                const float rBefore = nPrev.x * (samples[i].x - qPrev.x) +
                                                      nPrev.y * (samples[i].y - qPrev.y) +
                                                      nPrev.z * (samples[i].z - qPrev.z);
                                if (std::fabs(rBefore) > 0.08f) continue;

                                const Vec3 rp = QuatRotate(delta.q, samples[i]);
                                const Vec3 pAfter = {rp.x + delta.t.x, rp.y + delta.t.y, rp.z + delta.t.z};
                                const float rAfter = nPrev.x * (pAfter.x - qPrev.x) +
                                                     nPrev.y * (pAfter.y - qPrev.y) +
                                                     nPrev.z * (pAfter.z - qPrev.z);
                                sumSqBefore += static_cast<double>(rBefore * rBefore);
                                sumSqAfter += static_cast<double>(rAfter * rAfter);
                                ++evalCount;
                            }
                            if (evalCount >= 64) {
                                const float beforeMm = static_cast<float>(
                                    std::sqrt(sumSqBefore / static_cast<double>(evalCount)) * 1000.0);
                                const float afterMm = static_cast<float>(
                                    std::sqrt(sumSqAfter / static_cast<double>(evalCount)) * 1000.0);
                                result.beforeRmseMm = beforeMm;
                                result.afterRmseMm = afterMm;
                                if (afterMm < beforeMm * 0.92f && (beforeMm - afterMm) >= 0.3f) {
                                    result.applied = true;
                                    result.deltaWorld = delta;
                                    snapshotBasis = ApplyRigidToBasis(curBasis, delta);
                                }
                            }
                        }
                    }
                }
            }

            // Snapshot current frame for the next refinement cycle.
            prevDepth_ = curDepth;
            prevValid_ = curValid;
            prevGw_ = gw;
            prevGh_ = gh;
            prevStep_ = step;
            prevBasis_ = snapshotBasis;
            prevTimestamp_ = timestampSec;
            hasPrev_ = true;
            return result;
        }

    private:
        Vec3 UnprojectPrev(int gx, int gy, float d) const {
            const float fx = static_cast<float>(gx * prevStep_) + 0.5f;
            const float fy = static_cast<float>(gy * prevStep_) + 0.5f;
            return {
                prevBasis_.cam.x + (prevBasis_.origin.x + prevBasis_.dx.x * fx + prevBasis_.dy.x * fy) * d,
                prevBasis_.cam.y + (prevBasis_.origin.y + prevBasis_.dx.y * fx + prevBasis_.dy.y * fy) * d,
                prevBasis_.cam.z + (prevBasis_.origin.z + prevBasis_.dx.z * fx + prevBasis_.dy.z * fy) * d
            };
        }

        bool LookupPlane(const RayBasisProjector& proj,
                         float invPrevStep,
                         const Vec3& pWorld,
                         Vec3& outQ,
                         Vec3& outN) const {
            float px = 0.0f, py = 0.0f, pz = 0.0f;
            if (!proj.Project(pWorld, px, py, pz)) return false;
            const int gx = static_cast<int>(std::floor(px * invPrevStep + 0.5f));
            const int gy = static_cast<int>(std::floor(py * invPrevStep + 0.5f));
            if (gx <= 0 || gx >= prevGw_ - 1 || gy <= 0 || gy >= prevGh_ - 1) return false;

            const size_t idx = static_cast<size_t>(gy) * static_cast<size_t>(prevGw_) + static_cast<size_t>(gx);
            const size_t idxL = idx - 1;
            const size_t idxR = idx + 1;
            const size_t idxU = idx - static_cast<size_t>(prevGw_);
            const size_t idxD = idx + static_cast<size_t>(prevGw_);
            if (!prevValid_[idx] || !prevValid_[idxL] || !prevValid_[idxR] ||
                !prevValid_[idxU] || !prevValid_[idxD]) {
                return false;
            }
            const float dC = prevDepth_[idx];
            const float dL = prevDepth_[idxL];
            const float dR = prevDepth_[idxR];
            const float dU = prevDepth_[idxU];
            const float dD = prevDepth_[idxD];
            if (dC < 0.2f || dC > 5.0f) return false;
            if (std::fabs(dL - dC) > 0.06f || std::fabs(dR - dC) > 0.06f ||
                std::fabs(dU - dC) > 0.06f || std::fabs(dD - dC) > 0.06f) {
                return false;
            }

            const Vec3 pL = UnprojectPrev(gx - 1, gy, dL);
            const Vec3 pR = UnprojectPrev(gx + 1, gy, dR);
            const Vec3 pU = UnprojectPrev(gx, gy - 1, dU);
            const Vec3 pD = UnprojectPrev(gx, gy + 1, dD);
            const float ax = pR.x - pL.x, ay = pR.y - pL.y, az = pR.z - pL.z;
            const float bx = pD.x - pU.x, by = pD.y - pU.y, bz = pD.z - pU.z;
            const float nx = ay * bz - az * by;
            const float ny = az * bx - ax * bz;
            const float nz = ax * by - ay * bx;
            const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
            if (!std::isfinite(len) || len < 1e-6f) return false;

            outQ = UnprojectPrev(gx, gy, dC);
            outN = {nx / len, ny / len, nz / len};
            return true;
        }

        static bool Solve6x6(double A[6][6], double b[6], double x[6]) {
            double aug[6][7];
            for (int i = 0; i < 6; ++i) {
                for (int j = 0; j < 6; ++j) aug[i][j] = A[i][j];
                aug[i][6] = b[i];
            }
            for (int col = 0; col < 6; ++col) {
                int pivot = col;
                double maxAbs = std::fabs(aug[col][col]);
                for (int row = col + 1; row < 6; ++row) {
                    const double v = std::fabs(aug[row][col]);
                    if (v > maxAbs) {
                        maxAbs = v;
                        pivot = row;
                    }
                }
                if (maxAbs < 1e-12 || !std::isfinite(maxAbs)) return false;
                if (pivot != col) {
                    for (int j = col; j < 7; ++j) std::swap(aug[col][j], aug[pivot][j]);
                }
                const double invP = 1.0 / aug[col][col];
                for (int row = col + 1; row < 6; ++row) {
                    const double f = aug[row][col] * invP;
                    for (int j = col; j < 7; ++j) aug[row][j] -= f * aug[col][j];
                }
            }
            for (int i = 5; i >= 0; --i) {
                double sum = aug[i][6];
                for (int j = i + 1; j < 6; ++j) sum -= aug[i][j] * x[j];
                x[i] = sum / aug[i][i];
                if (!std::isfinite(x[i])) return false;
            }
            return true;
        }

        std::vector<float> prevDepth_;
        std::vector<uint8_t> prevValid_;
        int prevGw_;
        int prevGh_;
        int prevStep_;
        DepthRayBasis prevBasis_;
        double prevTimestamp_;
        bool hasPrev_;
    };

}
