#pragma once

#include <arcore_c_api.h>

namespace oc {
    inline ArStatus ConfigureDepth(ArSession* session, ArConfig* config,
                                   bool preferRaw, ArDepthMode& selected) {
        selected = AR_DEPTH_MODE_DISABLED;
        const ArDepthMode modes[] = {
            preferRaw ? AR_DEPTH_MODE_RAW_DEPTH_ONLY : AR_DEPTH_MODE_AUTOMATIC,
            preferRaw ? AR_DEPTH_MODE_AUTOMATIC : AR_DEPTH_MODE_RAW_DEPTH_ONLY,
            AR_DEPTH_MODE_DISABLED
        };
        for (ArDepthMode mode : modes) {
            if (mode != AR_DEPTH_MODE_DISABLED) {
                int32_t supported = 0;
                ArSession_isDepthModeSupported(session, mode, &supported);
                if (!supported) continue;
            }
            ArConfig_setDepthMode(session, config, mode);
            const ArStatus status = ArSession_configure(session, config);
            if (status == AR_SUCCESS) selected = mode;
            if (status != AR_ERROR_UNSUPPORTED_CONFIGURATION) return status;
        }
        return AR_ERROR_UNSUPPORTED_CONFIGURATION;
    }
}
