#include <cassert>
#include "../../common/arcore/depth_mode.h"

static bool automatic, raw;
static ArStatus automaticStatus = AR_SUCCESS;
static ArDepthMode configured;
static int attempts;

void ArSession_isDepthModeSupported(const ArSession*, ArDepthMode mode, int32_t* supported) {
    *supported = mode == AR_DEPTH_MODE_AUTOMATIC ? automatic : raw;
}

void ArConfig_setDepthMode(const ArSession*, ArConfig*, ArDepthMode mode) {
    configured = mode;
}

ArStatus ArSession_configure(ArSession*, const ArConfig*) {
    ++attempts;
    return configured == AR_DEPTH_MODE_AUTOMATIC ? automaticStatus : AR_SUCCESS;
}

int main() {
    ArDepthMode selected;
    auto check = [&](bool preferRaw, ArDepthMode expected, int calls, ArStatus result) {
        attempts = 0;
        assert(oc::ConfigureDepth(nullptr, nullptr, preferRaw, selected) == result);
        assert(selected == expected && attempts == calls);
    };
    check(false, AR_DEPTH_MODE_DISABLED, 1, AR_SUCCESS);
    raw = true;
    check(false, AR_DEPTH_MODE_RAW_DEPTH_ONLY, 1, AR_SUCCESS);
    automatic = true;
    check(false, AR_DEPTH_MODE_AUTOMATIC, 1, AR_SUCCESS);
    check(true, AR_DEPTH_MODE_RAW_DEPTH_ONLY, 1, AR_SUCCESS);
    automaticStatus = AR_ERROR_UNSUPPORTED_CONFIGURATION;
    check(false, AR_DEPTH_MODE_RAW_DEPTH_ONLY, 2, AR_SUCCESS);
    raw = false;
    check(true, AR_DEPTH_MODE_DISABLED, 2, AR_SUCCESS);
    automaticStatus = AR_ERROR_FATAL;
    check(false, AR_DEPTH_MODE_DISABLED, 1, AR_ERROR_FATAL);
}
