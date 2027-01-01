#include <cassert>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include "../../common/arcore/pose_refine.h"

namespace {
    // Ray-intersects a synthetic multi-plane corner room (floor + back wall + left wall + right wall)
    // so all 6 DOF (tx, ty, tz, rx, ry, rz) are strongly constrained.
    float IntersectCornerRoom(const oc::Vec3& cam, const oc::Vec3& dir) {
        float best = std::numeric_limits<float>::max();
        auto testPlane = [&](float nx, float ny, float nz, float d) {
            const float denom = nx * dir.x + ny * dir.y + nz * dir.z;
            if (std::fabs(denom) < 1e-5f) return;
            const float t = (d - (nx * cam.x + ny * cam.y + nz * cam.z)) / denom;
            if (t > 0.25f && t < best) best = t;
        };
        testPlane(0.0f, 1.0f, 0.0f, -0.7f);  // floor y = -0.7
        testPlane(0.0f, 0.0f, 1.0f, -2.0f);  // back wall z = -2.0
        testPlane(1.0f, 0.0f, 0.0f, -0.7f);  // left wall x = -0.7 (inside FOV)
        testPlane(1.0f, 0.0f, 0.0f,  0.7f);  // right wall x = +0.7 (inside FOV)
        return (best < 10.0f) ? best : 0.0f;
    }

    oc::DepthRayBasis MakeBasis(int gw, int gh) {
        const float focal = static_cast<float>(gw) * 0.9f;
        const float dx = 1.0f / focal;
        const float dy = -1.0f / focal;
        return {
            {0.0f, 0.0f, 0.0f},
            {-static_cast<float>(gw) * 0.5f * dx, -static_cast<float>(gh) * 0.5f * dy, -1.0f},
            {dx, 0.0f, 0.0f},
            {0.0f, dy, 0.0f}
        };
    }

    void RenderRoom(const oc::DepthRayBasis& basis,
                    int gw, int gh,
                    std::vector<float>& depth,
                    std::vector<uint8_t>& valid) {
        depth.assign(static_cast<size_t>(gw) * static_cast<size_t>(gh), 0.0f);
        valid.assign(static_cast<size_t>(gw) * static_cast<size_t>(gh), 0);
        for (int gy = 0; gy < gh; ++gy) {
            const float fy = static_cast<float>(gy) + 0.5f;
            for (int gx = 0; gx < gw; ++gx) {
                const float fx = static_cast<float>(gx) + 0.5f;
                const oc::Vec3 dir{
                    basis.origin.x + basis.dx.x * fx + basis.dy.x * fy,
                    basis.origin.y + basis.dx.y * fx + basis.dy.y * fy,
                    basis.origin.z + basis.dx.z * fx + basis.dy.z * fy
                };
                const float z = IntersectCornerRoom(basis.cam, dir);
                const size_t idx = static_cast<size_t>(gy) * static_cast<size_t>(gw) + static_cast<size_t>(gx);
                if (z > 0.25f && z < 4.5f) {
                    depth[idx] = z;
                    valid[idx] = 1;
                }
            }
        }
    }
}

int main() {
    const int gw = 80;
    const int gh = 60;
    const oc::DepthRayBasis trueBasis = MakeBasis(gw, gh);

    std::vector<float> refDepth;
    std::vector<uint8_t> refValid;
    RenderRoom(trueBasis, gw, gh, refDepth, refValid);

    // 1. Seed reference frame.
    oc::PoseRefiner refiner;
    const oc::PoseRefineResult r0 = refiner.Refine(refDepth, refValid, trueBasis, gw, gh, 1, 1.00);
    assert(!r0.applied);

    // 2. Same pose with zero drift should NOT apply any spurious shift.
    const oc::PoseRefineResult rZero = refiner.Refine(refDepth, refValid, trueBasis, gw, gh, 1, 1.033);
    assert(!rZero.applied);

    // 3. Inject 12 mm translation + 0.7 deg rotation drift into the reported basis.
    const oc::RigidPose drift{
        {0.008f, -0.006f, 0.007f},
        oc::QuatFromRotVec({0.007f, -0.009f, 0.004f})
    };
    const oc::DepthRayBasis driftedBasis = oc::ApplyRigidToBasis(trueBasis, drift);
    const oc::PoseRefineResult rFix = refiner.Refine(refDepth, refValid, driftedBasis, gw, gh, 1, 1.066);
    std::printf("pose_refine_test: applied=%d before=%.2fmm after=%.2fmm shift=%.2fmm rot=%.2fdeg corr=%d\n",
                rFix.applied ? 1 : 0, rFix.beforeRmseMm, rFix.afterRmseMm,
                rFix.shiftMm, rFix.rotDeg, rFix.correspondences);
    std::fflush(stdout);
    assert(rFix.applied);
    assert(rFix.afterRmseMm < rFix.beforeRmseMm * 0.5f);

    const oc::DepthRayBasis recovered = oc::ApplyRigidToBasis(driftedBasis, rFix.deltaWorld);
    const float remErrMm = std::sqrt(
        (recovered.cam.x - trueBasis.cam.x) * (recovered.cam.x - trueBasis.cam.x) +
        (recovered.cam.y - trueBasis.cam.y) * (recovered.cam.y - trueBasis.cam.y) +
        (recovered.cam.z - trueBasis.cam.z) * (recovered.cam.z - trueBasis.cam.z)) * 1000.0f;
    const float rotErrDeg = oc::QuatAngleDeg(
        oc::QuatIdentity(), oc::QuatMultiply(rFix.deltaWorld.q, drift.q));
    std::printf("pose_refine_test: remErr=%.2fmm rotErr=%.3fdeg\n", remErrMm, rotErrDeg);
    std::fflush(stdout);
    assert(remErrMm < 2.5f);

    // 4. Excessive drift (80 mm) must be safely rejected (exceeds ±20 mm cap).
    const oc::RigidPose hugeDrift{{0.08f, 0.0f, 0.0f}, oc::QuatIdentity()};
    const oc::DepthRayBasis hugeBasis = oc::ApplyRigidToBasis(trueBasis, hugeDrift);
    const oc::PoseRefineResult rHuge = refiner.Refine(refDepth, refValid, hugeBasis, gw, gh, 1, 1.099);
    assert(!rHuge.applied);

    std::printf("pose_refine_test: remErr=%.2fmm ALL PASSED\n", remErrMm);
    return 0;
}
