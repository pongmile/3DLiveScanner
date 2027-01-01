#include <arcore/arcore.h>
#include <arcore/camera_select.h>
#include <arcore/depth_filter.h>
#include <arcore/depth_plane.h>
#include <arcore/depth_mode.h>
#include <chrono>
#include <memory>
#include "service.h"

namespace oc {
    namespace {
        double SteadySeconds() {
            return std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }

        int ComputeDepthModeCode(ArDepthMode mode, bool hasDepthSensor) {
            if (mode == AR_DEPTH_MODE_DISABLED) return 0;
            if (hasDepthSensor) return 3;
            if (mode == AR_DEPTH_MODE_AUTOMATIC) return 2;
            if (mode == AR_DEPTH_MODE_RAW_DEPTH_ONLY) return 1;
            return 0;
        }

        ArStatus SelectCamera(ArSession* session, bool front, bool preferDepthSensor,
                              bool preferLowLightExposure, bool& outHasDepthSensor) {
            outHasDepthSensor = false;
            ArCameraConfigFilter* filter = nullptr;
            ArCameraConfigList* list = nullptr;
            ArCameraConfigFilter_create(session, &filter);
            ArCameraConfigList_create(session, &list);
            ArCameraConfigFilter_setFacingDirection(session, filter, front ?
                AR_CAMERA_CONFIG_FACING_DIRECTION_FRONT : AR_CAMERA_CONFIG_FACING_DIRECTION_BACK);
            ArCameraConfigFilter_setTargetFps(session, filter,
                AR_CAMERA_CONFIG_TARGET_FPS_30 | AR_CAMERA_CONFIG_TARGET_FPS_60);
            ArCameraConfigFilter_setDepthSensorUsage(session, filter,
                AR_CAMERA_CONFIG_DEPTH_SENSOR_USAGE_REQUIRE_AND_USE |
                AR_CAMERA_CONFIG_DEPTH_SENSOR_USAGE_DO_NOT_USE);
            ArSession_getSupportedCameraConfigsWithFilter(session, filter, list);

            int32_t count = 0;
            ArCameraConfigList_getSize(session, list, &count);
            ArStatus result = AR_ERROR_UNSUPPORTED_CONFIGURATION;
            if (count > 0) {
                ArCameraConfig* camera = nullptr;
                ArCameraConfig_create(session, &camera);
                std::vector<CameraCandidate> candidates;
                candidates.reserve(static_cast<size_t>(count));
                for (int32_t i = 0; i < count; ++i) {
                    ArCameraConfigList_getItem(session, list, i, camera);
                    int32_t tw = 0, th = 0, iw = 0, ih = 0, minFps = 0, maxFps = 0;
                    uint32_t depthUsage = 0;
                    ArCameraConfigFacingDirection facing = AR_CAMERA_CONFIG_FACING_DIRECTION_BACK;
                    ArCameraConfig_getTextureDimensions(session, camera, &tw, &th);
                    ArCameraConfig_getImageDimensions(session, camera, &iw, &ih);
                    ArCameraConfig_getFpsRange(session, camera, &minFps, &maxFps);
                    ArCameraConfig_getDepthSensorUsage(session, camera, &depthUsage);
                    ArCameraConfig_getFacingDirection(session, camera, &facing);
                    CameraCandidate candidate{
                        i,
                        tw,
                        th,
                        iw,
                        ih,
                        minFps,
                        maxFps,
                        depthUsage == AR_CAMERA_CONFIG_DEPTH_SENSOR_USAGE_REQUIRE_AND_USE,
                        facing == AR_CAMERA_CONFIG_FACING_DIRECTION_FRONT
                    };
                    candidates.push_back(candidate);
                }

                const int bestIdx = SelectBestCameraConfig(candidates, front, preferDepthSensor,
                                                           preferLowLightExposure);
                if (bestIdx >= 0 && bestIdx < count) {
                    ArCameraConfigList_getItem(session, list, bestIdx, camera);
                    result = ArSession_setCameraConfig(session, camera);
                    if (result == AR_SUCCESS) {
                        const CameraCandidate& chosen = candidates[static_cast<size_t>(bestIdx)];
                        outHasDepthSensor = chosen.hasDepthSensor;
                        LOGI("ARCore camera selected idx=%d tex=%dx%d img=%dx%d fps=%d-%d tof=%d front=%d",
                             bestIdx, chosen.texWidth, chosen.texHeight,
                             chosen.imgWidth, chosen.imgHeight,
                             chosen.minFps, chosen.maxFps,
                             chosen.hasDepthSensor ? 1 : 0,
                             chosen.isFront ? 1 : 0);
                    }
                }
                ArCameraConfig_destroy(camera);
            }
            ArCameraConfigList_destroy(list);
            ArCameraConfigFilter_destroy(filter);
            return result;
        }

        using ImageHandle = std::unique_ptr<ArImage, decltype(&ArImage_release)>;

        ImageHandle AcquirePlane(ArSession* session, ArFrame* frame,
                                 decltype(&ArFrame_acquireRawDepthImage16Bits) acquire,
                                 DepthPlane& plane, int bytes = 2) {
            ArImage* image = nullptr;
            if (acquire(session, frame, &image) != AR_SUCCESS || !image)
                return ImageHandle(nullptr, ArImage_release);
            ImageHandle handle(image, ArImage_release);
            ArImage_getWidth(session, image, &plane.width);
            ArImage_getHeight(session, image, &plane.height);
            ArImage_getPlaneRowStride(session, image, 0, &plane.rowStride);
            ArImage_getPlanePixelStride(session, image, 0, &plane.pixelStride);
            ArImage_getPlaneData(session, image, 0, &plane.data, &plane.length);
            if (!plane.Valid(bytes)) handle.reset();
            return handle;
        }
    }

