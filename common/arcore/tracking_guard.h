#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "depth_types.h"

namespace oc {

    struct Quat {
        float w;
        float x;
        float y;
        float z;
    };

    struct RigidPose {
        Vec3 t;
        Quat q;
    };

    struct TrackedAnchorSample {
        RigidPose initialPose;
        RigidPose livePose;
        bool isZero;
    };

    enum TrackingStateCode {
        TRACK_OK = 0,
        TRACK_TOO_FAST = 1,
        TRACK_RELOCALIZING = 2,
        TRACK_LOST = 3
    };

    inline Quat QuatIdentity() { return {1.0f, 0.0f, 0.0f, 0.0f}; }

    inline Quat QuatNormalize(const Quat& q) {
        const float n2 = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
        if (!std::isfinite(n2) || n2 < 1e-12f) return QuatIdentity();
        const float inv = 1.0f / std::sqrt(n2);
        return {q.w * inv, q.x * inv, q.y * inv, q.z * inv};
    }

    inline Quat QuatConjugate(const Quat& q) { return {q.w, -q.x, -q.y, -q.z}; }

    inline Quat QuatMultiply(const Quat& a, const Quat& b) {
        return {
            a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
            a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w
        };
    }

    inline Vec3 QuatRotate(const Quat& qIn, const Vec3& v) {
        const Quat q = QuatNormalize(qIn);
        // t = 2 * cross(q.xyz, v)
        const float tx = 2.0f * (q.y * v.z - q.z * v.y);
        const float ty = 2.0f * (q.z * v.x - q.x * v.z);
        const float tz = 2.0f * (q.x * v.y - q.y * v.x);
        return {
            v.x + q.w * tx + (q.y * tz - q.z * ty),
            v.y + q.w * ty + (q.z * tx - q.x * tz),
            v.z + q.w * tz + (q.x * ty - q.y * tx)
        };
    }

    inline float QuatDot(const Quat& a, const Quat& b) {
        return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z;
    }

    inline float QuatAngleDeg(const Quat& aIn, const Quat& bIn) {
        const Quat a = QuatNormalize(aIn);
        const Quat b = QuatNormalize(bIn);
        float d = std::fabs(QuatDot(a, b));
        if (d > 1.0f) d = 1.0f;
        constexpr float kRadToDeg = 57.29577951308232f;
        return 2.0f * std::acos(d) * kRadToDeg;
    }

    inline Quat QuatSlerp(const Quat& aIn, const Quat& bIn, float t) {
        Quat a = QuatNormalize(aIn);
        Quat b = QuatNormalize(bIn);
        float dot = QuatDot(a, b);
        if (dot < 0.0f) {
            b = {-b.w, -b.x, -b.y, -b.z};
            dot = -dot;
        }
        const float clampedT = std::max(0.0f, std::min(1.0f, t));
        if (dot > 0.9995f) {
            return QuatNormalize({
                a.w + (b.w - a.w) * clampedT,
                a.x + (b.x - a.x) * clampedT,
                a.y + (b.y - a.y) * clampedT,
                a.z + (b.z - a.z) * clampedT
            });
        }
        const float theta0 = std::acos(std::min(1.0f, dot));
        const float sinTheta0 = std::sin(theta0);
        const float theta = theta0 * clampedT;
        const float s0 = std::cos(theta) - dot * std::sin(theta) / sinTheta0;
        const float s1 = std::sin(theta) / sinTheta0;
        return QuatNormalize({
            s0 * a.w + s1 * b.w,
            s0 * a.x + s1 * b.x,
            s0 * a.y + s1 * b.y,
            s0 * a.z + s1 * b.z
        });
    }

    inline Quat QuatFromRotVec(const Vec3& w) {
        const float theta = std::sqrt(w.x * w.x + w.y * w.y + w.z * w.z);
        if (!std::isfinite(theta) || theta < 1e-7f) {
            return QuatNormalize({1.0f, 0.5f * w.x, 0.5f * w.y, 0.5f * w.z});
        }
        const float half = 0.5f * theta;
        const float s = std::sin(half) / theta;
        return QuatNormalize({std::cos(half), w.x * s, w.y * s, w.z * s});
    }

