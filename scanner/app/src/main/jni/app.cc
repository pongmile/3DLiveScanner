#include <algorithm>
#include <chrono>
#include <cstdio>
#include <sstream>
#include <arcore/service.h>
#include <exporter/csvposes.h>
#include <exporter/floorpln.h>
#include <exporter/mesh_export_io.h>
#include <postproc/optimizer.h>
#include <postproc/poisson.h>
#include <postproc/texturize.h>
#include <unistd.h>
#include <zconf.h>
#include "app.h"

static oc::App app;

namespace oc {

    static double Now() {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    void AnalyseCallback(int current, int count) {
        if (count <= 0) {
            app.SetEvent("CONVERT");
        } else {
            std::ostringstream ss;
            ss << "ANALYSE ";
            ss << current;
            ss << "/";
            ss << count;
            app.SetEvent(ss.str());
        }
    }

    App::App() :  gyro(true),
                  lastMovex(0),
                  lastMovey(0),
                  lastMovez(0),
                  lastOrbit(0),
                  lastPitch(0),
                  lastYaw(0) {
        ar = nullptr;
        oriented = false;
    }

    bool App::OnARServiceConnected(JNIEnv *env, jobject context, double res, double dmin,
                                   double dmax, int noise, bool holesFilling, bool poseCorrection,
                                   bool distortion, bool offset, bool flashlight, int mode,
                                   bool clearing, bool floorAssist, std::string dataset_path) {

        OnDestroy();
        if (reconstruction.dataset) {
            std::lock_guard<std::mutex> binder(reconstruction.binder_mutex_);
            std::lock_guard<std::mutex> render(reconstruction.render_mutex_);
            for (Mesh& mesh : reconstruction.scene.static_meshes_) {
                if (mesh.image != reconstruction.frame_image) mesh.Destroy();
            }
            reconstruction.scene.static_meshes_.clear();
            delete reconstruction.frame_image;
            reconstruction.frame_image = nullptr;
            delete reconstruction.dataset;
            reconstruction.dataset = nullptr;
            reconstruction.frame_index = 0;
            reconstruction.frame_points.clear();
            reconstruction.preview_start.clear();
            reconstruction.depth.ClearEstimates();
            reconstruction.texturize.ResetPoses();
            reconstruction.request_newprojection = true;
            reconstruction.tracked = reconstruction.jumped = reconstruction.photo_mode = false;
            reconstruction.t3dr_is_running_ = false;
        }
        reconstruction.start = std::chrono::steady_clock::now();
        oriented = false;
        recovery.Reset();
        ar = new ARCoreService(env, context, (ARCoreService::Mode)mode, flashlight, floorAssist,
                               cfg_low_light_.load(std::memory_order_relaxed));
        ar_status = ar->Status();
        if (ar_status != AR_SUCCESS) {
            LOGE("AR session initialization failed: %d", ar_status.load());
            delete ar;
            ar = nullptr;
            depth_mode = 0;
            point_count = 0;
            return false;
        }
        depth_mode = ar->GetDepthModeCode();
        point_count = 0;
        depth_accuracy_mm = -1.0f;
        ar->SetOffset(offset ? (float) fabs(res) : 0);
        ar->SetResolution((float)fabs(res));
        ar->SetPoseRefinement(cfg_pose_refine_.load(std::memory_order_relaxed));
        {
            std::lock_guard<std::mutex> lock(enhance_cfg_mutex_);
            ar->ConfigureEnhancement(cfg_guided_, cfg_temporal_, cfg_ai_,
                                     cfg_bilateral_radius_, cfg_max_depth_width_, cfg_max_depth_meters_);
        }
        reconstruction.Setup(res, dmin, dmax, noise, holesFilling || ar->UsesSparsePoints(),
                             poseCorrection, distortion, clearing, dataset_path);

        std::string access = reconstruction.dataset->GetPath() + "/test.txt";
        FILE* file = fopen(access.c_str(), "w");
        if (file) {
            fclose(file);
            return true;
        } else {
            delete ar;
            ar = nullptr;
            depth_mode = 0;
            point_count = 0;
            return false;
        }
    }

    void App::OnGlContextCreated() {
        // Every GL object of the previous context is gone, everything is created again when needed.
        std::lock_guard<std::mutex> lock(reconstruction.render_mutex_);
        reconstruction.scene.ReleaseGl();
        reconstruction.request_newprojection = true;
        if (reconstruction.renderer) reconstruction.renderer->Release();
        if (ar) {
            PauseSession();
            ar->OnContextLost();
        }
    }

    void App::OnSurfaceChanged(int width, int height, bool fullhd, int rotation) {
        if (width <= 0 || height <= 0) return;
        reconstruction.render_mutex_.lock();
        if (ar) {
            ar->OnDisplayGeometryChanged(rotation, width, height, fullhd);
        }
        reconstruction.scene.SetupViewPort(width, height);
        selector.Init(width, height);
        reconstruction.render_mutex_.unlock();
    }

    bool App::OnDrawFrame(bool facemode, float compassYaw, int viewmode, bool anchors, bool grid, bool smooth) {
        reconstruction.render_mutex_.lock();
        if (pause_requested.exchange(false)) {
            //the pause could not be done in time because of a long operation
            PauseSession();
            reconstruction.render_mutex_.unlock();
            return false;
        }
        if (!reconstruction.scene.renderer) {
            reconstruction.render_mutex_.unlock();
            return false;
        }

        //clear screen (studio slate backdrop in Viewer mode, transparent during live AR)
        if (!ar) {
            glClearColor(0.051f, 0.078f, 0.110f, 1.0f);
        } else {
            glClearColor(0, 0, 0, 0);
        }
        glClearStencil(0);
        glDisable(GL_BLEND);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

        //camera transformation
        glm::vec3 pos = reconstruction.scene.renderer->camera.position;
        if (facemode) {
            lastOrbit = orbit;
            lastPitch = pitch;
            lastYaw   = yaw;
            viewmode  = 1;
            reconstruction.scene.renderer->camera.position = glm::vec3(lastMovex, lastMovez, lastMovey);
            reconstruction.scene.renderer->camera.rotation = glm::quat(glm::vec3(-lastYaw, -lastPitch, 0));
            reconstruction.scene.renderer->camera.position += reconstruction.scene.renderer->camera.rotation * glm::vec3(0, 0, lastOrbit);
            reconstruction.scene.renderer->camera.scale    = glm::vec3(1, 1, 1);
        } else if (!gyro) {
            if (smooth) {
                lastMovex = lastMovex * 0.9f + movex * 0.1f;
                lastMovey = lastMovey * 0.9f + movey * 0.1f;
                lastMovez = lastMovez * 0.9f + movez * 0.1f;
                lastOrbit = lastOrbit * 0.95f + orbit * 0.05f;
                lastPitch = lastPitch * 0.95f + pitch * 0.05f;
                lastYaw   = lastYaw   * 0.95f + yaw   * 0.05f;
            } else {
                lastMovex = movex;
                lastMovey = movey;
                lastMovez = movez;
                lastOrbit = orbit;
                lastPitch = pitch;
                lastYaw   = yaw;
            }
            reconstruction.scene.renderer->camera.position = glm::vec3(lastMovex, lastMovez, lastMovey);
            reconstruction.scene.renderer->camera.rotation = glm::quat(glm::vec3(lastYaw, lastPitch, 0));
            reconstruction.scene.renderer->camera.scale    = glm::vec3(1, 1, 1);
            if (lastOrbit > 0) {
                reconstruction.scene.renderer->camera.position += reconstruction.scene.renderer->camera.rotation * glm::vec3(0, 0, lastOrbit);
            }
        }

        //AR and reconstruction thread initialisation
        bool zoomable = (viewmode == 0) || (viewmode == 3);
        if (ar) {
            ar->SetNVScheme(ARCoreCamera::WHITE2BLUE);
            const double now = Now();
            if (reconstruction.paused && recovery.CanResume(now) && ar->OnResume()) {
                reconstruction.paused = false;
            }
            if (!oriented && ar->HasCoordinateSystem()) {
                reconstruction.dataset->WriteYaw(compassYaw);
                oriented = true;
            }

            if (!reconstruction.paused && ar->Process()) {
                if (ar->GetPoseDiff() < 25) {
                    reconstruction.lost = false;
                    reconstruction.tracked = true;
                }
                glm::mat4 pose = ar->GetPose()[OPENGL_CAMERA];
                reconstruction.scene.renderer->camera.SetTransformation(pose);
                if (anchors) {
                    reconstruction.scene.UpdateAnchors(ar->GetActiveAnchors(), movez + 5.0f);
                }
                if (!facemode)
                    reconstruction.scene.UpdateFrustum(ar->GetView());
                pos = reconstruction.scene.renderer->camera.position;

                float maxDiff = 25;
                Image* captured = nullptr;
                if (reconstruction.binder_mutex_.try_lock()) {
                    ar->LockCapture(reconstruction.texturize.HasFrames());
                    captured = ar->GetCaptureImage();
                    if (!captured) reconstruction.binder_mutex_.unlock();
                }
                if (captured) {
                    glm::mat4 lastMatrix = reconstruction.frame_calibration * reconstruction.frame_viewmat;
                    Image* lastFrame = 0;
                    if (reconstruction.frame_image) {
                        lastFrame = reconstruction.frame_image;
                    }

                    reconstruction.frame_calibration = ar->GetCaptureProjection();
                    reconstruction.frame_distortion = ar->GetDistortion();
                    reconstruction.frame_image = captured;
                    reconstruction.frame_pose = ar->GetCapturePose();
                    reconstruction.frame_timestamp = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - reconstruction.start).count();
                    reconstruction.frame_viewmat = ar->GetCaptureView();

                    if (!ar->IsFaceMode()) {

                        if ((reconstruction.frame_timestamp > 10) && reconstruction.scene.static_meshes_.empty()) {
                            reconstruction.start = std::chrono::steady_clock::now();
                            reconstruction.binder_mutex_.unlock();
                        } else if (ar->GetPoseDiff() < maxDiff) {
                            if (!reconstruction.t3dr_is_running_ || !ar->IsDepthMissing()) {
                                depth_seen = now;
                            }
                            if (reconstruction.t3dr_is_running_) {
                                const int lc = ar->GetLightCondition();
                                const int ts = ar->GetTrackingState();
                                if (lc == 2 || lc == 3) {
                                    if (light_hint_since_ <= 0.0) light_hint_since_ = now;
                                } else {
                                    light_hint_since_ = 0.0;
                                }
                                if (ar->ConsumeCatastrophicJump() && reconstruction.tracked) {
                                    reconstruction.jumped = true;
                                }
                                reconstruction.event_mutex_.lock();
                                reconstruction.pose_feedback[0] = '\0';
                                if (reconstruction.jumped) {
                                    sprintf(reconstruction.pose_feedback, "MT_JUMP");
                                } else if (now - depth_seen > 3) {
                                    sprintf(reconstruction.pose_feedback, "MT_DEPTH");
                                } else if (ts == TRACK_RELOCALIZING) {
                                    sprintf(reconstruction.pose_feedback, "MT_RELOCALIZING");
                                } else if (ts == TRACK_TOO_FAST) {
                                    sprintf(reconstruction.pose_feedback, "MT_TOO_FAST");
                                } else if (light_hint_since_ > 0.0 && (now - light_hint_since_) > 2.0) {
                                    sprintf(reconstruction.pose_feedback,
                                            lc == 2 ? "MT_LOW_LIGHT" : "MT_BRIGHT_GLARE");
                                }
                                reconstruction.event_mutex_.unlock();
                            }

            reconstruction.frame_sparse = ar->UsesSparsePoints();
                            if (reconstruction.t3dr_is_running_) {
                                // Snapshot a compact RGB buffer for the async local AI depth worker.
                                if (cfg_ai_.load(std::memory_order_relaxed) && captured->GetData() &&
                                    captured->GetWidth() > 0 && captured->GetHeight() > 0) {
                                    const int sw = captured->GetWidth();
                                    const int sh = captured->GetHeight();
                                    const int ds = std::max(1, sw / 320);
                                    const int tw = std::max(1, sw / ds);
                                    const int th = std::max(1, sh / ds);
                                    const unsigned char* src = captured->GetData();
                                    std::lock_guard<std::mutex> lock(ai_frame_mutex_);
                                    ai_frame_rgba_.resize(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4u);
                                    ai_frame_w_ = tw;
                                    ai_frame_h_ = th;
                                    unsigned char* dst = ai_frame_rgba_.data();
                                    for (int y = 0; y < th; ++y) {
                                        const unsigned char* row = src + static_cast<size_t>(y * ds) * static_cast<size_t>(sw) * 4u;
                                        for (int x = 0; x < tw; ++x) {
                                            const unsigned char* px = row + static_cast<size_t>(x * ds) * 4u;
                                            dst[0] = px[0];
                                            dst[1] = px[1];
                                            dst[2] = px[2];
                                            dst[3] = 255;
                                            dst += 4;
                                        }
                                    }
                                }
                                ar->SetGuideImage(captured);
                                reconstruction.frame_points = ar->GetPointCloud(maxDiff);
                                ar->SetGuideImage(nullptr);

                                int scale = std::max(1, reconstruction.frame_image->GetWidth() / 360);
                                if (reconstruction.request_image) {
                                    delete reconstruction.request_image;
                                    reconstruction.request_image = 0;
                                }

                                bool correction = reconstruction.pose_correction && lastFrame &&
                                                  !reconstruction.frame_points.empty();
                                if (correction) {
                                    reconstruction.request_image = reconstruction.frame_image->Downscale(scale);
                                    if (!reconstruction.renderer) reconstruction.renderer = new GLRenderer();
                                    correction = reconstruction.renderer->Init(
                                            reconstruction.scene.renderer->width, reconstruction.scene.renderer->height,
                                            reconstruction.request_image->GetWidth(), reconstruction.request_image->GetHeight());
                                }

                                //the frame is about to be saved, the next ones have to match it
                                if (!reconstruction.frame_points.empty()) ar->LockCapture(true);

                                if (reconstruction.frame_points.empty()) {
                                    reconstruction.binder_mutex_.unlock();
                                } else if (correction) {

                                    //create requested image for pose correction
                                    reconstruction.request_distance = 0.015f;
                                    reconstruction.AddPoses();
                                    int w = reconstruction.request_image->GetWidth();
                                    int h = reconstruction.request_image->GetHeight();

                                    //render the scan as seen by the captured frame
                                    const GLCamera display = reconstruction.scene.renderer->camera;
                                    reconstruction.scene.renderer->camera.projection = reconstruction.frame_calibration;
                                    reconstruction.scene.renderer->camera.SetTransformation(reconstruction.frame_pose[OPENGL_CAMERA]);

                                    //update projective texture
                                    if (reconstruction.request_newprojection) {
                                        if (reconstruction.scene.projectTexture >= 0) {
                                            Image temp(255, 255, 255, 255);
                                            temp.SetTexture(reconstruction.scene.projectTexture);
                                            temp.UpdateTexture();
                                            temp.SetTexture(reconstruction.scene.projectDepth);
                                            temp.UpdateTexture();
                                        }
                                        reconstruction.renderer->Rtt(true);
                                        reconstruction.scene.BindDepthShader();
                                        OnDrawScan(pos, true);
                                        reconstruction.renderer->Rtt(false);
                                        Image* temp = reconstruction.renderer->ReadRtt();
                                        reconstruction.scene.projectDepth = GLSL::Image2GLTexture(temp);
                                        reconstruction.scene.projectTexture = GLSL::Image2GLTexture(lastFrame);
                                        reconstruction.scene.projectMatrix = lastMatrix;
                                        delete temp;
                                    }

                                    //pose correction
                                    glClearColor(1, 1, 1, 1);
                                    reconstruction.renderer->Rtt(true);
                                    reconstruction.scene.BindMixedShader();
                                    glViewport(0, 0, w, h);
                                    OnDrawScan(pos, true);
                                    reconstruction.renderer->Rtt(false);
                                    if (reconstruction.rendered_image) {
                                        delete reconstruction.rendered_image;
                                    }
                                    reconstruction.rendered_image = reconstruction.renderer->ReadRtt(0, 0, w, h);
                                    glClearColor(0, 0, 0, 1);
                                    reconstruction.renderer->Rtt(true);
                                    reconstruction.scene.BindDepthShader();
                                    glViewport(0, 0, w, h);
                                    OnDrawScan(pos, true);
                                    reconstruction.renderer->Rtt(false);
                                    if (reconstruction.rendered_depth) {
                                        delete reconstruction.rendered_depth;
                                    }
                                    reconstruction.rendered_depth = reconstruction.renderer->ReadRtt(0, 0, w, h);
                                    reconstruction.scene.renderer->camera = display;
                                    reconstruction.Start(Reconstruction::POSE_CORRECTION);
                                } else {
                                    reconstruction.Start(Reconstruction::RECONSTRUCTION);
                                }
                            } else {
                                reconstruction.Start(Reconstruction::DUMMY);
                            }
                        } else {
                            if (reconstruction.tracked) {
                                reconstruction.jumped = true;
                                reconstruction.event_mutex_.lock();
                                sprintf(reconstruction.pose_feedback, "MT_JUMP");
                                reconstruction.event_mutex_.unlock();
                            }
                            reconstruction.binder_mutex_.unlock();
                        }
                    } else {
                        reconstruction.binder_mutex_.unlock();
                    }

                    if (lastFrame) {
                        delete lastFrame;
                    }
                }
            } else {
                reconstruction.lost = true;
            }
            const int status = ar->Status();
            switch (recovery.OnStatus(status, now)) {
                case SessionRecovery::RUNNING:
                    ar_status = AR_SUCCESS;
                    break;
                case SessionRecovery::RETRY:
                    PauseSession();
                    break;
                case SessionRecovery::FAILED:
                    ar_status = status;
                    break;
            }
            depth_mode = ar->GetDepthModeCode();
            point_count = ar->GetLastPointCount();
            depth_accuracy_mm = ar->GetLastAccuracyMm();
            light_condition = ar->GetLightCondition();
            ai_gamma = ar->GetAiGamma();
            tracking_quality = ar->GetTrackingQuality();
            tracking_state = ar->GetTrackingState();
            drift_mm = ar->GetDriftMm();
            reconstruction.scene.renderer->camera.projection = ar->GetProjection();
        }
        if (facemode) {
            glEnable(GL_DEPTH_TEST);
            glDisable(GL_CULL_FACE);
        } else {
            glEnable(GL_DEPTH_TEST);
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
        }
        if (zoomable) {
            glm::vec4 move = reconstruction.scene.renderer->camera.GetTransformation() * glm::vec4(0, 0, movez, 0);
            reconstruction.scene.renderer->camera.position += glm::vec3(move.x, move.y, move.z);
        }

        //render virtual objects (static meshes, frustum, selection, grid...)
        reconstruction.scene.Render(gyro && zoomable);
        if (grid) {
            if (ar && zoomable) {
                reconstruction.scene.RenderGrid(glm::vec3((int)pos.x, pos.y - 2, (int)pos.z), 20, 0x808000);
            } else if (!gyro) {
                bool floorplan = false;
                for (Mesh& m : reconstruction.scene.static_meshes_) {
                    if (m.image) {
                        int separator = 0;
                        std::string name = m.image->GetName();
                        for (int i = 0; i < name.size(); i++) {
                            if (name[i] == '/') {
                                separator = i;
                            }
                        }
                        if (strcmp(name.substr(separator).c_str(), "/floorplan.png") == 0) {
                            floorplan = true;
                        }
                    }
                }
                if (!facemode && !floorplan) {
                    int z = lastOrbit > 0 ? lastOrbit : lastMovez;
                    int c = glm::max(0, 128 - abs(z));
                    int color = c * 256 + c * 65536;
                    reconstruction.scene.RenderGrid(glm::vec3((int)lastMovex, lowest - 0.001f, (int)lastMovey), 40, color);
                }
            }
        }

        //render scene
        glEnable(GL_BLEND);
        glEnable(GL_STENCIL_TEST);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glStencilFunc(GL_ALWAYS, 1, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        reconstruction.scene.BindMixedShader();
        bool output = OnDrawScan(pos, zoomable);
        glDisable(GL_BLEND);

        //camera preview
        if (ar && ((viewmode == 1) || (viewmode == 2))) {
            if (!reconstruction.scene.showNormals) {
                glStencilFunc(GL_EQUAL, 1, 0xFF);
                glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
                ar->RenderCamera(ARCoreCamera::NONE);
            }
            glStencilFunc(GL_NOTEQUAL, 1, 0xFF);
            ar->RenderCamera(viewmode == 1 ? ARCoreCamera::GRAYSCALE : ARCoreCamera::DEPTH_INV);
        }
        if (ar && (viewmode == 0)) {
            glDisable(GL_DEPTH_TEST);
            int w = reconstruction.scene.renderer->width;
            int h = reconstruction.scene.renderer->height;
            glViewport(0, 5 * h / 6, w / 6, h / 6);
            ar->RenderCamera();
            glViewport(5 * w / 6, 5 * h / 6, w / 6, h / 6);
            ar->RenderCamera(ARCoreCamera::DEPTH_INV, 4);
            glViewport(0, 0, w, h);
            glEnable(GL_DEPTH_TEST);
        }
        reconstruction.render_mutex_.unlock();

        int error = glGetError();
        if (error > 0) {
            LOGI("GLERROR %d", error);
        }
        return output;
    }

    bool App::OnDrawScan(glm::vec3 pos, bool zoomable) {
        bool output = !reconstruction.scene.static_meshes_.empty();
        float step = reconstruction.scan.Resolution() * 16.0f;
        float limit = 2 * glm::min(reconstruction.scan.Resolution(), 0.03f) * 100.0f;
        if (reconstruction.scan.Resolution() > 0.05f) {
            limit = 10000;
        }
        GLSL::CurrentShader()->UniformFloat("u_uniformBegin", limit - step - step);
        GLSL::CurrentShader()->UniformFloat("u_uniformFactor", 1.0f / step);
        GLSL::CurrentShader()->UniformVec3("u_uniformCamera", pos.x, pos.y, pos.z);
        for (std::pair<GridIndex, Tango3DR_Mesh*> s : reconstruction.scan.Data()) {
            bool ok = true;
            for (int i = 0; i < 3; i++) {
                if (abs(pos[i] - s.first.indices[i] * step) > limit) {
                    ok = false;
                    break;
                }
            }
            if (ok && (!reconstruction.lost || zoomable)) {
                reconstruction.scene.renderer->Render(&s.second->vertices[0][0], &s.second->normals[0][0], 0,
                                                      (unsigned int*)&s.second->colors[0][0],
                                                      s.second->num_faces * 3, &s.second->faces[0][0]);
                output = true;
            }
        }
        return output;
    }

    void App::OnToggleButtonClicked(bool t3dr_is_running) {
        reconstruction.binder_mutex_.lock();
        reconstruction.t3dr_is_running_ = t3dr_is_running;
        reconstruction.binder_mutex_.unlock();
    }

    void App::OnClearButtonClicked() {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        if (ar) ar->Clear();
        reconstruction.frame_index = 0;
        reconstruction.scan.Clear();
        reconstruction.request_newprojection = true;
        reconstruction.texturize.Clear(reconstruction.dataset);
        for (Mesh& m : reconstruction.scene.static_meshes_)
            m.Destroy();
        reconstruction.scene.static_meshes_.clear();

        reconstruction.event_mutex_.lock();
        reconstruction.pose_feedback[0] = '\0';
        reconstruction.event_mutex_.unlock();

        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
    }

    void App::OnUndoButtonClicked(bool fromUser, bool texturize) {
        reconstruction.Undo(fromUser, texturize);
    }

    void App::OnUndoPreviewUpdate(int frames) {
        reconstruction.PreviewChange(frames);
    }

    void App::OnPause() {
        // This runs on the UI thread. Saving or loading keeps the lock for long and the system
        // closes applications which do not respond.
        for (int i = 0; i < 200; i++) {
            if (reconstruction.render_mutex_.try_lock()) {
                PauseSession();
                recovery.Reset();
                reconstruction.render_mutex_.unlock();
                return;
            }
            usleep(10000);
        }
        pause_requested = true;
    }

    void App::PauseSession() {
        if (ar && !reconstruction.paused) {
            ar->OnPause();
            reconstruction.paused = true;
        }
    }

    void App::OnDestroy() {
        std::lock_guard<std::mutex> lock(reconstruction.render_mutex_);
        if (ar && !reconstruction.paused) ar->OnPause();
        delete ar;
        ar = nullptr;
        reconstruction.paused = true;
        ar_status = 0;
        depth_mode = 0;
        point_count = 0;
        depth_accuracy_mm = -1.0f;
        {
            std::lock_guard<std::mutex> lock(ai_frame_mutex_);
            ai_frame_rgba_.clear();
            ai_frame_w_ = 0;
            ai_frame_h_ = 0;
        }
    }

    void App::ConfigureDepthEnhancement(bool guided, bool temporal, bool aiEnabled,
                                        int bilateralRadius, int maxDepthWidth, float maxDepthMeters) {
        {
            std::lock_guard<std::mutex> lock(enhance_cfg_mutex_);
            cfg_guided_ = guided;
            cfg_temporal_ = temporal;
            cfg_ai_ = aiEnabled;
            cfg_bilateral_radius_ = std::max(1, std::min(2, bilateralRadius));
            cfg_max_depth_width_ = std::max(240, maxDepthWidth);
            cfg_max_depth_meters_ = std::max(0.5f, maxDepthMeters);
        }
        std::lock_guard<std::mutex> rlock(reconstruction.render_mutex_);
        if (ar) {
            ar->ConfigureEnhancement(guided, temporal, aiEnabled,
                                     bilateralRadius, maxDepthWidth, maxDepthMeters);
        }
    }

    bool App::GrabAiRgbFrame(int dstW, int dstH, unsigned char* outRgb) {
        if (!outRgb || dstW <= 0 || dstH <= 0) return false;
        std::lock_guard<std::mutex> lock(ai_frame_mutex_);
        if (ai_frame_rgba_.empty() || ai_frame_w_ <= 0 || ai_frame_h_ <= 0) return false;
        const unsigned char* src = ai_frame_rgba_.data();
        const int sw = ai_frame_w_;
        const int sh = ai_frame_h_;
        for (int y = 0; y < dstH; ++y) {
            const int sy = (y * sh) / dstH;
            const unsigned char* srcRow = src + static_cast<size_t>(sy) * static_cast<size_t>(sw) * 4u;
            unsigned char* dstRow = outRgb + static_cast<size_t>(y) * static_cast<size_t>(dstW) * 3u;
            for (int x = 0; x < dstW; ++x) {
                const int sx = (x * sw) / dstW;
                const unsigned char* px = srcRow + static_cast<size_t>(sx) * 4u;
                dstRow[x * 3 + 0] = px[0];
                dstRow[x * 3 + 1] = px[1];
                dstRow[x * 3 + 2] = px[2];
            }
        }
        return true;
    }

    void App::SubmitAiDepth(const float* data, int width, int height,
                            bool isInverseDepth, int backendCode, float inferenceMs) {
        if (!data || width <= 0 || height <= 0) return;
        std::lock_guard<std::mutex> lock(reconstruction.render_mutex_);
        if (ar) {
            ar->SubmitAiDepth(data, width, height, isInverseDepth, backendCode, inferenceMs);
        }
    }

    void App::Extract(std::string path, int mode) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        if (mode == -100) {
            ExporterFloorplan floorplan;
            floorplan.SetCallback(AnalyseCallback);
            floorplan.Process(reconstruction.dataset, path);
        } else if (mode == -200) {

            //get orientation
            float yaw = glm::radians(reconstruction.dataset->ReadYaw());
            float s = glm::sin(-yaw);
            float c = glm::cos(-yaw);
            glm::vec3 p, v;

            //export pointcloud
            std::vector<Mesh> mesh = reconstruction.scan.Export();
            for (Mesh& m : mesh) {
                for (unsigned int i = 0; i < m.vertices.size(); i++) {
                    p = m.vertices[i];
                    v = m.vertices[i];
                    v.x = p.x * s - p.z * c;
                    v.z = p.x * c + p.z * s;
                    m.vertices[i] = v;
                }
                m.indices.clear();
                m.MirrorZ();
                m.SwapYZ();
            }
            File3d(path, true).WriteModel(mesh);
        }
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
    }