    ARCore::ARCore(void *env, void *context, bool faceMode, bool depthCamera, bool floorAssist,
                   bool lowLightCamera)
        : face_mode_(faceMode), floor_assist_(floorAssist && !faceMode) {
#ifndef ARCORE_BACKPORT
        if (!env || !context) return;
        status_ = ArSession_create(env, context, &ar_session_);
        if (status_ != AR_SUCCESS) return;
        if (!ar_session_) {
            status_ = AR_ERROR_FATAL;
            return;
        }
        owns_session_ = true;

        if (faceMode) {
            bool selectedDepth = false;
            status_ = SelectCamera(ar_session_, true, false, false, selectedDepth);
            if (status_ != AR_SUCCESS) return;
        } else {
            // Prefer ToF when requested; otherwise pick best flagship 60fps / low-light 30fps camera.
            bool selectedDepth = false;
            if (SelectCamera(ar_session_, false, depthCamera, lowLightCamera, selectedDepth) == AR_SUCCESS) {
                has_depth_sensor = selectedDepth;
            }
        }

        ArConfig* config = nullptr;
        ArConfig_create(ar_session_, &config);
        ArConfig_setPlaneFindingMode(ar_session_, config, floor_assist_ ?
            AR_PLANE_FINDING_MODE_HORIZONTAL : AR_PLANE_FINDING_MODE_DISABLED);
        ArConfig_setUpdateMode(ar_session_, config, AR_UPDATE_MODE_BLOCKING);
        ArConfig_setLightEstimationMode(ar_session_, config, AR_LIGHT_ESTIMATION_MODE_AMBIENT_INTENSITY);
        if (faceMode) {
            ArConfig_setFocusMode(ar_session_, config, AR_FOCUS_MODE_FIXED);
            ArConfig_setAugmentedFaceMode(ar_session_, config, AR_AUGMENTED_FACE_MODE_MESH3D);
            status_ = ArSession_configure(ar_session_, config);
        } else {
            ArConfig_setFocusMode(ar_session_, config, AR_FOCUS_MODE_AUTO);
            status_ = ConfigureDepth(ar_session_, config, has_depth_sensor, depth_mode_);
            if (status_ == AR_ERROR_UNSUPPORTED_CONFIGURATION) {
                ArConfig_setFocusMode(ar_session_, config, AR_FOCUS_MODE_FIXED);
                status_ = ConfigureDepth(ar_session_, config, has_depth_sensor, depth_mode_);
            }
            depth_mode_code_.store(ComputeDepthModeCode(depth_mode_, has_depth_sensor),
                                   std::memory_order_relaxed);
            LOGI("ARCore sensor requested=%d selected=%d depth mode=%d code=%d status=%d",
                 depthCamera, has_depth_sensor, depth_mode_, GetDepthModeCode(), status_);
        }
        ArConfig_destroy(config);
        if (status_ == AR_SUCCESS) {
            ArFrame_create(ar_session_, &ar_frame_);
            if (!ar_frame_) status_ = AR_ERROR_FATAL;
        }
#endif
    }

    ARCore::~ARCore() {
        ReleaseSession();
    }

    void ARCore::ReleaseSession() {
        Clear(true);
        if (owns_session_) {
            if (resumed_) ArSession_pause(ar_session_);
            if (ar_frame_) ArFrame_destroy(ar_frame_);
            if (ar_session_) ArSession_destroy(ar_session_);
        }
        owns_session_ = resumed_ = frame_ready_ = texture_initialized_ = false;
        ar_session_ = nullptr;
        ar_frame_ = nullptr;
        has_depth_sensor = false;
        depth_mode_ = AR_DEPTH_MODE_DISABLED;
        depth_mode_code_.store(0, std::memory_order_relaxed);
        last_point_count_.store(0, std::memory_order_relaxed);
    }

    void ARCore::Clear(bool detach) {
        for (auto& anchor : ar_anchor_list) {
            if (detach) ArAnchor_detach(ar_session_, anchor.second);
            ArAnchor_release(anchor.second);
        }
        if (ar_zero_.second) {
            if (detach) ArAnchor_detach(ar_session_, ar_zero_.second);
            ArAnchor_release(ar_zero_.second);
        }
        ar_anchor_list.clear();
        ar_zero_.second = nullptr;
        has_coordinate_system_ = false;
        lastDepthTimestamp = -1;
        depth_missing_ = false;
        drift_corrector_.Reset();
        stability_guard_.Reset();
        pose_refiner_.Reset();
        temporal_fuser_.Reset();
        tracking_quality_.store(0, std::memory_order_relaxed);
        tracking_state_.store(TRACK_LOST, std::memory_order_relaxed);
        drift_mm_.store(0.0f, std::memory_order_relaxed);
        guide_image_ = nullptr;
        {
            std::lock_guard<std::mutex> lock(ai_mutex_);
            ai_data_.clear();
            ai_width_ = 0;
            ai_height_ = 0;
            ai_backend_ = 0;
            ai_timestamp_sec_ = -10.0;
        }
        points.clear();
        last_point_count_.store(0, std::memory_order_relaxed);
        last_accuracy_mm_.store(-1.0f, std::memory_order_relaxed);
    }

    void ARCore::OnPause() {
        if (resumed_) ArSession_pause(ar_session_);
        resumed_ = frame_ready_ = false;
        stability_guard_.Reset();
        pose_refiner_.Reset();
        temporal_fuser_.Reset();
        tracking_quality_.store(0, std::memory_order_relaxed);
        tracking_state_.store(TRACK_LOST, std::memory_order_relaxed);
    }

    bool ARCore::OnResume() {
        if (!ar_frame_) return false;
        if (resumed_) return true;
        status_ = ArSession_resume(ar_session_);
        if (status_ != AR_SUCCESS) {
            LOGE("ArSession_resume failed: %d", status_);
            return false;
        }
        resumed_ = true;
        camera.InitializeGlContent();
        texture_initialized_ = false;
        lastDepthTimestamp = -1;
        return true;
    }

    void ARCore::OnContextLost() {
        camera.ReleaseGlContent();
        texture_initialized_ = frame_ready_ = false;
    }

    void ARCore::OnDisplayGeometryChanged(int display_rotation, int width, int height) {
        if (!ar_session_ || width <= 0 || height <= 0) return;
        viewportWidth = width;
        viewportHeight = height;
        display_geometry_ = glm::ivec3(display_rotation, width, height);
        ArSession_setDisplayGeometry(ar_session_, display_rotation, width, height);
    }