    // Extracts rotation quaternion from a column-major 4x4 matrix (OpenGL/GLM layout).
    inline Quat QuatFromMat4ColMajor(const float m[16]) {
        const float r00 = m[0], r10 = m[1], r20 = m[2];
        const float r01 = m[4], r11 = m[5], r21 = m[6];
        const float r02 = m[8], r12 = m[9], r22 = m[10];
        const float trace = r00 + r11 + r22;
        Quat q;
        if (trace > 0.0f) {
            const float s = 0.5f / std::sqrt(trace + 1.0f);
            q.w = 0.25f / s;
            q.x = (r21 - r12) * s;
            q.y = (r02 - r20) * s;
            q.z = (r10 - r01) * s;
        } else if (r00 > r11 && r00 > r22) {
            const float s = 2.0f * std::sqrt(std::max(1e-12f, 1.0f + r00 - r11 - r22));
            q.w = (r21 - r12) / s;
            q.x = 0.25f * s;
            q.y = (r01 + r10) / s;
            q.z = (r02 + r20) / s;
        } else if (r11 > r22) {
            const float s = 2.0f * std::sqrt(std::max(1e-12f, 1.0f + r11 - r00 - r22));
            q.w = (r02 - r20) / s;
            q.x = (r01 + r10) / s;
            q.y = 0.25f * s;
            q.z = (r12 + r21) / s;
        } else {
            const float s = 2.0f * std::sqrt(std::max(1e-12f, 1.0f + r22 - r00 - r11));
            q.w = (r10 - r01) / s;
            q.x = (r02 + r20) / s;
            q.y = (r12 + r21) / s;
            q.z = 0.25f * s;
        }
        return QuatNormalize(q);
    }

    inline RigidPose RigidIdentity() {
        return {{0.0f, 0.0f, 0.0f}, QuatIdentity()};
    }

    inline RigidPose RigidFromMat4ColMajor(const float m[16]) {
        return {{m[12], m[13], m[14]}, QuatFromMat4ColMajor(m)};
    }

    inline void RigidToMat4ColMajor(const RigidPose& p, float out[16]) {
        const Quat q = QuatNormalize(p.q);
        const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
        const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
        const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

        out[0] = 1.0f - 2.0f * (yy + zz);
        out[1] = 2.0f * (xy + wz);
        out[2] = 2.0f * (xz - wy);
        out[3] = 0.0f;

        out[4] = 2.0f * (xy - wz);
        out[5] = 1.0f - 2.0f * (xx + zz);
        out[6] = 2.0f * (yz + wx);
        out[7] = 0.0f;

        out[8] = 2.0f * (xz + wy);
        out[9] = 2.0f * (yz - wx);
        out[10] = 1.0f - 2.0f * (xx + yy);
        out[11] = 0.0f;

        out[12] = p.t.x;
        out[13] = p.t.y;
        out[14] = p.t.z;
        out[15] = 1.0f;
    }

    inline RigidPose RigidInverse(const RigidPose& p) {
        const Quat qInv = QuatConjugate(QuatNormalize(p.q));
        const Vec3 rt = QuatRotate(qInv, p.t);
        return {{-rt.x, -rt.y, -rt.z}, qInv};
    }

    inline RigidPose RigidCompose(const RigidPose& a, const RigidPose& b) {
        const Vec3 rbt = QuatRotate(a.q, b.t);
        return {
            {a.t.x + rbt.x, a.t.y + rbt.y, a.t.z + rbt.z},
            QuatNormalize(QuatMultiply(a.q, b.q))
        };
    }

    // Multi-anchor SE(3) drift corrector with MAD/median outlier rejection and safe hold when
    // anchors briefly lose tracking so the reconstructed world never snaps back to identity.
    class AnchorDriftCorrector {
    public:
        AnchorDriftCorrector()
            : lastZero_(RigidIdentity()), hasLast_(false), lastCorrectionMm_(0.0f) {}

        void Reset() {
            lastZero_ = RigidIdentity();
            hasLast_ = false;
            lastCorrectionMm_ = 0.0f;
        }

