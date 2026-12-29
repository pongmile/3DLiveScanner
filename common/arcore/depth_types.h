#pragma once

namespace oc {

    struct Vec2 {
        float x;
        float y;
    };

    struct Vec3 {
        float x;
        float y;
        float z;
    };

    struct Vec4 {
        float x;
        float y;
        float z;
        float w;
    };

    // World space ray of the depth pixel (x, y): origin + dx * (x + 0.5) + dy * (y + 0.5).
    // Rays have a unit length along the camera axis, multiply them by the axial depth.
    struct DepthRayBasis {
        Vec3 cam;
        Vec3 origin;
        Vec3 dx;
        Vec3 dy;
    };
}
