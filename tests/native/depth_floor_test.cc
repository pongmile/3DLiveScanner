#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "../../common/arcore/depth_filter.h"

// Synthetic room: the camera is 1.5 m above the floor (y = 0) and looks 45 degrees down.
namespace {

    using namespace oc;

    const int W = 160;
    const int H = 120;

    Vec3 Add(const Vec3& a, const Vec3& b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
    Vec3 Mul(const Vec3& a, float s) { return {a.x * s, a.y * s, a.z * s}; }

    DepthRayBasis Camera() {
        const float s = std::sqrt(0.5f);
        const Vec3 forward = {0, -s, -s};
        const Vec3 right = {1, 0, 0};
        const Vec3 down = {0, -s, s};
        DepthRayBasis basis;
        basis.cam = {0, 1.5f, 0};
        basis.origin = Add(forward, Add(Mul(right, -0.6f), Mul(down, -0.45f)));
        basis.dx = Mul(right, 1.2f / W);
        basis.dy = Mul(down, 0.9f / H);
        return basis;
    }

    Vec3 Ray(const DepthRayBasis& b, int x, int y) {
        return Add(b.origin, Add(Mul(b.dx, x + 0.5f), Mul(b.dy, y + 0.5f)));
    }

    // Axial depth of a horizontal plane at the given height.
    float PlaneDepth(const DepthRayBasis& b, int x, int y, float height) {
        return (b.cam.y - height) / -Ray(b, x, y).y;
    }

    SupportPlane Floor(float height = 0, float half = 10, bool reversed = false) {
        SupportPlane plane;
        plane.center = {0, height, 0};
        plane.axisX = {1, 0, 0};
        plane.normal = {0, 1, 0};
        plane.axisZ = {0, 0, 1};
        plane.polygon = {{-half, -half}, {half, -half}, {half, half}, {-half, half}};
        if (reversed) std::swap(plane.polygon[1], plane.polygon[3]);
        return plane;
    }

    struct Frame {
        std::vector<uint16_t> raw, smooth;
        std::vector<uint8_t> confidence;

        Frame() : raw(W * H, 0), smooth(W * H, 0), confidence(W * H, 0) {}

        void Set(int x, int y, float rawDepth, int conf, float smoothDepth) {
            const size_t i = static_cast<size_t>(y * W + x);
            raw[i] = static_cast<uint16_t>(std::lround(rawDepth * 1000));
            smooth[i] = static_cast<uint16_t>(std::lround(smoothDepth * 1000));
            confidence[i] = static_cast<uint8_t>(conf);
        }

        std::vector<Vec4> Extract(const SupportPlane* floor) const {
            const DepthPlane r{reinterpret_cast<const uint8_t*>(raw.data()), W * H * 2, W, H, W * 2, 2};
            const DepthPlane s{reinterpret_cast<const uint8_t*>(smooth.data()), W * H * 2, W, H, W * 2, 2};
            const DepthPlane c{confidence.data(), W * H, W, H, W, 1};
            std::vector<Vec4> out;
            ExtractDepthPoints(r, c, &s, Camera(), DepthFilterParams{0.02f, 0.0f, 128}, out, floor);
            return out;
        }
    };

    struct Heights {
        int floor = 0, above = 0, below = 0;
    };

    Heights Count(const std::vector<Vec4>& points) {
        Heights h;
        for (const Vec4& p : points) {
            if (p.y < -0.05f) ++h.below;
            else if (p.y > 0.05f) ++h.above;
            else ++h.floor;
        }
        return h;
    }

    template <typename T> Frame Make(T sample) {
        const DepthRayBasis basis = Camera();
        Frame frame;
        for (int y = 0; y < H; ++y) {
            for (int x = 0; x < W; ++x) sample(frame, basis, x, y);
        }
        return frame;
    }
}

int main() {
    const SupportPlane floor = Floor();

    // Tiles without any measured depth: nothing was scanned before, now the floor is complete.
    const Frame empty = Make([](Frame&, const DepthRayBasis&, int, int) {});
    assert(empty.Extract(nullptr).empty());
    const Heights filled = Count(empty.Extract(&floor));
    assert(filled.floor > W * H * 9 / 10 && filled.above == 0 && filled.below == 0);
    std::vector<Vec4> points = empty.Extract(&floor);
    for (const Vec4& p : points) assert(std::fabs(p.y) < 0.002f);

    // The orientation of the polygon does not matter.
    const SupportPlane reversed = Floor(0, 10, true);
    assert(empty.Extract(&reversed).size() == points.size());

    // A mirrored ceiling 2.6 m under the floor, neither side is confident about it.
    const Frame mirror = Make([](Frame& f, const DepthRayBasis& b, int x, int y) {
        const float d = PlaneDepth(b, x, y, -2.6f);
        f.Set(x, y, d, 180, d);
    });
    assert(Count(mirror.Extract(nullptr)).below > W * H / 2);
    const Heights repaired = Count(mirror.Extract(&floor));
    assert(repaired.floor > W * H * 9 / 10 && repaired.below == 0);

    // A confident surface under the floor can be a stairwell: not covered, not scanned as noise.
    const Frame stairwell = Make([](Frame& f, const DepthRayBasis& b, int x, int y) {
        const bool hole = x >= 40 && x < 80 && y >= 40 && y < 80;
        const float d = PlaneDepth(b, x, y, hole ? -2.6f : 0.0f);
        f.Set(x, y, d, 255, d);
    });
    const Heights hole = Count(stairwell.Extract(&floor));
    assert(hole.below == 0 && hole.floor <= W * H - 38 * 38);

    // A box standing on a glossy floor keeps its shape.
    const Frame box = Make([](Frame& f, const DepthRayBasis& b, int x, int y) {
        if (x >= 60 && x < 100 && y >= 50 && y < 90) {
            const float d = PlaneDepth(b, x, y, 0.4f);
            f.Set(x, y, d, 255, d);
        }
    });
    const Heights before = Count(box.Extract(nullptr));
    const Heights after = Count(box.Extract(&floor));
    assert(before.above > 1000 && after.above == before.above);
    assert(before.floor == 0 && after.floor > W * H / 2);

    // A black object enclosed by measured edges is not replaced with the floor.
    const Frame ring = Make([](Frame& f, const DepthRayBasis& b, int x, int y) {
        const bool outer = x >= 50 && x < 110 && y >= 40 && y < 100;
        const bool inner = x >= 60 && x < 100 && y >= 50 && y < 90;
        if (outer && !inner) {
            const float d = PlaneDepth(b, x, y, 0.4f);
            f.Set(x, y, d, 255, d);
        }
    });
    const DepthRayBasis basis = Camera();
    for (const Vec4& p : ring.Extract(&floor)) {
        if (std::fabs(p.y) > 0.05f) continue;
        for (int y = 52; y < 88; y += 4) {
            for (int x = 62; x < 98; x += 4) {
                const Vec3 q = Add(basis.cam, Mul(Ray(basis, x, y), PlaneDepth(basis, x, y, 0)));
                assert(std::fabs(q.x - p.x) + std::fabs(q.z - p.z) > 0.004f);
            }
        }
    }

    // Good depth of an ordinary floor and of objects is not modified at all.
    const Frame matte = Make([](Frame& f, const DepthRayBasis& b, int x, int y) {
        const float d = PlaneDepth(b, x, y, x > 80 ? 0.3f : 0.0f);
        f.Set(x, y, d, 255, d);
    });
    const std::vector<Vec4> plain = matte.Extract(nullptr);
    const std::vector<Vec4> assisted = matte.Extract(&floor);
    assert(plain.size() == assisted.size());
    for (size_t i = 0; i < plain.size(); ++i) {
        assert(plain[i].x == assisted[i].x && plain[i].y == assisted[i].y && plain[i].z == assisted[i].z);
    }

    // Unmeasured space outside of the known floor stays unknown.
    const SupportPlane small = Floor(0, 0.2f);
    assert(empty.Extract(&small).size() < points.size() / 4);

    // The real floor wins over its mirrored ceiling, a floor above the camera is never used.
    const std::vector<SupportPlane> planes = {Floor(-2.6f), Floor(0), Floor(2.5f)};
    assert(SelectSupportPlane(planes, basis, W, H) == 1);
    assert(SelectSupportPlane({Floor(2.5f)}, basis, W, H) == -1);
    assert(SelectSupportPlane({}, basis, W, H) == -1);

    std::printf("depth_floor_test: OK (%d of %d samples of a floor without depth recovered)\n",
                filled.floor, W * H);
    return 0;
}