        RigidPose Update(const std::vector<TrackedAnchorSample>& samples, const Vec3& cameraPos) {
            if (samples.empty()) {
                return lastZero_;
            }

            const size_t n = samples.size();
            std::vector<RigidPose> deltas;
            deltas.reserve(n);
            for (size_t i = 0; i < n; ++i) {
                deltas.push_back(RigidCompose(samples[i].livePose,
                                              RigidInverse(samples[i].initialPose)));
            }

            std::vector<uint8_t> inlier(n, 1);
            if (n >= 3) {
                std::vector<float> xs(n), ys(n), zs(n);
                for (size_t i = 0; i < n; ++i) {
                    xs[i] = deltas[i].t.x;
                    ys[i] = deltas[i].t.y;
                    zs[i] = deltas[i].t.z;
                }
                const float mx = Median(xs);
                const float my = Median(ys);
                const float mz = Median(zs);

                std::vector<float> dists(n);
                size_t refIdx = 0;
                for (size_t i = 0; i < n; ++i) {
                    const float dx = deltas[i].t.x - mx;
                    const float dy = deltas[i].t.y - my;
                    const float dz = deltas[i].t.z - mz;
                    dists[i] = std::sqrt(dx * dx + dy * dy + dz * dz);
                    if (dists[i] < dists[refIdx]) refIdx = i;
                }
                std::vector<float> distsCopy = dists;
                const float mad = Median(distsCopy);
                const float tGate = std::max(0.04f, 3.0f * mad);
                const Quat qRef = deltas[refIdx].q;

                size_t kept = 0;
                for (size_t i = 0; i < n; ++i) {
                    if (dists[i] > tGate || QuatAngleDeg(deltas[i].q, qRef) > 8.0f) {
                        inlier[i] = 0;
                    } else {
                        ++kept;
                    }
                }
                if (kept == 0) {
                    inlier[refIdx] = 1;
                }
            }

            double sumW = 0.0;
            double tx = 0.0, ty = 0.0, tz = 0.0;
            double qw = 0.0, qx = 0.0, qy = 0.0, qz = 0.0;
            bool hasRefQ = false;
            Quat qAlign = QuatIdentity();

            for (size_t i = 0; i < n; ++i) {
                if (!inlier[i]) continue;
                const Vec3& ap = samples[i].livePose.t;
                const float dx = ap.x - cameraPos.x;
                const float dy = ap.y - cameraPos.y;
                const float dz = ap.z - cameraPos.z;
                const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
                const double w = (1.0 / (0.5 + static_cast<double>(dist))) *
                                 (samples[i].isZero ? 1.35 : 1.0);

                tx += w * static_cast<double>(deltas[i].t.x);
                ty += w * static_cast<double>(deltas[i].t.y);
                tz += w * static_cast<double>(deltas[i].t.z);

                Quat q = QuatNormalize(deltas[i].q);
                if (!hasRefQ) {
                    qAlign = q;
                    hasRefQ = true;
                } else if (QuatDot(q, qAlign) < 0.0f) {
                    q = {-q.w, -q.x, -q.y, -q.z};
                }
                qw += w * static_cast<double>(q.w);
                qx += w * static_cast<double>(q.x);
                qy += w * static_cast<double>(q.y);
                qz += w * static_cast<double>(q.z);
                sumW += w;
            }

            if (sumW <= 1e-12) {
                return lastZero_;
            }

            const RigidPose blended{
                {static_cast<float>(tx / sumW),
                 static_cast<float>(ty / sumW),
                 static_cast<float>(tz / sumW)},
                QuatNormalize({static_cast<float>(qw / sumW),
                               static_cast<float>(qx / sumW),
                               static_cast<float>(qy / sumW),
                               static_cast<float>(qz / sumW)})
            };

            if (!hasLast_) {
                lastZero_ = blended;
                hasLast_ = true;
                lastCorrectionMm_ = 0.0f;
            } else {
                const float dx = blended.t.x - lastZero_.t.x;
                const float dy = blended.t.y - lastZero_.t.y;
                const float dz = blended.t.z - lastZero_.t.z;
                lastCorrectionMm_ = std::sqrt(dx * dx + dy * dy + dz * dz) * 1000.0f;

                constexpr float kAlpha = 0.30f;
                lastZero_.t.x += (blended.t.x - lastZero_.t.x) * kAlpha;
                lastZero_.t.y += (blended.t.y - lastZero_.t.y) * kAlpha;
                lastZero_.t.z += (blended.t.z - lastZero_.t.z) * kAlpha;
                lastZero_.q = QuatSlerp(lastZero_.q, blended.q, kAlpha);
            }
            return lastZero_;
        }

        float LastCorrectionMm() const { return lastCorrectionMm_; }

