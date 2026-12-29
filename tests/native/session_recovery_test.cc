#include <cassert>
#include <cstdio>

#include "../../common/arcore/session_recovery.h"

using oc::SessionRecovery;

int main() {
    const int cameraNotAvailable = -13;

    // The first error is retried, but not on every frame.
    SessionRecovery recovery;
    assert(recovery.CanResume(0.0));
    assert(recovery.OnStatus(0, 0.0) == SessionRecovery::RUNNING);
    assert(recovery.OnStatus(cameraNotAvailable, 1.0) == SessionRecovery::RETRY);
    assert(!recovery.CanResume(1.1));

    // Frames between the attempts keep reporting the old status and must not delay the next one.
    int attempts = 0;
    int failedAt = 0;
    for (int frame = 0; frame < 60 * 20 && !failedAt; ++frame) {
        const double now = 1.0 + frame / 60.0;
        if (recovery.CanResume(now)) ++attempts;
        if (recovery.OnStatus(cameraNotAvailable, now) == SessionRecovery::FAILED) failedAt = frame;
    }
    assert(attempts >= 20 && attempts <= 30);
    assert(failedAt >= 60 * 10 - 1 && failedAt <= 60 * 10 + 1);

    // One working frame starts over.
    assert(recovery.OnStatus(0, 30.0) == SessionRecovery::RUNNING);
    assert(recovery.CanResume(30.0));
    assert(recovery.OnStatus(cameraNotAvailable, 31.0) == SessionRecovery::RETRY);

    // So does returning to the application.
    recovery.Reset();
    assert(recovery.CanResume(50.0));
    assert(recovery.OnStatus(cameraNotAvailable, 50.0) == SessionRecovery::RETRY);

    // There is nothing to wait for without the permission or without ARCore.
    assert(SessionRecovery().OnStatus(-9, 0.0) == SessionRecovery::FAILED);
    assert(SessionRecovery().OnStatus(-100, 0.0) == SessionRecovery::FAILED);

    std::puts("session_recovery_test: OK");
    return 0;
}