    std::string App::GetEvent() {
        return reconstruction.GetEvent();
    }

    void App::SetEvent(std::string value) {
        reconstruction.event_mutex_.lock();
        reconstruction.texturize.SetEvent(value);
        reconstruction.event_mutex_.unlock();
    }

    bool App::Load(std::string filename) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();

        File3d io(filename, false);
        io.ReadModel(INT_MAX, reconstruction.scene.static_meshes_);
        if (io.GetType() == TYPE::PLY) {
            for (Mesh& m : reconstruction.scene.static_meshes_) {
                m.SwapYZ();
                m.MirrorZ();
            }
        }

        int count = 0;
        glm::vec3 min(9999), max(-9999);
        for (Mesh& m : reconstruction.scene.static_meshes_) {
            count += m.vertices.size();
            for (glm::vec3& v : m.vertices) {
                if (min.x > v.x) min.x = v.x;
                if (min.y > v.y) min.y = v.y;
                if (min.z > v.z) min.z = v.z;
                if (max.x < v.x) max.x = v.x;
                if (max.y < v.y) max.y = v.y;
                if (max.z < v.z) max.z = v.z;
            }
            if (io.GetType() != TYPE::PLY) {
                m.GenerateFaceNormals();
            }
        }
        lastMovex = (min.x + max.x) * 0.5f;
        lastMovez = (min.y + max.y) * 0.5f;
        lastMovey = (min.z + max.z) * 0.5f;
        lowest = min.y;
        loaded_stats_ = ComputeLoadedMeshStats(reconstruction.scene.static_meshes_);
        LOGI("Loaded model with %d vertices (%d tris)", count, loaded_stats_.triangleCount);
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
        return count > 0;
    }

    void App::Optimize(std::string filename) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        Optimizer().Process(filename);
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
    }

    bool App::Save(std::string filename) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        int count = 0;
        if (ar && ar->IsFaceMode()) {
            Mesh face = ar->GetFace();
            count = face.vertices.size();
            face.image = reconstruction.frame_image;

            std::string name = filename.substr(0, filename.size() - 4) + "_face.jpg";
            face.image->SetName(name);
            face.image->Write(name);

            reconstruction.scene.static_meshes_.clear();
            reconstruction.scene.static_meshes_.push_back(face);
            File3d(filename, true).WriteModel(reconstruction.scene.static_meshes_);
        } else {
            for (Mesh& m : reconstruction.scene.static_meshes_)
                m.Destroy();
            reconstruction.scene.static_meshes_.clear();

            reconstruction.lost = false;
            reconstruction.pose_feedback[0] = '\0';
            for (Mesh& m : reconstruction.scan.Export()) {
                m.Reindex();
                m.GenerateFaceNormals();
                reconstruction.scene.static_meshes_.push_back(m);
            }
            File3d(filename, true).WriteModel(reconstruction.scene.static_meshes_);
            for (Mesh& m : reconstruction.scene.static_meshes_)
                count += m.vertices.size();

            if (ar) ar->Clear();
            reconstruction.scan.Clear();
            for (Mesh& m : reconstruction.scene.static_meshes_)
                m.Destroy();
            reconstruction.scene.static_meshes_.clear();

            if (count > 0) {
                ExporterCSVPoses().Process(reconstruction.dataset, reconstruction.dataset->GetPath() + "/posesOBJ.csv", false);
                ExporterCSVPoses().Process(reconstruction.dataset, reconstruction.dataset->GetPath() + "/posesPLY.csv", true);
            }
        }
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
        return count != 0;
    }

    void App::SaveWithTextures(std::string filename) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        reconstruction.lost = false;
        int index = 0;
        std::vector<std::string> names;
        for (Mesh& m : reconstruction.scene.static_meshes_) {
            if (m.imageOwner) {
                std::ostringstream ss;
                ss << filename.substr(0, filename.size() - 4).c_str();
                ss << "_";
                ss << index++;
                ss << ".png";
                names.push_back(m.image->GetName());
                bool jpg = m.image->GetExtension().compare("jpg") == 0;
                if (jpg) m.image->UpsideDown();
                m.image->SetName(ss.str());
                m.image->Write(ss.str());
                if (jpg) m.image->UpsideDown();
            }
        }
        index = 0;
        File3d(filename, true).WriteModel(reconstruction.scene.static_meshes_);
        for (Mesh& m : reconstruction.scene.static_meshes_)
            if (m.imageOwner)
                m.image->SetName(names[index++]);
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
    }

    void App::SetTextureParams(int detail, int res, int count) {
        reconstruction.binder_mutex_.lock();
        reconstruction.texturize.SetTextureParams(detail, res, count);
        reconstruction.binder_mutex_.unlock();
    }

    void App::Texturize(std::string input, std::string output, bool poisson, bool twoPass) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        reconstruction.lost = false;
        reconstruction.scan.Clear();

        if (poisson) {
            if (!reconstruction.InitTexturing(input, true)) return;
            reconstruction.texturize.Process(input, false, false);
            reconstruction.texturize.SetEvent("POISSON");
            Poisson().Process(input, reconstruction.scan.Resolution());
            reconstruction.texturize.SetEvent("");
        }

        //texturize
        if (twoPass) {
            if (!reconstruction.InitTexturing(input, true)) return;
            reconstruction.texturize.Process(output, true, false);

            std::vector<int> frames;
            {
                oc::Texturize texturize;
                texturize.SetCallback(AnalyseCallback);
                texturize.Process(reconstruction.dataset, output, false);
                SetEvent("");
                for (int i : texturize.GetFrames()) {
                    frames.push_back(i);
                }
            }

            if (!reconstruction.InitTexturing(output, false)) return;
            reconstruction.texturize.ApplyFrames(reconstruction.dataset, frames);
            reconstruction.texturize.Process(output, true, poisson);
        } else {
            if (!reconstruction.InitTexturing(input, false)) return;
            reconstruction.texturize.ApplyFrames(reconstruction.dataset);
            reconstruction.texturize.Process(output, true, poisson);
        }

        //reorient
        glm::vec3 p, v;
        char buffer[1024];
        std::vector<std::string> model;
        float yaw = glm::radians(reconstruction.dataset->ReadYaw());
        float s = glm::sin(-yaw);
        float c = glm::cos(-yaw);
        FILE* file = fopen(output.c_str(), "r");
        while (true) {
            if (!fgets(buffer, 1024, file))
                break;
            std::string sbuf = buffer;
            while(!sbuf.empty() && isspace(sbuf[0])) {
                sbuf = sbuf.substr(1);
            }
            if ((sbuf[0] == 'v') && (sbuf[1] != 't')) {
                if (sbuf[1] == ' ') {
                    sscanf(sbuf.c_str(), "v %f %f %f", &p.x, &p.y, &p.z);
                } else {
                    sscanf(sbuf.c_str(), "vn %f %f %f", &p.x, &p.y, &p.z);
                }
                v.x = p.x * s - p.z * c;
                v.y = p.y;
                v.z = p.x * c + p.z * s;
                if (sbuf[1] == ' ') {
                    sprintf(buffer, "v %f %f %f\n", v.x, v.y, v.z);
                } else {
                    sprintf(buffer, "vn %f %f %f\n", v.x, v.y, v.z);
                }
                model.emplace_back(buffer);
            } else {
                model.push_back(sbuf);
            }
        }
        fclose(file);
        file = fopen(output.c_str(), "w");
        for (std::string& s : model) {
            fprintf(file, "%s", s.c_str());
        }
        fclose(file);

        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
    }

    float App::GetDistance(float x1, float y1, float x2, float y2) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        glm::mat4 matrix = reconstruction.scene.renderer->camera.projection * reconstruction.scene.renderer->camera.GetView();
        glm::vec3 a = selector.Transform(reconstruction.scene.static_meshes_, matrix, x1, y1);
        glm::vec3 b = selector.Transform(reconstruction.scene.static_meshes_, matrix, x2, y2);
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
        return glm::length(a - b);
    }

    float App::GetFloorLevel(float x, float y, float z) {
        reconstruction.binder_mutex_.lock();
        reconstruction.render_mutex_.lock();
        float output = float(INT_MAX);
        glm::vec3 p = glm::vec3(x, z, y);
        for (unsigned int i = 0; i < reconstruction.scene.static_meshes_.size(); i++) {
            float value = reconstruction.scene.static_meshes_[i].GetFloorLevel(p);
            if (value < float(INT_MIN + 1000))
                continue;
            if (output > value)
                output = value;
        }
        if (output > float(INT_MAX - 1000))
            output = float(INT_MIN);
        reconstruction.render_mutex_.unlock();
        reconstruction.binder_mutex_.unlock();
        return output;
    }

    void App::Backup() {
        EditorBackup backup;
        for (Mesh& m : reconstruction.scene.static_meshes_) {
            backup.mesh.push_back(m);
        }
        backups.push_back(backup);
        if (backups.size() > 3) {
            backups.erase(backups.begin());
        }
    }

    void App::Restore() {
        reconstruction.render_mutex_.lock();
        if (!backups.empty()) {
            int index = backups.size() - 1;
            reconstruction.scene.static_meshes_.clear();
            for (Mesh& m : backups[index].mesh) {
                reconstruction.scene.static_meshes_.push_back(m);
            }
            backups.erase(backups.begin() + index);
        }
        reconstruction.render_mutex_.unlock();
    }

    void App::ApplyEffect(Effector::Effect effect, float value, int axis) {
        reconstruction.render_mutex_.lock();
        if (effect == Effector::CLONE)
            Backup();
        if (effect == Effector::DELETE)
            Backup();
        if (effect == Effector::MOVE)
            Backup();
        if (effect == Effector::ROTATE)
            Backup();
        if (effect == Effector::SCALE)
            Backup();
        editor.ApplyEffect(reconstruction.scene.static_meshes_, effect, value, axis);
        reconstruction.scene.vertex = reconstruction.scene.TexturedVertexShader();
        reconstruction.scene.fragment = reconstruction.scene.TexturedFragmentShader();
        reconstruction.render_mutex_.unlock();
    }

    void App::PreviewEffect(Effector::Effect effect, float value, int axis) {
        reconstruction.render_mutex_.lock();
        std::string vs = reconstruction.scene.TexturedVertexShader();
        std::string fs = reconstruction.scene.TexturedFragmentShader();
        editor.PreviewEffect(vs, fs, effect, axis);
        reconstruction.scene.vertex = vs;
        reconstruction.scene.fragment = fs;
        reconstruction.scene.uniform = value / 255.0f;
        reconstruction.render_mutex_.unlock();
    }

    void App::SetPoseRefinement(bool on) {
        cfg_pose_refine_.store(on, std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(reconstruction.render_mutex_);
        if (ar) ar->SetPoseRefinement(on);
    }

    void App::SetRenderMode(int mode) {
        std::lock_guard<std::mutex> lock(reconstruction.render_mutex_);
        const int clamped = std::max(0, std::min(3, mode));
        reconstruction.scene.renderMode = clamped;
        reconstruction.scene.showNormals = (clamped == 3);
    }

    bool App::ExportModel(std::string inputPath, std::string outputPath, int format) {
        return ExportModelFile(inputPath, outputPath, format);
    }

    ExportMeshStats App::GetModelStats() {
        std::lock_guard<std::mutex> lock(reconstruction.render_mutex_);
        return loaded_stats_;
    }

    void App::ShowNormals(bool on) {
        reconstruction.scene.showNormals = on;
        reconstruction.scene.renderMode = on ? 3 : 0;
    }

    void App::ApplySelection(float x, float y, bool triangle) {
        reconstruction.render_mutex_.lock();
        glm::mat4 matrix = reconstruction.scene.renderer->camera.projection * reconstruction.scene.renderer->camera.GetView();
        Backup();
        if (triangle)
          selector.SelectTriangle(reconstruction.scene.static_meshes_, matrix, x, y);
        else
          selector.SelectObject(reconstruction.scene.static_meshes_, matrix, x, y);
        glm::vec3 center = selector.GetCenter(reconstruction.scene.static_meshes_);
        editor.SetCenter(center);
        reconstruction.scene.uniformPos = center;
        reconstruction.render_mutex_.unlock();
    }

    void App::CompleteSelection(bool inverse) {
        reconstruction.render_mutex_.lock();
        Backup();
        selector.CompleteSelection(reconstruction.scene.static_meshes_, inverse);
        glm::vec3 center = selector.GetCenter(reconstruction.scene.static_meshes_);
        editor.SetCenter(center);
        reconstruction.scene.uniformPos = center;
        reconstruction.scene.UpdateSelected(false);
        reconstruction.render_mutex_.unlock();
    }

    void App::MultSelection(bool increase) {
        reconstruction.render_mutex_.lock();
        Backup();
        if (increase)
            selector.IncreaseSelection(reconstruction.scene.static_meshes_);
        else
            selector.DecreaseSelection(reconstruction.scene.static_meshes_);
        glm::vec3 center = selector.GetCenter(reconstruction.scene.static_meshes_);
        editor.SetCenter(center);
        reconstruction.scene.uniformPos = center;
        reconstruction.render_mutex_.unlock();
    }

    void App::CircleSelection(float x, float y, float radius, bool invert) {
        reconstruction.render_mutex_.lock();
        Backup();
        glm::mat4 matrix = reconstruction.scene.renderer->camera.projection * reconstruction.scene.renderer->camera.GetView();
        selector.SelectCircle(reconstruction.scene.static_meshes_, matrix, x, y, radius, invert);
        glm::vec3 center = selector.GetCenter(reconstruction.scene.static_meshes_);
        editor.SetCenter(center);
        reconstruction.scene.uniformPos = center;
        reconstruction.render_mutex_.unlock();
    }

    void App::RectSelection(float x1, float y1, float x2, float y2, bool invert) {
        reconstruction.render_mutex_.lock();
        Backup();
        glm::mat4 matrix = reconstruction.scene.renderer->camera.projection * reconstruction.scene.renderer->camera.GetView();
        selector.SelectRect(reconstruction.scene.static_meshes_, matrix, x1, y1, x2, y2, invert);
        glm::vec3 center = selector.GetCenter(reconstruction.scene.static_meshes_);
        editor.SetCenter(center);
        reconstruction.scene.uniformPos = center;
        reconstruction.render_mutex_.unlock();
    }

    void App::SetView(float p, float y, float mx, float my, float mz, float o, bool g) {
        orbit = o;
        pitch = p;
        yaw = y;
        gyro = g;
        movex = mx;
        movey = my;
        movez = mz;
        editor.SetPitch(pitch);
        reconstruction.scene.uniformPitch = pitch;
    }

    bool App::AnimFinished() {
        reconstruction.render_mutex_.lock();
        bool output = (fabs(lastPitch - pitch) < 0.01f) && (fabs(lastYaw - yaw) < 0.01f);
        reconstruction.render_mutex_.unlock();
        return output;
    }

    bool App::DidARJump() {
        bool output = reconstruction.jumped;
        reconstruction.jumped = false;
        return output;
    }

    float App::GetView(int axis) {
        reconstruction.render_mutex_.lock();
        float output = 0;
        if (axis == 0) output = lastMovex;
        if (axis == 1) output = lastMovey;
        if (axis == 2) output = lastMovez;
        reconstruction.render_mutex_.unlock();
        return output;
    }

    int App::GetScanSize() {
        reconstruction.render_mutex_.lock();
        int size = reconstruction.scan.Data().size();
        reconstruction.render_mutex_.unlock();
        return size;
    }

    void App::SetPhotoMode(bool on) {
        reconstruction.SetPhotoMode(on);
    }
}

