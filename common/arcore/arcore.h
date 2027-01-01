#ifndef ARCORE_ARCORE_H
#define ARCORE_ARCORE_H

#include <atomic>
#include <map>
#include <mutex>
#include <vector>
#include <jni.h>
#include <arcore/camera.h>
#include <arcore/depth_filter.h>
#include <arcore/depth_floor.h>
#include <arcore/depth_temporal.h>
#include <arcore/depth_types.h>
#include <arcore/pose_refine.h>
#include <arcore/tracking_guard.h>
#include <data/image.h>
#include <data/mesh.h>
#include <gl/renderer.h>

namespace oc {

    class ARCore {
    public:
        ARCore(void *env, void *context, bool faceMode, bool depthCamera = false,
               bool floorAssist = false, bool lowLightCamera = false);

        ~ARCore();

        ArStatus Status() const { return status_; }

        bool HasDepth() const { return depth_mode_ != AR_DEPTH_MODE_DISABLED; }

        int GetDepthModeCode() const { return depth_mode_code_.load(std::memory_order_relaxed); }

        int GetLastPointCount() const { return last_point_count_.load(std::memory_order_relaxed); }

        void Clear(bool detach);

        void OnPause();

        bool OnResume();

        void OnContextLost();

        void OnDisplayGeometryChanged(int display_rotation, int width, int height);

        void Configure(void* session, void* frame);

        float CountFrameError();

        bool Process(bool update = true);

        std::vector<glm::vec3> GetActiveAnchors();

        std::vector<float> GetDistortion();

        glm::vec3 HitTest(int x, int y);

        Mesh GetFace(glm::mat4 matrix) { UpdateFace(matrix); return face_mesh; };

        std::vector<glm::vec4> GetPointCloud() { UpdateFeaturePoints(); return points; }

        glm::mat4 GetProjection() { return projection_mat; }

        glm::mat4 GetView() { return view_mat; }

        // Pose of the physical camera, it does not change when the display rotates or folds.
        glm::mat4 GetSensorView() { return sensor_view_mat; }

        // A dataset has a single camera calibration. While it holds any frame, the images have to
        // be captured the same way no matter how the display is rotated or folded meanwhile.
        void LockCapture(bool locked) { capture_locked_ = locked; }

        glm::mat4 GetCaptureProjection() { return capture_projection_; }

        glm::mat4 GetCaptureView() { return capture_view_; }

        void RenderCapture(int w, int h);

        // Nearly no depth was measured in the last frame.
        bool IsDepthMissing() const { return depth_missing_; }

        bool HasCoordinateSystem() { return has_coordinate_system_; }

        void RemoveFaceDetails() { face_not_all = true; }

        void RenderCamera(ARCoreCamera::Effect effect = ARCoreCamera::GRAYSCALE, int scale = 1);

        void SetNVScheme(ARCoreCamera::NightVisionScheme s) { camera.SetNVScheme(s); }

        void SetOffset(float value) { offset = value; }

        void SetResolution(float res) { resolution = res; }

        void SetGuideImage(Image* img) { guide_image_ = img; }

        void ConfigureEnhancement(bool guided, bool temporal, bool ai,
                                  int bilateralRadius, int maxDepthWidth, float maxDepthMeters);

        void SubmitAiDepth(const float* data, int width, int height,
                           bool isInverseDepth, int backendCode, float inferenceMs);

        DepthAccuracyStats GetLastAccuracyStats() const;

        float GetLastAccuracyMm() const {
            return last_accuracy_mm_.load(std::memory_order_relaxed);
        }

        int GetLightCondition() const {
            return light_condition_.load(std::memory_order_relaxed);
        }

        float GetAiGamma() const {
            return ai_gamma_.load(std::memory_order_relaxed);
        }

        int GetTrackingQuality() const {
            return tracking_quality_.load(std::memory_order_relaxed);
        }

        int GetTrackingState() const {
            return tracking_state_.load(std::memory_order_relaxed);
        }

        float GetDriftMm() const {
            return drift_mm_.load(std::memory_order_relaxed);
        }

        void SetPoseRefinement(bool on) {
            pose_refine_enabled_.store(on, std::memory_order_relaxed);
        }

        bool ConsumeCatastrophicJump() {
            return stability_guard_.ConsumeCatastrophicJump();
        }

        Image* GetDepthMap(bool confidence, bool increasing, int s = 1);

    private:
        glm::mat4 GetMatrix(ArPose* ar_pose);

        glm::mat4 GetZeroTransform();

        std::vector<SupportPlane> GetSupportPlanes();

        void ReleaseSession();

        bool UpdateAnchor();

        void UpdateCapture(const glm::mat4& displayView, const glm::mat4& sensorView);

        void UpdateFace(glm::mat4 matrix);

        void UpdateFeaturePoints();

        std::map<id3d, ArAnchor*> ar_anchor_list;
        ArSession *ar_session_ = nullptr;
        ArFrame *ar_frame_ = nullptr;
        std::pair<id3d, ArAnchor*> ar_zero_;
        Mesh face_mesh;

        ARCoreCamera camera;

        glm::mat4 view_mat{1.0f};
        glm::mat4 projection_mat{1.0f};
        glm::mat4 sensor_view_mat{1.0f};

        glm::ivec3 display_geometry_{0};
        glm::ivec3 capture_geometry_{0};
        glm::mat4 capture_projection_{1.0f};
        glm::mat4 capture_view_{1.0f};
        glm::mat4 sensor_to_capture_{1.0f};
        bool capture_locked_ = false;

        bool depth_missing_ = false;
        bool face_mode_;
        bool floor_assist_;
        bool has_coordinate_system_ = false;
        bool has_depth_sensor = false;
        std::vector<glm::vec4> points;
        float offset = 0;
        float resolution = 0;
        bool face_not_all = false;
        bool texture_initialized_ = false;
        bool owns_session_ = false;
        bool resumed_ = false;
        bool frame_ready_ = false;
        ArStatus status_ = AR_SUCCESS;
        ArDepthMode depth_mode_ = AR_DEPTH_MODE_DISABLED;
        std::atomic<int> depth_mode_code_{0};
        std::atomic<int> last_point_count_{0};
        std::atomic<float> last_accuracy_mm_{-1.0f};
        std::atomic<int> light_condition_{0};
        std::atomic<float> ai_gamma_{1.0f};
        std::atomic<int> tracking_quality_{0};
        std::atomic<int> tracking_state_{3};
        std::atomic<float> drift_mm_{0.0f};
        std::atomic<bool> pose_refine_enabled_{true};
        float ambient_intensity_ = -1.0f;
        int viewportWidth = 0;
        int viewportHeight = 0;
        int64_t lastDepthTimestamp = -1;

        Image* guide_image_ = nullptr;
        AnchorDriftCorrector drift_corrector_;
        PoseStabilityGuard stability_guard_;
        PoseRefiner pose_refiner_;
        TemporalDepthFuser temporal_fuser_;
        mutable std::mutex enhance_mutex_;
        DepthEnhanceOptions enhance_opts_;
        DepthAccuracyStats last_stats_;

        mutable std::mutex ai_mutex_;
        std::vector<float> ai_data_;
        int ai_width_ = 0;
        int ai_height_ = 0;
        bool ai_inverse_ = true;
        int ai_backend_ = 0;
        float ai_inference_ms_ = 0.0f;
        double ai_timestamp_sec_ = -10.0;
    };
}

#endif
