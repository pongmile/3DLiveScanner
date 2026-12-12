#include <cassert>
#include <climits>
#include "../../common/arcore/depth_plane.h"

int main() {
    const uint8_t raw[] = {0, 0, 9, 0xff, 0xff, 9, 9, 9, 9, 0x34, 0x12, 9, 1, 2};
    const uint8_t confidence[] = {0, 9, 255, 9, 9, 64, 9, 128};
    oc::DepthPlane depth{raw, sizeof raw, 2, 2, 9, 3};
    oc::DepthPlane scores{confidence, sizeof confidence, 2, 2, 5, 2};
    assert(depth.Valid(2) && scores.Valid(1) && depth.Matches(scores));
    assert(depth.Millimeters(0, 0) == 0 && depth.Millimeters(1, 0) == 65535);
    assert(depth.Millimeters(0, 1) == 0x1234 && depth.Millimeters(1, 1) == 513);
    assert(scores.Confidence(1, 0) == 255 && scores.Confidence(1, 1) == 128);
    scores.height = 1;
    assert(!scores.Matches(depth));
    depth.length--;
    assert(!depth.Valid(2));
    depth.rowStride = 4;
    assert(!depth.Valid(2));
    depth.pixelStride = 1;
    assert(!depth.Valid(2));
    depth.height = depth.width = depth.pixelStride = depth.rowStride = INT_MAX;
    assert(!depth.Valid(2));
    scores.data = nullptr;
    assert(!scores.Valid(1));
}
