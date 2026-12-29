#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "depth_types.h"

// Glossy floors (polished tiles, marble, wet concrete) defeat depth-from-motion and ToF alike:
//  * the depth is missing or has a low confidence, so the floor is never reconstructed, and
//  * the reflection of the ceiling is measured as a surface far below the floor. Such points are
//    not only wrong, space clearing also carves away the floor voxels in front of them.
// ARCore still finds the floor plane from the few stable features on it (grout, dust, edges).
// This header uses that plane to repair the depth, and only where the depth itself is unusable.

namespace oc {

    // Upward facing plane reported by the tracker, in the same world space as DepthRayBasis.
    // The polygon is convex and stored in plane coordinates (x along axisX, y along axisZ).
    struct SupportPlane {
        Vec3 center;
        Vec3 axisX;
        Vec3 normal;
        Vec3 axisZ;
        std::vector<Vec2> polygon;
    };

    enum FloorSample : uint8_t {
        FLOOR_UNTOUCHED = 0,  // keep whatever the sensor says
        FLOOR_REPAIRED = 1,   // depth was replaced with the plane
        FLOOR_REFLECTION = 2  // confident depth behind the floor, has to be dropped
    };

    // Depth rays and the polygon of one plane, prepared for a cheap evaluation of every pixel.
    class PlaneCaster {
    public:
        PlaneCaster(const SupportPlane& plane, const DepthRayBasis& basis)
            : origin_(ToPlane(plane, basis.origin)),
              dx_(ToPlane(plane, basis.dx)),
              dy_(ToPlane(plane, basis.dy)),
              cam_(ToPlane(plane, {basis.cam.x - plane.center.x,
                                   basis.cam.y - plane.center.y,
                                   basis.cam.z - plane.center.z})) {
            const std::vector<Vec2>& p = plane.polygon;
            const size_t n = p.size();
            if (n < 3) return;
            float area = 0.0f;
            for (size_t i = 0, j = n - 1; i < n; j = i++) {
                area += p[j].x * p[i].y - p[i].x * p[j].y;
            }
            const float winding = area < 0.0f ? -1.0f : 1.0f;
            edges_.reserve(n);
            for (size_t i = 0, j = n - 1; i < n; j = i++) {
                const float ex = p[i].x - p[j].x;
                const float ey = p[i].y - p[j].y;
                const float length = std::sqrt(ex * ex + ey * ey);
                if (length < 1e-6f) continue;
                const float nx = -winding * ey / length;
                const float ny = winding * ex / length;
                edges_.push_back({nx, ny, -(nx * p[j].x + ny * p[j].y)});
            }
        }

        float CameraHeight() const { return cam_.y; }

        // Axial depth at which the pixel ray meets the plane. Returns 0 if it never does or if the
        // ray is too flat for the plane estimate to be trusted.
        float Depth(int x, int y, Vec2& hit) const {
            const float kMinCameraHeight = 0.15f;
            const float kMinSine = 0.14f; // 8 degrees above the plane
            const float fx = static_cast<float>(x) + 0.5f;
            const float fy = static_cast<float>(y) + 0.5f;
            const float dirX = origin_.x + dx_.x * fx + dy_.x * fy;
            const float dirY = origin_.y + dx_.y * fx + dy_.y * fy;
            const float dirZ = origin_.z + dx_.z * fx + dy_.z * fy;
            if (cam_.y < kMinCameraHeight || dirY >= 0.0f) return 0.0f;
            const float lengthSq = dirX * dirX + dirY * dirY + dirZ * dirZ;
            if (dirY * dirY < kMinSine * kMinSine * lengthSq) return 0.0f;
            const float depth = cam_.y / -dirY;
            hit.x = cam_.x + dirX * depth;
            hit.y = cam_.z + dirZ * depth;
            return depth;
        }

        // Distance of the hit to the closest polygon edge, positive inside.
        float Inset(const Vec2& hit) const {
            if (edges_.size() < 3) return -1.0f;
            float inset = edges_[0].x * hit.x + edges_[0].y * hit.y + edges_[0].z;
            for (size_t i = 1; i < edges_.size(); ++i) {
                inset = std::min(inset, edges_[i].x * hit.x + edges_[i].y * hit.y + edges_[i].z);
            }
            return inset;
        }

    private:
        static Vec3 ToPlane(const SupportPlane& plane, const Vec3& v) {
            return {plane.axisX.x * v.x + plane.axisX.y * v.y + plane.axisX.z * v.z,
                    plane.normal.x * v.x + plane.normal.y * v.y + plane.normal.z * v.z,
                    plane.axisZ.x * v.x + plane.axisZ.y * v.y + plane.axisZ.z * v.z};
        }

        Vec3 origin_;
        Vec3 dx_;
        Vec3 dy_;
        Vec3 cam_;
        std::vector<Vec3> edges_; // inward unit normal and offset
    };

