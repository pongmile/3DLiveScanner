#pragma once

namespace oc {

    // The camera is taken away for a moment when a foldable moves the app to its other display,
    // and also when another app briefly claims it. The session works again after a resume, so
    // a scan in progress must not be given up on the first error.
    class SessionRecovery {
    public:
        enum Action { RUNNING, RETRY, FAILED };

        // Decides what to do with the latest session status (AR_SUCCESS is 0).
        Action OnStatus(int status, double now) {
            if (status == 0) {
                Reset();
                return RUNNING;
            }
            if (!failing_) {
                failing_ = true;
                since_ = retry_at_ = now;
            }
            if (IsPermanent(status) || now - since_ >= kGiveUpAfter) return FAILED;
            // The status stays the same until the next attempt, which must not be put off by it.
            if (now >= retry_at_) retry_at_ = now + kRetryDelay;
            return RETRY;
        }

        bool CanResume(double now) const { return !failing_ || now >= retry_at_; }

        void Reset() { failing_ = false; }

    private:
        static bool IsPermanent(int status) {
            return status == -8 ||   // AR_ERROR_UNSUPPORTED_CONFIGURATION
                   status == -9 ||   // AR_ERROR_CAMERA_PERMISSION_NOT_GRANTED
                   status <= -100;   // AR_UNAVAILABLE_*
        }

        static constexpr double kGiveUpAfter = 10.0;
        static constexpr double kRetryDelay = 0.4;

        bool failing_ = false;
        double since_ = 0;
        double retry_at_ = 0;
    };
}