    void ARCore::Configure(void *session, void *frame) {
        if (session != ar_session_) ReleaseSession();
        ar_session_ = static_cast<ArSession *>(session);
        ar_frame_ = static_cast<ArFrame *>(frame);
        if (!ar_session_ || !ar_frame_) {
            depth_mode_ = AR_DEPTH_MODE_DISABLED;
            has_depth_sensor = false;
            depth_mode_code_.store(0, std::memory_order_relaxed);
            return;
        }
        ArConfig* config = nullptr;
        ArConfig_create(ar_session_, &config);
        ArSession_getConfig(ar_session_, config);
        ArConfig_getDepthMode(ar_session_, config, &depth_mode_);
        ArConfig_destroy(config);

        ArCameraConfig* camConfig = nullptr;
        ArCameraConfig_create(ar_session_, &camConfig);
        ArSession_getCameraConfig(ar_session_, camConfig);
        uint32_t depthUsage = 0;
        ArCameraConfig_getDepthSensorUsage(ar_session_, camConfig, &depthUsage);
        ArCameraConfig_destroy(camConfig);
        has_depth_sensor = (depthUsage == AR_CAMERA_CONFIG_DEPTH_SENSOR_USAGE_REQUIRE_AND_USE);
        depth_mode_code_.store(ComputeDepthModeCode(depth_mode_, has_depth_sensor),
                               std::memory_order_relaxed);
    }

    float ARCore::CountFrameError() {
        int size = 0;
        float error = 10000;
        float data[7] = {0, 0, 0, 1, 0, 0, 0};
        ArPose *ar_pose;
        ArPose_create(ar_session_, data, &ar_pose);
        glm::mat4 matrix = projection_mat * view_mat;

        ArHitResult* hit = 0;
        ArHitResultList* hits = 0;
        ArHitResult_create(ar_session_, &hit);
        ArHitResultList_create(ar_session_, &hits);
        for (glm::vec3& v : GetActiveAnchors()) {
            glm::vec4 point = matrix * glm::vec4(v, 1.0);
            if (point.w <= 0) continue;
            point /= point.w;
            point = 0.5f * point + 0.5f;

            ArFrame_hitTest(ar_session_, ar_frame_, viewportWidth * point.x, viewportHeight * (1.f - point.y), hits);
            ArHitResultList_getSize(ar_session_, hits, &size);
            for (int i = 0; i < size; i++) {
                ArHitResultList_getItem(ar_session_, hits, i, hit);
                ArHitResult_getHitPose(ar_session_, hit, ar_pose);
                ArPose_getPoseRaw(ar_session_, ar_pose, data);
                glm::vec3 position = glm::vec3(data[4], data[5], data[6]);
                float dst = glm::distance(v, position);
                if (dst > 0) {
                    error = glm::min(error, dst);
                }
            }
        }

        ArHitResultList_destroy(hits);
        ArHitResult_destroy(hit);
        ArPose_destroy(ar_pose);
        return error;
    }

    bool ARCore::Process(bool update) {
        frame_ready_ = false;
        if (!ar_frame_ || !ar_session_ || (update && !resumed_)) return false;
        if (update) {
            if (!texture_initialized_) {
                ArSession_setCameraTextureName(ar_session_, camera.GetTextureName());
                texture_initialized_ = true;
            }
            status_ = ArSession_update(ar_session_, ar_frame_);
            if (status_ != AR_SUCCESS) return false;
        }

        frame_ready_ = true;
        ArLightEstimate* light_est = nullptr;
        ArLightEstimate_create(ar_session_, &light_est);
        if (light_est) {
            ArFrame_getLightEstimate(ar_session_, ar_frame_, light_est);
            ArLightEstimateState light_state = AR_LIGHT_ESTIMATE_STATE_NOT_VALID;
            ArLightEstimate_getState(ar_session_, light_est, &light_state);
            if (light_state == AR_LIGHT_ESTIMATE_STATE_VALID) {
                float intensity = -1.0f;
                ArLightEstimate_getPixelIntensity(ar_session_, light_est, &intensity);
                ambient_intensity_ = intensity;
            } else {
                ambient_intensity_ = -1.0f;
            }
            ArLightEstimate_destroy(light_est);
        }

        ArCamera *ar_camera = nullptr;
        ArFrame_acquireCamera(ar_session_, ar_frame_, &ar_camera);
        if (!ar_camera) return false;
        ArTrackingState tracking = AR_TRACKING_STATE_STOPPED;
        ArCamera_getTrackingState(ar_session_, ar_camera, &tracking);
        ArCamera_getViewMatrix(ar_session_, ar_camera, glm::value_ptr(view_mat));
        ArCamera_getProjectionMatrix(ar_session_, ar_camera, 0.001f, 100.f,
                                       glm::value_ptr(projection_mat));
        ArPose* sensor_pose = nullptr;
        ArPose_create(ar_session_, nullptr, &sensor_pose);
        ArCamera_getPose(ar_session_, ar_camera, sensor_pose);
        const glm::mat4 sensor_view = glm::inverse(GetMatrix(sensor_pose));
        ArPose_destroy(sensor_pose);
        ArCamera_release(ar_camera);

        const glm::mat4 display_view = view_mat;
        const glm::mat4 zero = GetZeroTransform();
        view_mat = display_view * zero;
        sensor_view_mat = sensor_view * zero;
        if (face_mode_ || tracking == AR_TRACKING_STATE_TRACKING) {
            UpdateCapture(display_view, sensor_view);
        }

        if (!face_mode_) {
            const glm::mat4 sensorCamToWorld = glm::inverse(sensor_view_mat);
            const Vec3 camPos{sensorCamToWorld[3].x, sensorCamToWorld[3].y, sensorCamToWorld[3].z};
            const Quat camQuat = QuatFromMat4ColMajor(glm::value_ptr(sensorCamToWorld));
            const int anchorCount = static_cast<int>(GetActiveAnchors().size());
            const TrackingStateCode tState = stability_guard_.Update(
                camPos, camQuat, SteadySeconds(), tracking == AR_TRACKING_STATE_TRACKING, anchorCount);
            tracking_state_.store(static_cast<int>(tState), std::memory_order_relaxed);
            tracking_quality_.store(stability_guard_.Quality(), std::memory_order_relaxed);
        } else {
            tracking_state_.store(TRACK_OK, std::memory_order_relaxed);
            tracking_quality_.store(100, std::memory_order_relaxed);
        }

        if (face_mode_) {
            return true;
        } else if (tracking != AR_TRACKING_STATE_TRACKING) {
            return false;
        } else if (ar_anchor_list.empty()) {
            return UpdateAnchor();
        } else {
            return true;
        }
    }

