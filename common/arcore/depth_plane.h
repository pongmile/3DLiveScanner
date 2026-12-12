#pragma once

#include <cstdint>

namespace oc {
    // A validated, non-owning view. The ArImage must outlive this view.
    struct DepthPlane {
        const uint8_t* data;
        int32_t length;
        int32_t width;
        int32_t height;
        int32_t rowStride;
        int32_t pixelStride;

        bool Valid(int bytes) const {
            if (!data || width <= 0 || height <= 0 || bytes <= 0 || pixelStride < bytes)
                return false;
            const int64_t rowBytes = int64_t(width - 1) * pixelStride + bytes;
            return rowStride >= rowBytes && int64_t(height - 1) * rowStride + rowBytes <= length;
        }

        bool Matches(const DepthPlane& other) const {
            return width == other.width && height == other.height;
        }

        uint8_t Confidence(int x, int y) const {
            return data[y * rowStride + x * pixelStride];
        }

        uint16_t Millimeters(int x, int y) const {
            const auto* p = data + y * rowStride + x * pixelStride;
            return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
        }
    };
}
