#include <arcore/arcore.h>
#include <arcore/depth_plane.h>
#include <arcore/depth_mode.h>
#include <memory>
#include "service.h"

namespace oc {
    namespace {
        ArStatus SelectCamera(ArSession* session, bool front) {
            ArCameraConfigFilter* filter = nullptr;
            ArCameraConfigList* list = nullptr;
            ArCameraConfigFilter_create(session, &filter);
            ArCameraConfigList_create(session, &list);
            ArCameraConfigFilter_setFacingDirection(session, filter, front ?
                AR_CAMERA_CONFIG_FACING_DIRECTION_FRONT : AR_CAMERA_CONFIG_FACING_DIRECTION_BACK);
            if (!front) {
                ArCameraConfigFilter_setDepthSensorUsage(session, filter,
                    AR_CAMERA_CONFIG_DEPTH_SENSOR_USAGE_REQUIRE_AND_USE);
            }
            ArSession_getSupportedCameraConfigsWithFilter(session, filter, list);
            int32_t count = 0;
            ArCameraConfigList_getSize(session, list, &count);
            ArStatus result = AR_ERROR_UNSUPPORTED_CONFIGURATION;
            if (count > 0) {
                ArCameraConfig* camera = nullptr;
                ArCameraConfig_create(session, &camera);
                ArCameraConfigList_getItem(session, list, 0, camera);
                result = ArSession_setCameraConfig(session, camera);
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

    ARCore::ARCore(void *env, void *context, bool faceMode, bool depthCamera)
        : face_mode_(faceMode) {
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
            status_ = SelectCamera(ar_session_, true);
            if (status_ != AR_SUCCESS) return;
        } else if (depthCamera) {
            // A hardware sensor is a preference. Keep the default camera if unavailable.
            has_depth_sensor = SelectCamera(ar_session_, false) == AR_SUCCESS;
        }

        ArConfig* config = nullptr;
        ArConfig_create(ar_session_, &config);
        ArConfig_setFocusMode(ar_session_, config, AR_FOCUS_MODE_FIXED);
        ArConfig_setPlaneFindingMode(ar_session_, config, AR_PLANE_FINDING_MODE_DISABLED);
        ArConfig_setUpdateMode(ar_session_, config, AR_UPDATE_MODE_BLOCKING);
        if (faceMode) {
            ArConfig_setAugmentedFaceMode(ar_session_, config, AR_AUGMENTED_FACE_MODE_MESH3D);
            status_ = ArSession_configure(ar_session_, config);
        } else {
            status_ = ConfigureDepth(ar_session_, config, has_depth_sensor, depth_mode_);
            LOGI("ARCore sensor requested=%d selected=%d depth mode=%d status=%d",
                 depthCamera, has_depth_sensor, depth_mode_, status_);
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
        points.clear();
    }

    void ARCore::OnPause() {
        if (resumed_) ArSession_pause(ar_session_);
        resumed_ = frame_ready_ = false;
    }

    void ARCore::OnResume() {
        if (!ar_frame_ || resumed_) return;
        status_ = ArSession_resume(ar_session_);
        if (status_ != AR_SUCCESS) {
            LOGE("ArSession_resume failed: %d", status_);
            return;
        }
        resumed_ = true;
        camera.InitializeGlContent();
        texture_initialized_ = false;
        lastDepthTimestamp = -1;
    }

    void ARCore::OnDisplayGeometryChanged(int display_rotation, int width, int height) {
        if (!ar_session_ || width <= 0 || height <= 0) return;
        viewportWidth = width;
        viewportHeight = height;
        ArSession_setDisplayGeometry(ar_session_, display_rotation, width, height);
    }

    void ARCore::Configure(void *session, void *frame) {
        if (session != ar_session_) ReleaseSession();
        ar_session_ = static_cast<ArSession *>(session);
        ar_frame_ = static_cast<ArFrame *>(frame);
        if (!ar_session_ || !ar_frame_) return;
        ArConfig* config = nullptr;
        ArConfig_create(ar_session_, &config);
        ArSession_getConfig(ar_session_, config);
        ArConfig_getDepthMode(ar_session_, config, &depth_mode_);
        ArConfig_destroy(config);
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
        ArCamera *ar_camera = nullptr;
        ArFrame_acquireCamera(ar_session_, ar_frame_, &ar_camera);
        if (!ar_camera) return false;
        ArTrackingState tracking = AR_TRACKING_STATE_STOPPED;
        ArCamera_getTrackingState(ar_session_, ar_camera, &tracking);
        ArCamera_getViewMatrix(ar_session_, ar_camera, glm::value_ptr(view_mat));
        ArCamera_getProjectionMatrix(ar_session_, ar_camera, 0.001f, 100.f,
                                       glm::value_ptr(projection_mat));
        view_mat = view_mat * GetZeroTransform();
        ArCamera_release(ar_camera);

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
        if (depth.width > 240) s *= depth.width / 240;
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
        if (ar_zero_.second) {
            float data[7] = {0, 0, 0, 1, 0, 0, 0};

            ArPose *ar_pose;
            ArPose_create(ar_session_, data, &ar_pose);
            ArAnchor_getPose(ar_session_, ar_zero_.second, ar_pose);
            glm::mat4 matrix = GetMatrix(ar_pose);
            ArPose_destroy(ar_pose);

            return matrix * glm::inverse(ar_zero_.first.matrix);
        }
#endif
        return glm::mat4(1);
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
        for (float x = 0.25f; x <= 0.75f; x += 0.5f) {
            for (float y = 0.25f; y <= 0.75f; y += 0.5f) {
                ArFrame_hitTest(ar_session_, ar_frame_, viewportWidth * x, viewportHeight * y, hits);
                ArHitResultList_getSize(ar_session_, hits, &size);
                for (int i = 0; i < size; i++) {
                    ArTrackable* trackable = 0;
                    ArHitResultList_getItem(ar_session_, hits, i, hit);
                    ArHitResult_acquireTrackable(ar_session_, hit, &trackable);
                    ArTrackableType type = AR_TRACKABLE_NOT_VALID;
                    ArTrackable_getType(ar_session_, trackable, &type);
                    if (type == AR_TRACKABLE_POINT || type == AR_TRACKABLE_DEPTH_POINT) {

                        ArHitResult_getHitPose(ar_session_, hit, ar_pose);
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
                                ArStatus ret = ArHitResult_acquireNewAnchor(ar_session_, hit, &ar_anchor_);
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

    void ARCore::UpdateFeaturePoints() {
        points.clear();
        if (!frame_ready_ || !UpdateAnchor()) return;
        has_coordinate_system_ = true;

        if (!HasDepth()) {
            ArPointCloud* cloud = nullptr;
            if (ArFrame_acquirePointCloud(ar_session_, ar_frame_, &cloud) != AR_SUCCESS) return;
            int32_t count = 0;
            const float* data = nullptr;
            ArPointCloud_getNumberOfPoints(ar_session_, cloud, &count);
            ArPointCloud_getData(ar_session_, cloud, &data);
            const glm::mat4 zero = glm::inverse(GetZeroTransform());
            for (int i = 0; i < count; ++i, data += 4) {
                glm::vec4 p = zero * glm::vec4(data[0], data[1], data[2], 1.0f);
                p.w = data[3];
                points.emplace_back(p);
            }
            ArPointCloud_release(cloud);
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

        // Depth is axial distance. Interpolate texture-space rays at unit camera Z,
        // accounting for ARCore's display rotation and crop before scaling by depth.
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
        const int depthWidth = raw.width;
        const int depthHeight = raw.height;
        const glm::vec3 origin = ray(0);
        const glm::vec3 dx = (ray(2) - origin) / float(depthWidth);
        const glm::vec3 dy = (ray(4) - origin) / float(depthHeight);
        auto toPoint = [&](int x, int y, float depth) {
            const glm::vec3 direction = origin + dx * (x + 0.5f) + dy * (y + 0.5f);
            return glm::vec4(cam + direction * depth, 1.f);
        };

        const int minConfidence = has_depth_sensor ? 32 : 128;
        const float maxError = resolution * 3.0f;
        std::vector<glm::vec3> refused;
        std::map<std::pair<int, int>, double> edges2d;
        float maxY = INT_MIN;
        std::map<int, float> distances;
        std::map<std::pair<int, int>, float> distancesLocal;
        const float s = glm::max(1.f, depthWidth / 240.0f);
        for (float fy = 0; fy < depthHeight; fy += s) {
            for (float fx = 0; fx < depthWidth; fx += s) {
                int x = (int)fx;
                int y = (int)fy;

                //check point validity
                double depth = raw.Millimeters(x, y) * 0.001f;
                if (scores.Confidence(x, y) <= minConfidence) {
                    if (!hasSecondary) continue;
                    const glm::vec3 c(x, y, smoothed.Millimeters(x, y) * 0.001f);
                    if (c.z <= 0.05f + offset) continue;
                    //get nearest point with high confidence in 4 directions
                    bool left = false, right = false, up = false, down = false;
                    glm::vec3 l, r, u, d;
                    for (int tx = x; tx >= 0; tx--) {
                        if (scores.Confidence(tx, y) > minConfidence) {
                            l = glm::vec3(tx, y, raw.Millimeters(tx, y) * 0.001f);
                            left = true;
                            break;
                        }
                    }
                    for (int tx = x; tx < depthWidth; tx++) {
                        if (scores.Confidence(tx, y) > minConfidence) {
                            r = glm::vec3(tx, y, raw.Millimeters(tx, y) * 0.001f);
                            right = true;
                            break;
                        }
                    }
                    for (int ty = y; ty >= 0; ty--) {
                        if (scores.Confidence(x, ty) > minConfidence) {
                            u = glm::vec3(x, ty, raw.Millimeters(x, ty) * 0.001f);
                            up = true;
                            break;
                        }
                    }
                    for (int ty = y; ty < depthHeight; ty++) {
                        if (scores.Confidence(x, ty) > minConfidence) {
                            d = glm::vec3(x, ty, raw.Millimeters(x, ty) * 0.001f);
                            down = true;
                            break;
                        }
                    }

                    //"closed" holes filling
                    bool horizontal = false, vertical = false;
                    if (left && right) {
                        glm::vec3 v = glm::lerp(l, r, (c.x - l.x) / (r.x - l.x));
                        if (fabs(v.z - c.z) < maxError) {
                            horizontal = true;
                        }
                    }
                    if (up && down) {
                        glm::vec3 v = glm::lerp(u, d, (c.y - u.y) / (d.y - u.y));
                        if (fabs(v.z - c.z) < maxError) {
                            vertical = true;
                        }
                    }
                    if (horizontal || vertical) {
                        depth = c.z;
                    } else {

                        //store the refused point to process later
                        depth = c.z;
                        refused.emplace_back(toPoint(x, y, depth - offset));

                        //mark edge points for wall validation
                        if (up && !down) edges2d[std::pair<int, int>(u.x, u.y)] = u.z;
                        if (!up && down) edges2d[std::pair<int, int>(d.x, d.y)] = d.z;
                        if (left && !right) edges2d[std::pair<int, int>(l.x, l.y)] = l.z;
                        if (!left && right) edges2d[std::pair<int, int>(r.x, r.y)] = r.z;
                        continue;
                    }
                }

                //filter depth noise
                if (hasSecondary && depth > 0) {
                    double filtered = smoothed.Millimeters(x, y) * 0.001f;
                    if (filtered > 0 && fabs(depth - filtered) < maxError) {
                        depth = filtered;
                    }
                }

                //add point into output
                if (depth > 0.05 + offset) {
                    glm::vec4 p = toPoint(x, y, depth - offset);
                    if (maxY < p.y) maxY = p.y;
                    points.emplace_back(p);

                    if (hasSecondary) {
                        int dir = (int)glm::degrees(atan2(p.y - cam.y, p.x - cam.x));
                        float dst = glm::distance(cam, glm::vec3(p));
                        if (distances.find(dir) == distances.end()) {
                            distances[dir] = dst;
                        } else if (distances[dir] > dst) {
                            distances[dir] = dst;
                        }
                        std::pair<int, int> key;
                        key.first = dir;
                        key.second = (int)(p.y * 10);
                        if (distancesLocal.find(key) == distancesLocal.end()) {
                            distancesLocal[key] = dst;
                        } else if (distancesLocal[key] > dst) {
                            distancesLocal[key] = dst;
                        }
                    }
                }
            }
        }


        //convert edge points into 3D space
        std::vector<glm::vec3> edges3d;
        for (std::pair<const std::pair<int, int>, double>& e : edges2d) {
            int x = e.first.first;
            int y = e.first.second;
            double depth = e.second;
            edges3d.emplace_back(toPoint(x, y, depth - offset));
        }

        //add wall points
        for (glm::vec3& r : refused) {
            bool ok = false;
            glm::vec3 v(INT_MIN);
            for (glm::vec3& p : edges3d) {
                if ((r.y > p.y) && (r.y < maxY)) {
                    float x = fabs(p.x - r.x);
                    float z = fabs(p.z - r.z);
                    if (x * x + z * z < maxError * maxError) {
                        if (v.y < p.y) {
                            ok = true;
                            v = p;
                        }
                    }
                }
            }
            if (ok) {
                int dir = (int)glm::degrees(atan2(v.y - cam.y, v.x - cam.x));
                if (distances.find(dir) != distances.end()) {
                    float dst = glm::distance(cam, v);
                    if ((distances[dir] - maxError < dst)) {
                        std::pair<int, int> key;
                        key.first = dir;
                        key.second = (int)(r.y * 10);
                        if (distancesLocal.find(key) == distancesLocal.end()) {
                            points.emplace_back(r, 1.0f);
                        } else if (distancesLocal[key] + maxError > dst) {
                            points.emplace_back(r, 1.0f);
                        }
                    }
                }
            }
        }
    }
}