    void ARCore::UpdateCapture(const glm::mat4& displayView, const glm::mat4& sensorView) {
        if (!capture_locked_ || capture_geometry_ == display_geometry_) {
            capture_geometry_ = display_geometry_;
            capture_projection_ = projection_mat;
            capture_view_ = view_mat;
            // The rotation between the camera sensor and the display which the images follow.
            sensor_to_capture_ = displayView * glm::inverse(sensorView);
            camera.SaveCaptureGeometry(ar_session_, ar_frame_);
        } else {
            capture_view_ = sensor_to_capture_ * sensor_view_mat;
        }
    }

    void ARCore::RenderCapture(int w, int h) {
        if (frame_ready_) camera.DrawCapture(w, h);
    }

    void ARCore::RenderCamera(ARCoreCamera::Effect effect, int scale) {
        if (!frame_ready_) return;
        if (effect >= ARCoreCamera::DEPTH) {
            Image* img = 0;
            if (effect == ARCoreCamera::NIGHTVISION)
                img = GetDepthMap(true, false, scale);
            else if (effect == ARCoreCamera::DEPTH_INV)
                img = GetDepthMap(false, false, scale);
            else
                img = GetDepthMap(false, true, scale);
            if (img) {
                GLuint texture = GLSL::Image2GLTexture(img);
                glActiveTexture(GL_TEXTURE0);
                glBindTexture(GL_TEXTURE_2D, texture);
                camera.GetShader()->Bind();
                camera.GetShader()->UniformInt("depth", 0);
                camera.DrawARCore(ar_session_, ar_frame_, effect, viewportWidth, viewportHeight);
                glDeleteTextures(1, &texture);
                delete img;
            } else {
                camera.DrawARCore(ar_session_, ar_frame_, ARCoreCamera::GRAYSCALE, viewportWidth, viewportHeight);
            }
        } else {
            camera.DrawARCore(ar_session_, ar_frame_, effect, viewportWidth, viewportHeight);
        }
    }

    std::vector<glm::vec3> ARCore::GetActiveAnchors() {
        float data[7] = {0, 0, 0, 1, 0, 0, 0};
        ArPose *ar_pose;
        ArPose_create(ar_session_, data, &ar_pose);
        std::vector<glm::vec3> output;

        glm::mat4 zero = glm::inverse(GetZeroTransform());
        for (auto& anchor : ar_anchor_list) {
            ArTrackingState state = AR_TRACKING_STATE_STOPPED;
            ArAnchor_getTrackingState(ar_session_, anchor.second, &state);
            if (state == AR_TRACKING_STATE_TRACKING) {
                ArAnchor_getPose(ar_session_, anchor.second, ar_pose);
                ArPose_getPoseRaw(ar_session_, ar_pose, data);
                glm::vec3 v = glm::vec3(data[4], data[5], data[6]);
                glm::vec4 p = zero * glm::vec4(v, 1.0f);
                v = p / fabs(p.w);
                output.push_back(v);
            }
        }
        ArPose_destroy(ar_pose);
        return output;
    }

    std::vector<float> ARCore::GetDistortion() {
        std::vector<float> output;
        for (int i = 0; i < 3; i++) {
            output.push_back(0);
        }
        return output;
    }

    glm::vec3 ARCore::HitTest(int x, int y) {
        float data[7] = {0, 0, 0, 1, 0, 0, 0};
        ArPose *ar_pose;
        ArPose_create(ar_session_, data, &ar_pose);

        int size = 0;
        ArHitResult* hit = 0;
        ArHitResultList* hits = 0;
        ArHitResult_create(ar_session_, &hit);
        ArHitResultList_create(ar_session_, &hits);
        ArFrame_hitTest(ar_session_, ar_frame_, x, y, hits);
        ArHitResultList_getSize(ar_session_, hits, &size);
        if (size > 0) {
            ArHitResultList_getItem(ar_session_, hits, 0, hit);
            ArHitResult_getHitPose(ar_session_, hit, ar_pose);
            ArPose_getPoseRaw(ar_session_, ar_pose, data);
            ArHitResultList_destroy(hits);
            ArHitResult_destroy(hit);
            ArPose_destroy(ar_pose);
            return glm::vec3(data[4], data[5], data[6]);
        }
        ArHitResultList_destroy(hits);
        ArHitResult_destroy(hit);
        ArPose_destroy(ar_pose);
        return glm::vec3(float(INT_MAX));
    }