    // Picks the plane which covers most of the frame, -1 if there is none. Only the closest plane
    // on each ray counts: a mirrored ceiling can be tracked as a plane too, but it always lies
    // behind the real floor.
    inline int SelectSupportPlane(const std::vector<SupportPlane>& planes,
                                  const DepthRayBasis& basis, int width, int height) {
        const int kSamples = 12;
        std::vector<PlaneCaster> casters;
        casters.reserve(planes.size());
        for (const SupportPlane& plane : planes) casters.emplace_back(plane, basis);

        std::vector<int> hits(planes.size(), 0);
        for (int sy = 0; sy < kSamples; ++sy) {
            for (int sx = 0; sx < kSamples; ++sx) {
                const int x = (2 * sx + 1) * width / (2 * kSamples);
                const int y = (2 * sy + 1) * height / (2 * kSamples);
                size_t closest = planes.size();
                float closestDepth = 0.0f;
                for (size_t i = 0; i < planes.size(); ++i) {
                    Vec2 hit = {0.0f, 0.0f};
                    const float depth = casters[i].Depth(x, y, hit);
                    if (depth <= 0.0f || casters[i].Inset(hit) < 0.0f) continue;
                    if (closest < planes.size() && depth >= closestDepth) continue;
                    closest = i;
                    closestDepth = depth;
                }
                if (closest < planes.size()) ++hits[closest];
            }
        }

        const auto best = std::max_element(hits.begin(), hits.end());
        return best == hits.end() || *best == 0 ? -1 : static_cast<int>(best - hits.begin());
    }

    // Repairs the sampled depth grid in place and describes the change of each sample in `state`.
    // Confident depth on or above the floor is never touched. Returns the count of repaired samples.
    inline int RepairFloorDepth(const SupportPlane& plane, const DepthRayBasis& basis,
                                float resolution, int gridWidth, int gridHeight, int step,
                                const std::vector<uint8_t>& confidence,
                                const std::vector<float>& smoothDepth,
                                std::vector<float>& depth, std::vector<uint8_t>& valid,
                                std::vector<uint8_t>& state) {
        // Confident depth behind the floor is either a sharp reflection or a real opening such as
        // a stairwell. Neither may be covered by the floor. A reflection moves with the camera, so
        // the floor below it gets repaired from another viewpoint.
        const int kTrustedConfidence = 230;
        // The convex polygon can reach slightly over a ledge, keep good depth close to its border.
        const float kBorder = 0.1f;

        const PlaneCaster caster(plane, basis);
        const float cameraHeight = caster.CameraHeight();
        const size_t total = static_cast<size_t>(gridWidth) * static_cast<size_t>(gridHeight);
        const bool hasSmooth = !smoothDepth.empty();
        state.assign(total, FLOOR_UNTOUCHED);

        std::vector<uint8_t> object(total, 0); // something stands on the floor here
        std::vector<float> unknown;            // plane depth of samples without any estimate
        int count = 0;
        auto repair = [&](size_t idx, float planeDepth) {
            depth[idx] = planeDepth;
            valid[idx] = 1;
            state[idx] = FLOOR_REPAIRED;
            ++count;
        };

        for (int gy = 0; gy < gridHeight; ++gy) {
            for (int gx = 0; gx < gridWidth; ++gx) {
                const size_t idx = static_cast<size_t>(gy) * static_cast<size_t>(gridWidth) +
                                   static_cast<size_t>(gx);
                Vec2 hit = {0.0f, 0.0f};
                const float planeDepth = caster.Depth(gx * step, gy * step, hit);
                if (planeDepth <= 0.0f) {
                    object[idx] = valid[idx];
                    continue;
                }

                const float tolerance = std::max(0.015f, std::max(1.5f * resolution,
                                                                  0.012f * planeDepth));
                float estimate = depth[idx];
                if (!valid[idx] && hasSmooth && smoothDepth[idx] > 0.0f) {
                    estimate = smoothDepth[idx];
                }
                if (estimate <= 0.0f) {
                    if (caster.Inset(hit) > 0.0f) {
                        if (unknown.empty()) unknown.assign(total, 0.0f);
                        unknown[idx] = planeDepth;
                    }
                    continue;
                }

                const float height = cameraHeight * (1.0f - estimate / planeDepth);
                if (height > tolerance) {
                    object[idx] = 1;
                } else if (valid[idx]) {
                    if (height < -tolerance && caster.Inset(hit) > kBorder) {
                        if (confidence[idx] < kTrustedConfidence) {
                            repair(idx, planeDepth);
                        } else {
                            valid[idx] = 0;
                            state[idx] = FLOOR_REFLECTION;
                        }
                    }
                } else if (height >= -tolerance || caster.Inset(hit) > 0.0f) {
                    // Outside of the polygon the estimate has to agree with the plane.
                    repair(idx, planeDepth);
                }
            }
        }
        if (unknown.empty()) return count;

        // Samples without any estimate are either the floor or a dark object the sensor cannot see.
        // Treat them as the floor unless an object encloses them from two opposite sides.
        std::vector<uint8_t> enclosed(total, 0);
        auto sweep = [&](int lines, int length, size_t lineStride, size_t stride) {
            for (int line = 0; line < lines; ++line) {
                const size_t base = static_cast<size_t>(line) * lineStride;
                int last = -1;
                for (int i = 0; i < length; ++i) {
                    if (unknown[base + static_cast<size_t>(i) * stride] > 0.0f) continue;
                    if (last >= 0 && object[base + static_cast<size_t>(i) * stride] &&
                        object[base + static_cast<size_t>(last) * stride]) {
                        for (int k = last + 1; k < i; ++k) {
                            enclosed[base + static_cast<size_t>(k) * stride] = 1;
                        }
                    }
                    last = i;
                }
            }
        };
        sweep(gridHeight, gridWidth, static_cast<size_t>(gridWidth), 1);
        sweep(gridWidth, gridHeight, 1, static_cast<size_t>(gridWidth));
        for (size_t idx = 0; idx < total; ++idx) {
            if (unknown[idx] > 0.0f && !enclosed[idx]) repair(idx, unknown[idx]);
        }
        return count;
    }
}
