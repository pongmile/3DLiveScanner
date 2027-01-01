#include <cassert>
#include <cmath>
#include <cstdio>
#include <vector>

#include "../../common/arcore/tracking_guard.h"

static bool Near(float a, float b, float eps) {
    return std::fabs(a - b) <= eps;
}

int main() {
    // 1. AnchorDriftCorrector: single anchor, multi-anchor MAD outlier rejection, safe hold.
    {
        oc::AnchorDriftCorrector dc;
        const oc::Vec3 cam{0.0f, 0.0f, 0.0f};

        // Empty sample before init returns identity.
        const oc::RigidPose init = dc.Update({}, cam);
        assert(Near(init.t.x, 0.0f, 1e-5f) && Near(init.q.w, 1.0f, 1e-5f));

        // 4 anchors with +0.02m X drift, plus 1 corrupted outlier (+0.50m X).
        std::vector<oc::TrackedAnchorSample> samples;
        for (int i = 0; i < 4; ++i) {
            oc::TrackedAnchorSample s;
            s.initialPose = {{static_cast<float>(i) * 0.5f, 0.0f, -1.0f}, oc::QuatIdentity()};
            s.livePose = {{static_cast<float>(i) * 0.5f + 0.02f, 0.0f, -1.0f}, oc::QuatIdentity()};
            s.isZero = (i == 0);
            samples.push_back(s);
        }
        oc::TrackedAnchorSample bad;
        bad.initialPose = {{0.2f, 0.0f, -1.2f}, oc::QuatIdentity()};
        bad.livePose = {{0.70f, 0.0f, -1.2f}, oc::QuatIdentity()}; // +0.50m outlier!
        bad.isZero = false;
        samples.push_back(bad);

        oc::RigidPose res = dc.Update(samples, cam);
        assert(Near(res.t.x, 0.02f, 0.002f)); // Outlier rejected cleanly!

        // Safe hold when all anchors briefly disappear (MUST NOT snap back to identity!).
        const oc::RigidPose held = dc.Update({}, cam);
        assert(Near(held.t.x, 0.02f, 0.002f));

        // Smooth convergence toward a new real drift (+0.05m X).
        for (auto& s : samples) {
            if (s.initialPose.t.z < -1.1f) {
                s.livePose.t.x = s.initialPose.t.x + 0.05f;
            } else {
                s.livePose.t.x = s.initialPose.t.x + 0.05f;
            }
        }
        for (int k = 0; k < 12; ++k) {
            res = dc.Update(samples, cam);
        }
        assert(Near(res.t.x, 0.05f, 0.003f));
    }

    // 2. PoseStabilityGuard: smooth OK, motion-blur gate, moderate jump settle, catastrophic jump.
    {
        oc::PoseStabilityGuard guard;
        const oc::Quat id = oc::QuatIdentity();

        // First tracking frame OK.
        assert(guard.Update({0, 0, 0}, id, 1.00, true, 3) == oc::TRACK_OK);
        assert(!guard.ShouldSkipIntegration());
        assert(guard.Quality() >= 70);

        // Smooth slow pan (0.01m in 0.033s = 0.30 m/s).
        assert(guard.Update({0.01f, 0, 0}, id, 1.033, true, 3) == oc::TRACK_OK);
        assert(guard.Quality() >= 80);

        // Fast whip-pan (0.06m in 0.033s = 1.82 m/s -> motion blur gate).
        assert(guard.Update({0.07f, 0, 0}, id, 1.066, true, 3) == oc::TRACK_TOO_FAST);
        assert(guard.ShouldSkipIntegration());

        // Moderate jump (0.30m in 0.033s -> auto-relocalizing, NOT catastrophic).
        assert(guard.Update({0.37f, 0, 0}, id, 1.099, true, 3) == oc::TRACK_RELOCALIZING);
        assert(!guard.ConsumeCatastrophicJump());
        // 4 settle frames required to return to TRACK_OK.
        for (int i = 0; i < 4; ++i) {
            assert(guard.Update({0.37f, 0, 0}, id, 1.132 + 0.033 * i, true, 3) == oc::TRACK_RELOCALIZING);
        }
        assert(guard.Update({0.37f, 0, 0}, id, 1.30, true, 3) == oc::TRACK_OK);

        // Catastrophic jump (0.90m in 0.033s).
        assert(guard.Update({1.27f, 0, 0}, id, 1.333, true, 3) == oc::TRACK_RELOCALIZING);
        assert(guard.ConsumeCatastrophicJump());
        assert(!guard.ConsumeCatastrophicJump()); // cleared after consume

        // Lost -> regained triggers settle.
        assert(guard.Update({1.27f, 0, 0}, id, 1.366, false, 0) == oc::TRACK_LOST);
        assert(guard.Quality() == 0);
        assert(guard.Update({1.27f, 0, 0}, id, 1.400, true, 2) == oc::TRACK_RELOCALIZING);
    }

    // 3. Mat4 round-trip check.
    {
        const oc::RigidPose p{{1.2f, -0.5f, 3.1f}, oc::QuatFromRotVec({0.1f, -0.2f, 0.05f})};
        float mat[16];
        oc::RigidToMat4ColMajor(p, mat);
        const oc::RigidPose back = oc::RigidFromMat4ColMajor(mat);
        assert(Near(p.t.x, back.t.x, 1e-5f));
        assert(Near(p.t.y, back.t.y, 1e-5f));
        assert(Near(p.t.z, back.t.z, 1e-5f));
        assert(oc::QuatAngleDeg(p.q, back.q) < 0.01f);
    }

    std::printf("tracking_guard_test: ALL PASSED\n");
    return 0;
}