std::string jbyteArray2string(JNIEnv* env, jbyteArray data)
{
    jbyte *jch = env->GetByteArrayElements( data, 0 );
    int size = env->GetArrayLength( data );
    std::string output;
    for( int i = 0; i < size; i++ )
        output.push_back( (unsigned char)jch[i] );

    env->ReleaseByteArrayElements(data,jch,0);

    return output;
}

#ifdef __cplusplus
extern "C" {
#endif

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onARServiceConnected(JNIEnv* env, jclass, jobject context,
        jdouble res, jdouble dmin, jdouble dmax, jint noise, jboolean holesFilling, jboolean poseCorr,
        jboolean distortion, jboolean offset, jboolean flashlight, jint mode, jboolean clearing,
        jboolean floorAssist, jbyteArray dataset) {
    return app.OnARServiceConnected(env, context, res, dmin, dmax, noise, holesFilling, poseCorr,
                                    distortion, offset, flashlight, mode, clearing, floorAssist, jbyteArray2string(env, dataset));
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getARStatus(JNIEnv*, jclass) {
    return app.GetARStatus();
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getDepthMode(JNIEnv*, jclass) {
    return app.GetDepthMode();
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getPointCount(JNIEnv*, jclass) {
    return app.GetPointCount();
}

JNIEXPORT jfloat JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getDepthAccuracyMm(JNIEnv*, jclass) {
    return app.GetDepthAccuracyMm();
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getLightCondition(JNIEnv*, jclass) {
    return app.GetLightCondition();
}

JNIEXPORT jfloat JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getAiGamma(JNIEnv*, jclass) {
    return app.GetAiGamma();
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getTrackingQuality(JNIEnv*, jclass) {
    return app.GetTrackingQuality();
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getTrackingState(JNIEnv*, jclass) {
    return app.GetTrackingState();
}

JNIEXPORT jfloat JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getDriftMm(JNIEnv*, jclass) {
    return app.GetDriftMm();
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_setPoseRefinement(JNIEnv*, jclass, jboolean on) {
    app.SetPoseRefinement(on);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_setLowLightCamera(JNIEnv*, jclass, jboolean on) {
    app.SetLowLightCamera(on);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_setRenderMode(JNIEnv*, jclass, jint mode) {
    app.SetRenderMode(mode);
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_exportModel(
        JNIEnv* env, jclass, jbyteArray inputPath, jbyteArray outputPath, jint format) {
    return (jboolean) app.ExportModel(jbyteArray2string(env, inputPath),
                                      jbyteArray2string(env, outputPath),
                                      format);
}

JNIEXPORT jfloatArray JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getModelStats(JNIEnv* env, jclass) {
    const oc::ExportMeshStats stats = app.GetModelStats();
    jfloat values[7] = {
        static_cast<float>(stats.vertexCount),
        static_cast<float>(stats.triangleCount),
        static_cast<float>(stats.submeshCount),
        stats.sizeX,
        stats.sizeY,
        stats.sizeZ,
        stats.surfaceAreaSqM
    };
    jfloatArray out = env->NewFloatArray(7);
    if (out) {
        env->SetFloatArrayRegion(out, 0, 7, values);
    }
    return out;
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_configureDepthEnhancement(
        JNIEnv*, jclass, jboolean guided, jboolean temporal, jboolean aiEnabled,
        jint bilateralRadius, jint maxDepthWidth, jfloat maxDepthMeters) {
    app.ConfigureDepthEnhancement(guided, temporal, aiEnabled,
                                  bilateralRadius, maxDepthWidth, maxDepthMeters);
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_grabAiRgbFrame(
        JNIEnv* env, jclass, jint width, jint height, jbyteArray outRgb) {
    if (!outRgb || width <= 0 || height <= 0) return JNI_FALSE;
    const jsize needed = static_cast<jsize>(static_cast<int64_t>(width) * height * 3);
    if (needed <= 0 || env->GetArrayLength(outRgb) < needed) return JNI_FALSE;
    std::vector<unsigned char> buf(static_cast<size_t>(needed));
    if (!app.GrabAiRgbFrame(width, height, buf.data())) return JNI_FALSE;
    env->SetByteArrayRegion(outRgb, 0, needed, reinterpret_cast<const jbyte*>(buf.data()));
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_submitAiDepth(
        JNIEnv* env, jclass, jfloatArray depth, jint width, jint height,
        jboolean inverseDepth, jint backendCode, jfloat inferenceMs) {
    if (!depth || width <= 0 || height <= 0) return;
    const jsize needed = static_cast<jsize>(static_cast<int64_t>(width) * height);
    if (needed <= 0 || env->GetArrayLength(depth) < needed) return;
    jfloat* ptr = env->GetFloatArrayElements(depth, nullptr);
    if (!ptr) return;
    app.SubmitAiDepth(ptr, width, height, inverseDepth, backendCode, inferenceMs);
    env->ReleaseFloatArrayElements(depth, ptr, JNI_ABORT);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onGlContextCreated(JNIEnv*, jclass) {
    app.OnGlContextCreated();
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onGlSurfaceChanged(
    JNIEnv*, jclass, jint width, jint height, jboolean fullhd, jint rotation) {
  app.OnSurfaceChanged(width, height, fullhd, rotation);
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onGlSurfaceDrawFrame(JNIEnv*, jclass, jboolean facemode, jfloat yaw, jint viewmode, jboolean anchors, jboolean grid, jboolean smooth) {
  return app.OnDrawFrame(facemode, yaw, viewmode, anchors, grid, smooth);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onToggleButtonClicked(
    JNIEnv*, jclass, jboolean t3dr_is_running) {
  app.OnToggleButtonClicked(t3dr_is_running);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onClearButtonClicked(JNIEnv*, jclass) {
    app.OnClearButtonClicked();
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onUndoButtonClicked(JNIEnv*, jclass, jboolean fromUser, jboolean texturize) {
    app.OnUndoButtonClicked(fromUser, texturize);
}


JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onUndoPreviewUpdate(JNIEnv *env, jclass clazz, jint frames) {
    app.OnUndoPreviewUpdate(frames);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onPause(JNIEnv*, jclass) {
    app.OnPause();
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_onDestroy(JNIEnv*, jclass) {
    app.OnDestroy();
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_extract(JNIEnv* env, jclass, jbyteArray path, jint mode) {
    app.Extract(jbyteArray2string(env, path), mode);
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_load(JNIEnv* env, jclass, jbyteArray name) {
    return app.Load(jbyteArray2string(env, name));
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_optimize(JNIEnv* env, jclass, jbyteArray name) {
    app.Optimize(jbyteArray2string(env, name));
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_save(JNIEnv* env, jclass, jbyteArray name) {
    return (jboolean)app.Save(jbyteArray2string(env, name));
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_saveWithTextures(JNIEnv* env, jclass, jbyteArray name) {
    app.SaveWithTextures(jbyteArray2string(env, name));
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_setTextureParams(JNIEnv*, jclass, jint detail,jint res, jint count) {
    app.SetTextureParams(detail, res, count);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_texturize(JNIEnv* env, jclass, jbyteArray input, jbyteArray output, jboolean poisson, jboolean twoPass) {
  app.Texturize(jbyteArray2string(env, input), jbyteArray2string(env, output), poisson, twoPass);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_setView(JNIEnv*, jclass, jfloat pitch, jfloat yaw,
                                                         jfloat x, jfloat y, jfloat z, jfloat o,
                                                         jboolean gyro) {
  app.SetView(pitch, yaw, x, y, z, o, gyro);
}

extern "C"
JNIEXPORT jfloat JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getDistance(JNIEnv*, jclass, jfloat x1,
                                                       jfloat y1, jfloat x2, jfloat y2) {
    return app.GetDistance(x1, y1, x2, y2);
}

JNIEXPORT jfloat JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getFloorLevel(JNIEnv*, jclass, jfloat x, jfloat y, jfloat z) {
    return app.GetFloorLevel(x, y, z);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_restore(JNIEnv*, jclass) {
    app.Restore();
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_applyEffect(JNIEnv*, jclass, jint effect, jfloat value, jint axis) {
    app.ApplyEffect((oc::Effector::Effect) effect, value, axis);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_previewEffect(JNIEnv*, jclass, jint effect, jfloat value, jint axis) {
    app.PreviewEffect((oc::Effector::Effect) effect, value, axis);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_applySelect(JNIEnv*, jclass, jfloat x, jfloat y, jboolean triangle) {
    app.ApplySelection(x, y, triangle);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_completeSelection(JNIEnv*, jclass, jboolean inverse) {
    app.CompleteSelection(inverse);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_multSelection(JNIEnv*, jclass, jboolean increase) {
    app.MultSelection(increase);
}

extern "C"
JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_circleSelection(JNIEnv*, jclass, jfloat x, jfloat y,
                                                           jfloat radius, jboolean invert) {
    app.CircleSelection(x, y, radius, invert);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_rectSelection(JNIEnv*, jclass, jfloat x1, jfloat y1,
                                                         jfloat x2, jfloat y2, jboolean invert) {
    app.RectSelection(x1, y1, x2, y2, invert);
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_showNormals(JNIEnv*, jclass, jboolean on) {
    app.ShowNormals(on);
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_animFinished(JNIEnv*, jclass) {
    return (jboolean) app.AnimFinished();
}

JNIEXPORT jboolean JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_didARjump(JNIEnv*, jclass) {
    return (jboolean) app.DidARJump();
}

JNIEXPORT jfloat JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getView(JNIEnv*, jclass, jint axis) {
    return app.GetView(axis);
}

JNIEXPORT jbyteArray JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getEvent(JNIEnv* env, jclass) {
  std::string message = app.GetEvent();
  int byteCount = (int) message.length();
  const jbyte* pNativeMessage = reinterpret_cast<const jbyte*>(message.c_str());
  jbyteArray bytes = env->NewByteArray(byteCount);
  env->SetByteArrayRegion(bytes, 0, byteCount, pNativeMessage);
  return bytes;
}

JNIEXPORT void JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_setPhotoMode(JNIEnv *env, jclass clazz, jboolean on) {
    app.SetPhotoMode(on);
}

JNIEXPORT jint JNICALL
Java_com_lvonasek_arcore3dscanner_main_JNI_getScanSize(JNIEnv *env, jclass clazz) {
    return app.GetScanSize();
}

#ifdef __cplusplus
}
#endif
