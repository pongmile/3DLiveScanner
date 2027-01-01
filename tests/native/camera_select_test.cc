#include <cassert>
#include <cstdio>
#include <vector>

#include "../../common/arcore/camera_select.h"

namespace {

    void TestEmptyAndNoMatchingFacing() {
        std::vector<oc::CameraCandidate> empty;
        assert(oc::SelectBestCameraConfig(empty, false, true) == -1);
        assert(oc::SelectBestCameraConfig(empty, true, false) == -1);

        std::vector<oc::CameraCandidate> backOnly = {
            {0, 1920, 1080, 640, 480, 30, 60, false, false}
        };
        assert(oc::SelectBestCameraConfig(backOnly, true, false) == -1);
    }

    void TestSixtyFpsFlagshipSelection() {
        // Galaxy S26 / Pixel 11 Pro style configs: 60fps should win over 30fps even if 30fps has 4K.
        std::vector<oc::CameraCandidate> candidates = {
            {0, 1920, 1080, 640, 480, 30, 30, false, false},
            {1, 3840, 2160, 1280, 720, 30, 30, false, false},
            {2, 1280, 720, 640, 480, 30, 60, false, false},
            {3, 1920, 1080, 640, 480, 30, 60, false, false}
        };
        assert(oc::SelectBestCameraConfig(candidates, false, false) == 3);
        assert(oc::SelectBestCameraConfig(candidates, false, true) == 3);
    }

    void TestTofPreferenceAndFallback() {
        // Device with ToF sensor (30fps) + non-ToF 60fps config.
        std::vector<oc::CameraCandidate> withTof = {
            {10, 1920, 1080, 640, 480, 30, 60, false, false},
            {20, 1280, 720, 640, 480, 30, 30, true, false},
            {30, 1920, 1080, 640, 480, 30, 30, true, false}
        };
        // preferDepthSensor=true restricts to ToF configs and picks the sharper 1080p ToF config (30).
        assert(oc::SelectBestCameraConfig(withTof, false, true) == 30);
        // preferDepthSensor=false picks the 60fps non-ToF config (10).
        assert(oc::SelectBestCameraConfig(withTof, false, false) == 10);

        // Device WITHOUT ToF sensor: preferDepthSensor=true gracefully falls back to best back camera.
        std::vector<oc::CameraCandidate> withoutTof = {
            {5, 1280, 720, 640, 480, 30, 30, false, false},
            {7, 1920, 1080, 640, 480, 30, 60, false, false}
        };
        assert(oc::SelectBestCameraConfig(withoutTof, false, true) == 7);
    }

    void TestTextureAndCpuResolutionTieBreak() {
        // Equal FPS tier (60fps): prefer sharper GPU texture while keeping moderate CPU image.
        std::vector<oc::CameraCandidate> cpuVariants = {
            {0, 1920, 1080, 3840, 2160, 30, 60, false, false}, // heavy 4K CPU
            {1, 1920, 1080, 1920, 1080, 30, 60, false, false}, // 1080p CPU
            {2, 1920, 1080, 640, 480, 30, 60, false, false},   // sweet-spot 480p CPU
            {3, 1920, 1080, 320, 240, 30, 60, false, false}    // tiny CPU
        };
        assert(oc::SelectBestCameraConfig(cpuVariants, false, false) == 2);

        // 1080p GPU + moderate CPU beats 4K GPU + battery-burning 4K CPU.
        std::vector<oc::CameraCandidate> gpuVs4kCpu = {
            {0, 3840, 2160, 3840, 2160, 30, 60, false, false},
            {1, 1920, 1080, 640, 480, 30, 60, false, false}
        };
        assert(oc::SelectBestCameraConfig(gpuVs4kCpu, false, false) == 1);

        // 4K GPU + sweet-spot 720p CPU beats 1080p GPU + 720p CPU.
        std::vector<oc::CameraCandidate> uhdGpuSweetCpu = {
            {0, 1920, 1080, 1280, 720, 30, 60, false, false},
            {1, 3840, 2160, 1280, 720, 30, 60, false, false}
        };
        assert(oc::SelectBestCameraConfig(uhdGpuSweetCpu, false, false) == 1);

        // 1080p GPU beats 720p GPU at equal 60fps.
        std::vector<oc::CameraCandidate> texTie = {
            {0, 1280, 720, 640, 480, 30, 60, false, false},
            {1, 1920, 1080, 1280, 720, 30, 60, false, false}
        };
        assert(oc::SelectBestCameraConfig(texTie, false, false) == 1);
    }

    void TestFrontCameraSelection() {
        std::vector<oc::CameraCandidate> mixed = {
            {0, 1920, 1080, 640, 480, 30, 60, true, false},  // back ToF 60fps
            {1, 1280, 720, 640, 480, 30, 30, false, true},   // front 720p 30fps
            {2, 1920, 1080, 640, 480, 30, 30, false, true},  // front 1080p 30fps
            {3, 1280, 720, 640, 480, 30, 60, false, true}    // front 720p 60fps
        };
        // Even with preferDepthSensor=true, front mode selects only front cameras and picks 60fps.
        assert(oc::SelectBestCameraConfig(mixed, true, true) == 3);
    }

    void TestLowLightExposurePreference() {
        std::vector<oc::CameraCandidate> candidates = {
            {0, 1920, 1080, 640, 480, 30, 60, false, false},
            {1, 1920, 1080, 640, 480, 15, 30, false, false},
            {2, 3840, 2160, 1280, 720, 30, 30, false, false}
        };
        // Normal mode picks 60fps (0).
        assert(oc::SelectBestCameraConfig(candidates, false, false, false) == 0);
        // Low-light mode prefers 30fps longer exposure with sharpest texture (2).
        assert(oc::SelectBestCameraConfig(candidates, false, false, true) == 2);
    }

}

int main() {
    TestEmptyAndNoMatchingFacing();
    TestSixtyFpsFlagshipSelection();
    TestTofPreferenceAndFallback();
    TestTextureAndCpuResolutionTieBreak();
    TestFrontCameraSelection();
    TestLowLightExposurePreference();
    std::printf("camera_select_test: ALL PASSED\n");
    return 0;
}