    private:
        static float Median(std::vector<float>& v) {
            const size_t n = v.size();
            if (n == 0) return 0.0f;
            const size_t mid = n / 2;
            std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid), v.end());
            float m = v[mid];
            if ((n % 2) == 0 && mid > 0) {
                std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(mid - 1), v.begin() + static_cast<std::ptrdiff_t>(mid));
                m = 0.5f * (m + v[mid - 1]);
            }
            return m;
        }

        RigidPose lastZero_;
        bool hasLast_;
        float lastCorrectionMm_;
    };

    // Tracks geodesic camera velocity, detects tracking jumps, enforces relocalization settle
    // frames after tracking loss, and computes a live [0..100] tracking quality score.
    class PoseStabilityGuard {
    public:
        PoseStabilityGuard()
            : prevPos_{0.0f, 0.0f, 0.0f},
              prevQuat_(QuatIdentity()),
              prevTime_(0.0),
              hasPrev_(false),
              settleRemaining_(0),
              catastrophicJump_(false),
              quality_(0),
              state_(TRACK_LOST) {}

        void Reset() {
            prevPos_ = {0.0f, 0.0f, 0.0f};
            prevQuat_ = QuatIdentity();
            prevTime_ = 0.0;
            hasPrev_ = false;
            settleRemaining_ = 0;
            catastrophicJump_ = false;
            quality_ = 0;
            state_ = TRACK_LOST;
        }

        TrackingStateCode Update(const Vec3& camPos,
                                 const Quat& camQuatIn,
                                 double timestampSec,
                                 bool arTracking,
                                 int activeAnchorCount) {
            const Quat camQuat = QuatNormalize(camQuatIn);
            if (!arTracking) {
                hasPrev_ = false;
                settleRemaining_ = 4;
                catastrophicJump_ = false;
                quality_ = 0;
                state_ = TRACK_LOST;
                return state_;
            }

            if (!hasPrev_) {
                prevPos_ = camPos;
                prevQuat_ = camQuat;
                prevTime_ = timestampSec;
                hasPrev_ = true;
                catastrophicJump_ = false;
                quality_ = activeAnchorCount > 0 ? 75 : 55;
                if (settleRemaining_ > 0) {
                    --settleRemaining_;
                    state_ = TRACK_RELOCALIZING;
                } else {
                    state_ = TRACK_OK;
                }
                return state_;
            }

            const float dt = static_cast<float>(std::max(1e-3, std::min(1.0, timestampSec - prevTime_)));
            const float dx = camPos.x - prevPos_.x;
            const float dy = camPos.y - prevPos_.y;
            const float dz = camPos.z - prevPos_.z;
            const float ds = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float dAngle = QuatAngleDeg(prevQuat_, camQuat);

            prevPos_ = camPos;
            prevQuat_ = camQuat;
            prevTime_ = timestampSec;

            if (ds > 0.60f || (dAngle > 55.0f && dt < 0.25f)) {
                catastrophicJump_ = true;
                settleRemaining_ = 5;
                state_ = TRACK_RELOCALIZING;
                quality_ = 10;
                return state_;
            }

            if ((ds > 0.22f || dAngle > 30.0f) && dt < 0.25f) {
                catastrophicJump_ = false;
                settleRemaining_ = 4;
                state_ = TRACK_RELOCALIZING;
                quality_ = 25;
                return state_;
            }

            const float linSpeed = ds / dt;
            const float angSpeed = dAngle / dt;
            if (linSpeed > 1.05f || angSpeed > 55.0f) {
                catastrophicJump_ = false;
                state_ = TRACK_TOO_FAST;
                quality_ = std::max(25, std::min(60, static_cast<int>(65.0f - 15.0f * linSpeed)));
                return state_;
            }

            if (settleRemaining_ > 0) {
                --settleRemaining_;
                catastrophicJump_ = false;
                state_ = TRACK_RELOCALIZING;
                quality_ = 65;
                return state_;
            }

            catastrophicJump_ = false;
            state_ = TRACK_OK;
            int q = 100;
            q -= static_cast<int>(std::min(18.0f, linSpeed * 12.0f + angSpeed * 0.22f));
            if (activeAnchorCount <= 0) q -= 20;
            else if (activeAnchorCount == 1) q -= 8;
            quality_ = std::max(40, std::min(100, q));
            return state_;
        }

        bool ShouldSkipIntegration() const { return state_ != TRACK_OK; }

        bool ConsumeCatastrophicJump() {
            const bool val = catastrophicJump_;
            catastrophicJump_ = false;
            return val;
        }

        int Quality() const { return quality_; }

        TrackingStateCode State() const { return state_; }

    private:
        Vec3 prevPos_;
        Quat prevQuat_;
        double prevTime_;
        bool hasPrev_;
        int settleRemaining_;
        bool catastrophicJump_;
        int quality_;
        TrackingStateCode state_;
    };

}
