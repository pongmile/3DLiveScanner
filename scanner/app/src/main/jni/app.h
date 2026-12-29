#ifndef APP_H
#define APP_H

#include <atomic>
#include <jni.h>
#include <string>

#include <arcore/session_recovery.h>
#include <editor/effector.h>
#include <editor/selector.h>
#include <thread/reconstr.h>

namespace oc {

    struct EditorBackup {
        std::vector<Mesh> mesh;
    };

    class App {
    public:
        App();
        bool OnARServiceConnected(JNIEnv *env, jobject context, double res, double dmin,
                                  double dmax, int noise, bool holesFilling, bool poseCorrection,
                                  bool distortion, bool offset, bool flashlight, int mode,
                                  bool clearing, bool floorAssist, std::string dataset);
        int GetARStatus() const { return ar_status; }
        int GetDepthMode() const { return depth_mode; }
        int GetPointCount() const { return point_count; }
        void OnGlContextCreated();
        void OnSurfaceChanged(int width, int height, bool fullhd, int rotation);
        bool OnDrawFrame(bool facemode, float compassYaw, int viewmode, bool anchors, bool grid, bool smooth);
        bool OnDrawScan(glm::vec3 pos, bool zoomable);
        void OnToggleButtonClicked(bool t3dr_is_running);
        void OnClearButtonClicked();
        void OnUndoButtonClicked(bool fromUser, bool texturize);
        void OnUndoPreviewUpdate(int frames);
        void OnPause();
        void OnDestroy();

        void Extract(std::string path, int mode);
        bool Load(std::string filename);
        void Optimize(std::string filename);
        bool Save(std::string filename);
        void SaveWithTextures(std::string filename);
        void SetTextureParams(int detail, int res, int count);
        void Texturize(std::string input, std::string output, bool poisson, bool twoPass);

        bool AnimFinished();
        bool DidARJump();
        float GetView(int axis);
        float GetDistance(float x1, float y1, float x2, float y2);
        float GetFloorLevel(float x, float y, float z);
        void SetView(float p, float y, float mx, float my, float mz, float o, bool g);
        std::string GetEvent();
        void SetEvent(std::string value);
        void SetPhotoMode(bool on);
        int GetScanSize();

        void Backup();
        void Restore();
        void ApplyEffect(Effector::Effect effect, float value, int axis);
        void PreviewEffect(Effector::Effect effect, float value, int axis);
        void ShowNormals(bool on);

        void ApplySelection(float x, float y, bool triangle);
        void CompleteSelection(bool inverse);
        void MultSelection(bool increase);
        void CircleSelection(float x, float y, float radius, bool invert);
        void RectSelection(float x1, float y1, float x2, float y2, bool invert);

    private:
        void PauseSession();

        //objects
        ARCoreService* ar;
        std::atomic<int> ar_status{0};
        std::atomic<int> depth_mode{0};
        std::atomic<int> point_count{0};
        std::atomic<bool> pause_requested{false};
        SessionRecovery recovery;
        double depth_seen = 0;
        Reconstruction reconstruction;
        Effector editor;
        Selector selector;
        std::vector<EditorBackup> backups;
        //status
        bool gyro, oriented;
        //transform
        float movex, lastMovex;
        float movey, lastMovey;
        float movez, lastMovez;
        float orbit, lastOrbit;
        float pitch, lastPitch;
        float yaw, lastYaw;
        float lowest;
    };
}

#endif