    Image* ARCore::GetDepthMap(bool confidence, bool increasing, int s) {
        if (!frame_ready_ || !HasDepth() || s <= 0) return nullptr;
        DepthPlane depth{}, scores{};
        const bool raw = confidence || depth_mode_ == AR_DEPTH_MODE_RAW_DEPTH_ONLY;
        auto image = AcquirePlane(ar_session_, ar_frame_, raw ? ArFrame_acquireRawDepthImage16Bits :
                                  ArFrame_acquireDepthImage16Bits, depth);
        if (!image) return nullptr;
        ImageHandle confidenceImage(nullptr, ArImage_release);
        if (confidence) {
            confidenceImage = AcquirePlane(ar_session_, ar_frame_, ArFrame_acquireRawDepthConfidenceImage, scores, 1);
        }
        const bool hasConfidence = confidenceImage && scores.Matches(depth);
        s *= ComputeDepthStep(depth.width, resolution);
        const int w = depth.width / s;
        const int h = depth.height / s;
        if (!w || !h) return nullptr;
        Image* output = new Image(w, h);
        auto* dst = output->GetData();
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int value = depth.Millimeters(s * x, s * y) * 255 / 1000;
                if (!increasing && value > 0) value = 768 - value;
                for (int c = 0; c < 3; ++c) *dst++ = camera.Convert(value, c);
                *dst++ = hasConfidence ? 128 + scores.Confidence(s * x, s * y) / 2 : 255;
            }
        }
        return output;
    }

    glm::mat4 ARCore::GetMatrix(ArPose* ar_pose) {
        glm::mat4 matrix(1.f);
        ArPose_getMatrix(ar_session_, ar_pose, glm::value_ptr(matrix));
        return matrix;
    }

    glm::mat4 ARCore::GetZeroTransform() {
#ifndef ARCORE_BACKPORT
        if (!ar_session_) return glm::mat4(1);
        std::vector<TrackedAnchorSample> samples;
        ArPose* ar_pose = nullptr;
        ArPose_create(ar_session_, nullptr, &ar_pose);
        if (!ar_pose) return glm::mat4(1);

        auto pushAnchor = [&](const id3d& initId, ArAnchor* anchor, bool isZero) {
            if (!anchor) return;
            ArTrackingState state = AR_TRACKING_STATE_STOPPED;
            ArAnchor_getTrackingState(ar_session_, anchor, &state);
            if (state != AR_TRACKING_STATE_TRACKING) return;
            ArAnchor_getPose(ar_session_, anchor, ar_pose);
            const glm::mat4 liveMat = GetMatrix(ar_pose);
            TrackedAnchorSample s;
            s.initialPose = RigidFromMat4ColMajor(glm::value_ptr(initId.matrix));
            s.livePose = RigidFromMat4ColMajor(glm::value_ptr(liveMat));
            s.isZero = isZero;
            samples.push_back(s);
        };

        if (ar_zero_.second) {
            pushAnchor(ar_zero_.first, ar_zero_.second, true);
        }
        for (const auto& entry : ar_anchor_list) {
            pushAnchor(entry.first, entry.second, false);
        }
        ArPose_destroy(ar_pose);

        const glm::mat4 rawCam = glm::inverse(sensor_view_mat);
        const Vec3 camPos{rawCam[3].x, rawCam[3].y, rawCam[3].z};
        const RigidPose corrected = drift_corrector_.Update(samples, camPos);
        drift_mm_.store(drift_corrector_.LastCorrectionMm(), std::memory_order_relaxed);

        glm::mat4 out(1.0f);
        RigidToMat4ColMajor(corrected, glm::value_ptr(out));
        return out;
#else
        return glm::mat4(1);
#endif
    }

    bool ARCore::UpdateAnchor() {
        if (!ar_anchor_list.empty() && GetActiveAnchors().empty()) {
            return false;
        }

        float data[7] = {0, 0, 0, 1, 0, 0, 0};
        ArPose *ar_pose;
        ArPose_create(ar_session_, data, &ar_pose);

        bool valid = false;
        ArAnchor* ar_anchor_ = 0;
        int size = 0;
        ArHitResult* hit = 0;
        ArHitResultList* hits = 0;
        ArHitResult_create(ar_session_, &hit);
        ArHitResultList_create(ar_session_, &hits);
        // A clean glossy floor might not provide a single point, hold on to its plane then.
        static constexpr float kProbeCoords[5][2] = {
            {0.50f, 0.50f}, {0.25f, 0.25f}, {0.75f, 0.25f}, {0.25f, 0.75f}, {0.75f, 0.75f}
        };
        for (int pass = 0; pass < (floor_assist_ ? 2 : 1) && !valid; pass++)
        for (int pi = 0; pi < 5; pi++) {
            const float x = kProbeCoords[pi][0];
            const float y = kProbeCoords[pi][1];
            {
                ArFrame_hitTest(ar_session_, ar_frame_, viewportWidth * x, viewportHeight * y, hits);
                ArHitResultList_getSize(ar_session_, hits, &size);
                for (int i = 0; i < size; i++) {
                    ArTrackable* trackable = 0;
                    ArHitResultList_getItem(ar_session_, hits, i, hit);
                    ArHitResult_acquireTrackable(ar_session_, hit, &trackable);
                    ArTrackableType type = AR_TRACKABLE_NOT_VALID;
                    ArTrackable_getType(ar_session_, trackable, &type);
                    ArHitResult_getHitPose(ar_session_, hit, ar_pose);
                    bool usable = type == AR_TRACKABLE_POINT || type == AR_TRACKABLE_DEPTH_POINT;
                    if (pass > 0) {
                        int32_t inside = 0;
                        if (type == AR_TRACKABLE_PLANE) {
                            ArPlane_isPoseInPolygon(ar_session_, ArAsPlane(trackable), ar_pose, &inside);
                        }
                        usable = inside != 0;
                    }
                    if (usable) {

                        ArPose_getPoseRaw(ar_session_, ar_pose, data);
                        glm::vec3 position(data[4], data[5], data[6]);

                        id3d pos;
                        pos.matrix = GetMatrix(ar_pose);
                        float density = ANCHOR_DENSITY_BASE;
                        for (pos.layer = 0; pos.layer < ANCHOR_LAYERS; pos.layer++) {
                            pos.x = static_cast<int>(position.x / density);
                            pos.y = static_cast<int>(position.y / density);
                            pos.z = static_cast<int>(position.z / density);
                            valid = true;
                            if (ar_anchor_list.find(pos) == ar_anchor_list.end()) {
                                // An anchor attached to a plane would move whenever ARCore refines it.
                                ArStatus ret = pass > 0 ?
                                    ArSession_acquireNewAnchor(ar_session_, ar_pose, &ar_anchor_) :
                                    ArHitResult_acquireNewAnchor(ar_session_, hit, &ar_anchor_);
                                if (ret == AR_SUCCESS) {
                                    if (ar_zero_.second == 0) {
                                        ar_zero_.first = pos;
                                        ar_zero_.second = ar_anchor_;
                                        break;
                                    }

                                    ar_anchor_list[pos] = ar_anchor_;
                                    while (true) {
                                        int count = 0;
                                        id3d far = pos;
                                        for (auto& anchor : ar_anchor_list) {
                                            if (anchor.first.layer == pos.layer) {
                                                if (Diff(anchor.first, pos) > Diff(far, pos)) {
                                                    far = anchor.first;
                                                }
                                                count++;
                                            }
                                        }
                                        if (count > ANCHOR_CACHE) {
                                            ArAnchor_detach(ar_session_, ar_anchor_list[far]);
                                            ArAnchor_release(ar_anchor_list[far]);
                                            ar_anchor_list.erase(far);
                                        } else {
                                            break;
                                        }
                                    }
                                }
                            }
                            density *= ANCHOR_DENSITY_SCALE;
                        }
                    }
                    ArTrackable_release(trackable);
                }
            }
        }
        ArHitResultList_destroy(hits);
        ArHitResult_destroy(hit);
        ArPose_destroy(ar_pose);

        if (!valid && !GetActiveAnchors().empty()) {
            valid = true;
        }
        return valid;
    }

    void ARCore::UpdateFace(glm::mat4 matrix) {
#ifndef ARCORE_BACKPORT
        face_mesh.vertices.clear();
        face_mesh.normals.clear();
        face_mesh.uv.clear();
        face_mesh.indices.clear();
        points.clear();
        int32_t size = 0;
        ArTrackableList* faces = 0;
        ArTrackableList_create(ar_session_, &faces);
        ArSession_getAllTrackables(ar_session_, AR_TRACKABLE_FACE, faces);
        ArTrackableList_getSize(ar_session_, faces, &size);
        for (int32_t i = 0; i < size; i++) {
            int32_t count = 0;
            const float* vertices = 0;
            const float* normals = 0;
            ArTrackable* face = 0;
            ArTrackableList_acquireItem(ar_session_, faces, i, &face);
            ArAugmentedFace_getMeshVertices(ar_session_, ArAsFace(face), &vertices, &count);
            ArAugmentedFace_getMeshNormals(ar_session_, ArAsFace(face), &normals, &count);

            float data[7] = {0, 0, 0, 1, 0, 0, 0};
            ArPose *ar_pose;
            ArPose_create(ar_session_, data, &ar_pose);
            ArAugmentedFace_getCenterPose(ar_session_, ArAsFace(face), ar_pose);
            ArPose_getPoseRaw(ar_session_, ar_pose, data);

            GLCamera pose;
            pose.position = glm::vec3(data[4], data[5], data[6]);
            pose.rotation = glm::quat(data[3], data[0], data[1], data[2]);
            pose.scale = glm::vec3(1);
            glm::mat4 transform = pose.GetTransformation();
            for (int j = 0; j < count; j++) {
                glm::vec4 point = glm::vec4(vertices[j * 3 + 0],
                                            vertices[j * 3 + 1],
                                            vertices[j * 3 + 2],
                                            1.0f);
                point = transform * point;
                point /= fabs(point.w);
                point.w = 1.0f;
                face_mesh.vertices.push_back(point);
                face_mesh.normals.push_back(glm::vec3(normals[j * 3 + 0],
                                                      normals[j * 3 + 1],
                                                      normals[j * 3 + 2]));

                point = matrix * point;
                point /= fabs(point.w);
                face_mesh.uv.push_back(0.5f * glm::vec2(point.x, point.y) + 0.5f);
            }

            const uint16_t* indices = 0;
            int32_t triangles = 0;
            ArAugmentedFace_getMeshTriangleIndices(ar_session_, ArAsFace(face), &indices, &triangles);
            for (int j = 0; j < triangles; j++) {
                if (face_not_all) {
                    bool ok = true;
                    for (int l = j * 3 + 0; l < j * 3 + 3; l++)
                    {
                        if ((indices[l] == 13) || (indices[l] == 14))
                            ok = false;
                        if ((indices[l] == 78) || (indices[l] == 95))
                            ok = false;
                        if ((indices[l] >= 80) && (indices[l] <= 82))
                            ok = false;
                        if ((indices[l] == 87) || (indices[l] == 88))
                            ok = false;
                        if ((indices[l] == 178) || (indices[l] == 191))
                            ok = false;
                        if ((indices[l] == 308) || (indices[l] == 324))
                            ok = false;
                        if ((indices[l] >= 310) && (indices[l] <= 312))
                            ok = false;
                        if ((indices[l] == 317) || (indices[l] == 318))
                            ok = false;
                        if ((indices[l] == 402) || (indices[l] == 415))
                            ok = false;
                    }
                    if (!ok)
                        continue;
                }
                face_mesh.indices.push_back(indices[j * 3 + 0]);
                face_mesh.indices.push_back(indices[j * 3 + 1]);
                face_mesh.indices.push_back(indices[j * 3 + 2]);
                points.push_back(glm::vec4(face_mesh.vertices[indices[j * 3 + 0]], 1.0f));
                points.push_back(glm::vec4(face_mesh.vertices[indices[j * 3 + 1]], 1.0f));
                points.push_back(glm::vec4(face_mesh.vertices[indices[j * 3 + 1]], 1.0f));
                points.push_back(glm::vec4(face_mesh.vertices[indices[j * 3 + 2]], 1.0f));
                points.push_back(glm::vec4(face_mesh.vertices[indices[j * 3 + 2]], 1.0f));
                points.push_back(glm::vec4(face_mesh.vertices[indices[j * 3 + 0]], 1.0f));
            }

            ArPose_destroy(ar_pose);
            ArTrackable_release(face);
        }
        ArTrackableList_destroy(faces);
#endif
    }

    std::vector<SupportPlane> ARCore::GetSupportPlanes() {
        std::vector<SupportPlane> output;
        int32_t size = 0;
        ArPose* pose = nullptr;
        ArTrackableList* list = nullptr;
        ArPose_create(ar_session_, nullptr, &pose);
        ArTrackableList_create(ar_session_, &list);
        ArSession_getAllTrackables(ar_session_, AR_TRACKABLE_PLANE, list);
        ArTrackableList_getSize(ar_session_, list, &size);
        const glm::mat4 zero = glm::inverse(GetZeroTransform());
        for (int32_t i = 0; i < size; i++) {
            ArTrackable* trackable = nullptr;
            ArTrackableList_acquireItem(ar_session_, list, i, &trackable);
            ArPlane* plane = ArAsPlane(trackable);
            ArTrackingState state = AR_TRACKING_STATE_STOPPED;
            ArTrackable_getTrackingState(ar_session_, trackable, &state);
            ArPlaneType type = AR_PLANE_VERTICAL;
            ArPlane_getType(ar_session_, plane, &type);
            ArPlane* parent = nullptr;
            ArPlane_acquireSubsumedBy(ar_session_, plane, &parent);
            int32_t count = 0;
            ArPlane_getPolygonSize(ar_session_, plane, &count);
            if (state == AR_TRACKING_STATE_TRACKING && !parent && count >= 6 &&
                type == AR_PLANE_HORIZONTAL_UPWARD_FACING) {
                std::vector<float> polygon(static_cast<size_t>(count));
                ArPlane_getPolygon(ar_session_, plane, polygon.data());
                ArPlane_getCenterPose(ar_session_, plane, pose);
                const glm::mat4 m = zero * GetMatrix(pose);
                SupportPlane support;
                support.center = {m[3].x, m[3].y, m[3].z};
                support.axisX = {m[0].x, m[0].y, m[0].z};
                support.normal = {m[1].x, m[1].y, m[1].z};
                support.axisZ = {m[2].x, m[2].y, m[2].z};
                support.polygon.reserve(polygon.size() / 2);
                for (size_t j = 0; j + 1 < polygon.size(); j += 2) {
                    support.polygon.push_back({polygon[j], polygon[j + 1]});
                }
                output.push_back(support);
            }
            if (parent) ArTrackable_release(ArAsTrackable(parent));
            ArTrackable_release(trackable);
        }
        ArTrackableList_destroy(list);
        ArPose_destroy(pose);
        return output;
    }

    void ARCore::ConfigureEnhancement(bool guided, bool temporal, bool ai,
                                      int bilateralRadius, int maxDepthWidth, float maxDepthMeters) {
        std::lock_guard<std::mutex> lock(enhance_mutex_);
        enhance_opts_.guidedFilter = guided;
        enhance_opts_.temporalFusion = temporal;
        enhance_opts_.aiFusion = ai;
        enhance_opts_.bilateralRadius = std::max(1, std::min(2, bilateralRadius));
        enhance_opts_.maxFlagshipWidth = std::max(240, maxDepthWidth);
        enhance_opts_.maxDepthMeters = std::max(0.5f, maxDepthMeters);
    }

    void ARCore::SubmitAiDepth(const float* data, int width, int height,
                               bool isInverseDepth, int backendCode, float inferenceMs) {
        if (!data || width <= 0 || height <= 0) return;
        const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);
        if (count > 2048u * 2048u) return;
        std::lock_guard<std::mutex> lock(ai_mutex_);
        ai_data_.assign(data, data + count);
        ai_width_ = width;
        ai_height_ = height;
        ai_inverse_ = isInverseDepth;
        ai_backend_ = backendCode;
        ai_inference_ms_ = inferenceMs;
        ai_timestamp_sec_ = SteadySeconds();
    }

    DepthAccuracyStats ARCore::GetLastAccuracyStats() const {
        std::lock_guard<std::mutex> lock(enhance_mutex_);
        return last_stats_;
    }

    void ARCore::UpdateFeaturePoints() {
        points.clear();
        if (!frame_ready_ || !UpdateAnchor()) return;
        has_coordinate_system_ = true;

        if (!face_mode_ && stability_guard_.ShouldSkipIntegration()) {
            last_point_count_.store(0, std::memory_order_relaxed);
            return;
        }

        DepthEnhanceOptions opts;
        {
            std::lock_guard<std::mutex> lock(enhance_mutex_);
            opts = enhance_opts_;
        }

        const double nowSec = SteadySeconds();
        std::vector<float> aiCopy;
        AiDepthView aiView{nullptr, 0, 0, true, 0, 0.0f};
        if (opts.aiFusion) {
            std::lock_guard<std::mutex> lock(ai_mutex_);
            if (!ai_data_.empty() && ai_width_ > 0 && ai_height_ > 0 &&
                (nowSec - ai_timestamp_sec_) <= 0.45) {
                aiCopy = ai_data_;
                aiView.data = aiCopy.data();
                aiView.width = ai_width_;
                aiView.height = ai_height_;
                aiView.isInverseDepth = ai_inverse_;
                aiView.backendCode = ai_backend_;
                aiView.inferenceMs = ai_inference_ms_;
            }
        }

        auto makeBasis = [&](int dw, int dh) -> DepthRayBasis {
            constexpr float uv[] = {0, 0, 1, 0, 0, 1};
            float ndc[6] = {};
            ArFrame_transformCoordinates2d(ar_session_, ar_frame_, AR_COORDINATES_2D_TEXTURE_NORMALIZED,
                3, uv, AR_COORDINATES_2D_OPENGL_NORMALIZED_DEVICE_COORDINATES, ndc);
            const glm::mat4 cameraToWorld = glm::inverse(view_mat);
            const glm::mat4 clipToCamera = glm::inverse(projection_mat);
            const glm::vec3 cam(cameraToWorld[3]);
            auto ray = [&](int i) {
                glm::vec4 v = clipToCamera * glm::vec4(ndc[i], ndc[i + 1], 0, 1);
                return glm::mat3(cameraToWorld) * (glm::vec3(v) / -v.z);
            };
            const glm::vec3 origin = ray(0);
            const glm::vec3 dx = (ray(2) - origin) / float(dw);
            const glm::vec3 dy = (ray(4) - origin) / float(dh);
            return DepthRayBasis{
                {cam.x, cam.y, cam.z},
                {origin.x, origin.y, origin.z},
                {dx.x, dx.y, dx.z},
                {dy.x, dy.y, dy.z}
            };
        };

        if (!HasDepth()) {
            ArPointCloud* cloud = nullptr;
            if (ArFrame_acquirePointCloud(ar_session_, ar_frame_, &cloud) != AR_SUCCESS) return;
            int32_t count = 0;
            const float* data = nullptr;
            ArPointCloud_getNumberOfPoints(ar_session_, cloud, &count);
            ArPointCloud_getData(ar_session_, cloud, &data);
            const glm::mat4 zero = glm::inverse(GetZeroTransform());
            std::vector<Vec4> sparseVec;
            if (count > 0) {
                sparseVec.reserve(static_cast<size_t>(count));
                points.reserve(static_cast<size_t>(count));
            }
            for (int i = 0; i < count; ++i, data += 4) {
                glm::vec4 p = zero * glm::vec4(data[0], data[1], data[2], 1.0f);
                p.w = data[3];
                sparseVec.push_back({p.x, p.y, p.z, p.w});
                points.emplace_back(p);
            }
            ArPointCloud_release(cloud);

            if (aiView.Valid() && sparseVec.size() >= 32) {
                const int virtualW = 240;
                const int virtualH = 180;
                const DepthRayBasis basis = makeBasis(virtualW, virtualH);
                const int step = ComputeDepthStep(virtualW, resolution, opts.maxFlagshipWidth);
                std::vector<Vec4> dense;
                const AiAlignmentResult res = AlignAiToSparsePoints(
                    aiView, sparseVec, basis, virtualW, virtualH, step, opts.maxDepthMeters, dense);
                if (res.valid && !dense.empty()) {
                    points.clear();
                    points.reserve(dense.size());
                    for (const Vec4& pt : dense) {
                        points.emplace_back(pt.x, pt.y, pt.z, pt.w);
                    }
                    depth_mode_code_.store(aiView.backendCode >= 5 && aiView.backendCode <= 7
                                               ? aiView.backendCode : 7,
                                           std::memory_order_relaxed);
                    last_accuracy_mm_.store(res.rmseMm, std::memory_order_relaxed);
                } else {
                    depth_mode_code_.store(0, std::memory_order_relaxed);
                    last_accuracy_mm_.store(-1.0f, std::memory_order_relaxed);
                }
            } else {
                depth_mode_code_.store(0, std::memory_order_relaxed);
                last_accuracy_mm_.store(-1.0f, std::memory_order_relaxed);
            }
            last_point_count_.store(static_cast<int>(points.size()), std::memory_order_relaxed);
            return;
        }

        DepthPlane raw{}, scores{}, smoothed{};
        auto image = AcquirePlane(ar_session_, ar_frame_, ArFrame_acquireRawDepthImage16Bits, raw);
        if (!image) return;
        int64_t timestamp = 0;
        ArImage_getTimestamp(ar_session_, image.get(), &timestamp);
        if (timestamp == lastDepthTimestamp) return;
        auto confidence = AcquirePlane(ar_session_, ar_frame_, ArFrame_acquireRawDepthConfidenceImage, scores, 1);
        if (!confidence || !scores.Matches(raw)) return;
        ImageHandle secondary(nullptr, ArImage_release);
        if (depth_mode_ == AR_DEPTH_MODE_AUTOMATIC) {
            secondary = AcquirePlane(ar_session_, ar_frame_, ArFrame_acquireDepthImage16Bits, smoothed);
        }
        const bool hasSecondary = secondary && smoothed.Matches(raw);
        lastDepthTimestamp = timestamp;

        const int depthWidth = raw.width;
        const int depthHeight = raw.height;
        const DepthRayBasis basis = makeBasis(depthWidth, depthHeight);
        const DepthFilterParams params{
            resolution,
            offset,
            has_depth_sensor ? 32 : 128
        };

        std::vector<SupportPlane> planes;
        int floor = -1;
        if (floor_assist_) {
            planes = GetSupportPlanes();
            floor = SelectSupportPlane(planes, basis, depthWidth, depthHeight);
        }

        RgbView rgbView{nullptr, 0, 0, 0};
        if (guide_image_ && guide_image_->GetData() &&
            guide_image_->GetWidth() > 0 && guide_image_->GetHeight() > 0) {
            rgbView.rgba = guide_image_->GetData();
            rgbView.width = guide_image_->GetWidth();
            rgbView.height = guide_image_->GetHeight();
            rgbView.rowStride = guide_image_->GetWidth() * 4;
        }

        opts.arAmbientIntensity = ambient_intensity_;
        opts.adaptiveLighting = opts.guidedFilter || opts.temporalFusion || opts.aiFusion;
        if (opts.adaptiveLighting) {
            const LightingProfile lp = AnalyzeLighting(
                rgbView.Valid() ? &rgbView : nullptr,
                ambient_intensity_,
                params.minConfidence,
                opts.temporalDecay);
            light_condition_.store(static_cast<int>(lp.condition), std::memory_order_relaxed);
            ai_gamma_.store(lp.aiGamma, std::memory_order_relaxed);
        } else {
            light_condition_.store(static_cast<int>(LIGHT_NORMAL), std::memory_order_relaxed);
            ai_gamma_.store(1.0f, std::memory_order_relaxed);
        }

        std::vector<Vec4> extracted;
        DepthAccuracyStats frameStats;
        ExtractDepthPointsEnhanced(raw, scores, hasSecondary ? &smoothed : nullptr, basis, params,
                                   opts, rgbView.Valid() ? &rgbView : nullptr,
                                   aiView.Valid() ? &aiView : nullptr,
                                   opts.temporalFusion ? &temporal_fuser_ : nullptr,
                                   nowSec, extracted,
                                   floor >= 0 ? &planes[static_cast<size_t>(floor)] : nullptr,
                                   &frameStats,
                                   pose_refine_enabled_.load(std::memory_order_relaxed) ? &pose_refiner_ : nullptr);
        const int step = ComputeDepthStep(depthWidth, resolution, opts.maxFlagshipWidth);
        depth_missing_ = extracted.size() * 8 < static_cast<size_t>(depthWidth / step) *
                                                static_cast<size_t>(depthHeight / step);

        {
            std::lock_guard<std::mutex> lock(enhance_mutex_);
            last_stats_ = frameStats;
        }
        if (frameStats.aiApplied) {
            const int code = (aiView.backendCode >= 5 && aiView.backendCode <= 7) ? aiView.backendCode : 7;
            depth_mode_code_.store(code, std::memory_order_relaxed);
            last_accuracy_mm_.store(frameStats.aiAlignRmseMm, std::memory_order_relaxed);
        } else if (opts.guidedFilter || opts.temporalFusion) {
            depth_mode_code_.store(has_depth_sensor ? 3 : 4, std::memory_order_relaxed);
            last_accuracy_mm_.store(-1.0f, std::memory_order_relaxed);
        } else {
            depth_mode_code_.store(ComputeDepthModeCode(depth_mode_, has_depth_sensor),
                                   std::memory_order_relaxed);
            last_accuracy_mm_.store(-1.0f, std::memory_order_relaxed);
        }

        points.reserve(extracted.size());
        for (const Vec4& pt : extracted) {
            points.emplace_back(pt.x, pt.y, pt.z, pt.w);
        }
        last_point_count_.store(static_cast<int>(points.size()), std::memory_order_relaxed);
    }
}
