#ifndef ARCORE_SERVICE_H
#define ARCORE_SERVICE_H

#include <map>
#include <queue>
#include <jni.h>
#include <arcore/arcore.h>
#include <arcore/arengine.h>

namespace oc {

    class ARCoreService {
    public:
        enum Mode {
            GOOGLE_SFM,
            GOOGLE_TOF,
            GOOGLE_FACE,
            HUAWEI_SFM,
            HUAWEI_TOF,
            HUAWEI_FACE
        };

        ARCoreService(void *env, void *context, Mode mode = GOOGLE_SFM, bool flashlight = false,
                      bool floorAssist = false, bool lowLightCamera = false);

        ~ARCoreService();

        ArStatus Status() const { return google ? google->Status() : AR_SUCCESS; }

        bool UsesSparsePoints() const {
            return google ? (mode_ != GOOGLE_FACE && !google->HasDepth()) : mode_ == HUAWEI_SFM;
        }

        int GetDepthModeCode() const;

        int GetLastPointCount() const;

        void Clear(bool detach = true);

        void OnPause();

        bool OnResume();

        void OnContextLost();

        void OnDisplayGeometryChanged(int display_rotation, int width, int height, bool fullhd = false);

        void Configure(void* session, void* frame);

        float CountFrameError();

        bool Process(bool update = true);

        std::vector<glm::vec3> GetActiveAnchors();

        std::vector<float> GetDistortion();
        
        Mesh GetFace();

        Image* GetDepthmap();

        Image* GetImage(ARCoreCamera::Effect effect = ARCoreCamera::NONE);

        // The camera frame for the dataset, see ARCore::LockCapture. Returns null on a failure.
        Image* GetCaptureImage();

        std::vector<glm::mat4> GetCapturePose();

        glm::mat4 GetCaptureProjection();

        glm::mat4 GetCaptureView();

        void LockCapture(bool locked) { if (google) google->LockCapture(locked); }

        bool IsDepthMissing() const { return google && google->IsDepthMissing(); }

        Mode GetMode();

        bool HasCoordinateSystem();

        std::vector<glm::mat4> GetPose();

        static std::vector<glm::mat4> GetPose(glm::mat4 projection, glm::mat4 view);

        std::vector<glm::vec4> GetPointCloud(float maxDiff = float(INT_MAX));

        float GetPoseDiff() { return last_diff; }

        glm::mat4 GetProjection();

        glm::mat4 GetView();

        glm::vec3 HitTest(int x, int y);

        bool IsFaceMode();

        void RemoveFaceDetails();

        void RenderCamera(int effect = ARCoreCamera::GRAYSCALE, int scale = 1);

        void SetNVScheme(ARCoreCamera::NightVisionScheme s);

        void SetOffset(float offset);

        void SetResolution(float res);

        void SetGuideImage(Image* img) { if (google) google->SetGuideImage(img); }

        void ConfigureEnhancement(bool guided, bool temporal, bool ai,
                                  int bilateralRadius, int maxDepthWidth, float maxDepthMeters);

        void SubmitAiDepth(const float* data, int width, int height,
                           bool isInverseDepth, int backendCode, float inferenceMs);

        float GetLastAccuracyMm() const;

        int GetLightCondition() const;

        float GetAiGamma() const;

        int GetTrackingQuality() const;

        int GetTrackingState() const;

        float GetDriftMm() const;

        void SetPoseRefinement(bool on);

        bool ConsumeCatastrophicJump();

    private:
        ARCore* google;
        AREngine* huawei;

        GLRenderer *renderer = nullptr;

        Mode mode_;

        float last_diff = -1;
        glm::vec3 image_position = glm::vec3(0);
        glm::quat image_rotation = glm::quat(0, 0, 0, 1);
    };
}

#endif
