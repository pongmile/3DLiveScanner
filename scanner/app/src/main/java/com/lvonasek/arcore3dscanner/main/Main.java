package com.lvonasek.arcore3dscanner.main;

import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.Configuration;
import android.graphics.Color;
import android.location.Location;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.preference.PreferenceManager;
import android.util.Log;
import android.view.Display;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.ImageButton;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RelativeLayout;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import androidx.core.content.FileProvider;


import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.ai.AiModelManager;
import com.lvonasek.arcore3dscanner.ai.DeviceProfile;
import com.lvonasek.arcore3dscanner.ai.LocalDepthEngine;
import com.lvonasek.arcore3dscanner.ai.PowerGovernor;
import com.lvonasek.arcore3dscanner.sketchfab.OAuth;
import com.lvonasek.arcore3dscanner.ui.AbstractActivity;
import com.lvonasek.arcore3dscanner.ui.CommonDialogs;
import com.lvonasek.arcore3dscanner.ui.ScanCompleteDialog;
import com.lvonasek.arcore3dscanner.ui.ScanPreset;
import com.lvonasek.arcore3dscanner.ui.Service;
import com.lvonasek.gles.GLESSurfaceView;
import com.lvonasek.record.Recorder;
import com.lvonasek.utils.Compass;
import com.lvonasek.utils.Compatibility;
import com.lvonasek.utils.GPS;
import com.lvonasek.arcore3dscanner.BuildConfig;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.Locale;

import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

public class Main extends AbstractActivity implements View.OnClickListener,
        GLESSurfaceView.Renderer, View.OnTouchListener {

  public static final String EXTRA_JUST_FINISHED = "JUST_FINISHED";
  private static final int REQ_EXPORT_SAF = 4102;

  private DistanceMeasuring mDistance;
  private GPS mGPS;
  private ProgressBar mProgress;
  private GLESSurfaceView mGLView;
  private String mToLoad, mToPostprocess, mOpenedFile;
  private boolean m3drRunning = false;

  private FrameLayout mHandMotionView;
  private LinearLayout mLayoutQuickMenu;
  private LinearLayout mLayoutRec;
  private LinearLayout mLayoutUndo;
  private LinearLayout mLayoutView;
  private LinearLayout mLayoutWait;
  private ImageButton mViewButton;
  private ImageButton mToggleButton;
  private ImageButton mUndoButton;
  private Button mEditorButton;
  private Button mThumbnailButton;
  private LinearLayout mLayoutViewerBar;
  private TextView mViewerStats;
  private Button mRenderModeButton;
  private int mRenderMode = 0;
  private boolean mJustFinished = false;
  private ExportFormat mPendingExportFormat = null;
  private final Handler mPowerHandler = new Handler(Looper.getMainLooper());
  private DeviceProfile mDeviceProfile;
  private boolean mUserEnhance = true;
  private boolean mUserPoseRefine = true;
  private boolean mUserAiReady = false;
  private float mMaxDepthMeters = 4.5f;
  private PowerGovernor.PowerModePref mPowerPref = PowerGovernor.PowerModePref.AUTO;
  private final Runnable mPowerTick = new Runnable() {
    @Override
    public void run() {
      if (isDestroyed() || isFinishing() || mCameraControl == null || mCameraControl.isViewMode() || !mARBinded) {
        return;
      }
      applyPowerPolicy();
      mPowerHandler.postDelayed(this, 3000);
    }
  };
  private float mRes = 0.02f;
  private int mViewCamera = 0;

  private RelativeLayout mLayoutEditor;
  private ArrayList<Button> mEditorAction;
  private CheckBox mEditorDeselect;
  private TextView mEditorMsg;
  private SeekBar mEditorSeek;
  private Editor mEditor;
  private Indicators mIndicators;
  private CameraControl mCameraControl;
  private final LocalDepthEngine mLocalDepthEngine = new LocalDepthEngine();

  // AR Service connection.
  boolean mInitialised = false;
  boolean mARBinded = false;
  private volatile boolean processing;
  private volatile boolean failed;
  private int rotation = -1;
  private int surfaceWidth, surfaceHeight;
  private boolean geometryChanged;
  private static int glGeneration;
  private boolean fullHd;
  boolean mRestoreViewOnResume = false;
  long mLastClick = 0;
  float mLastClickX = 0;
  float mLastClickY = 0;
  boolean mAnchors = false;
  boolean mLongClick = false;
  boolean mSelection = false;
  boolean mShowGrid = false;
  boolean mPhotoMode = false;
  boolean mRecording = false;
  float mCameraRecordYaw = 0;

  int getARMode() {
    int mode = getBackend(this) * 3; //0 = GOOGLE_SFM, 3 = HUAWEI_SFM
    if (isFaceModeOn(this)) {
      mCameraControl.updateView(CameraControl.ViewMode.FACE);
      if (Compatibility.shouldUseHuawei(this))
        mode = 5; //HUAWEI_FACE
      else
        mode = 2; //GOOGLE_FACE
    }
    else if (isTofOn(this))
      mode++; //1 = GOOGLE_TOF, 4 = HUAWEI_TOF

    //HUAWEI_SFM
    if (mode == 3) {
      if (Compatibility.isARCoreSupportedAndUpToDate(this)) {
        mode = 0; //GOOGLE_SFM
      }
    }
    //GOOGLE_SFM
    if (mode == 0) {
      if (!Compatibility.isGoogleDepthSupported(this)) {
        mRes *= 1.5f;
      }
    }
    return mode;
  }

  void bindAR() {
    int mode = getARMode();
    if (!isFaceModeOn(this)) {
      runOnUiThread(() -> mViewButton.setVisibility(View.VISIBLE));
    }

    boolean texturize = (mToPostprocess != null) || (Math.abs(Service.getRunning(this)) == Service.SERVICE_SAVE);
    double res = mRes, dmin = 0.01f, dmax = 7;
    mCameraControl.setOffset(0);
    if (mRes > 0.0099f) {
      mCameraControl.setOffset(mRes * 100);
    }
    //change resolution for HUAWEI_SFM
    if (mode == 3) { res *= 2.0f; }

    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    mAnchors      = pref.getBoolean(getString(R.string.pref_anchor), false);
    int noise     = Integer.parseInt(pref.getString(getString(R.string.pref_noise), "9"));
    boolean analy = pref.getBoolean(getString(R.string.pref_subset), false);
    boolean clear = pref.getBoolean(getString(R.string.pref_clear), true);
    boolean floor = pref.getBoolean(getString(R.string.pref_floor), true) && !isFaceModeOn(this) && !texturize;
    boolean enhance = pref.getBoolean(getString(R.string.pref_depth_enhance), true) && !isFaceModeOn(this) && !texturize;
    boolean poseRefine = pref.getBoolean(getString(R.string.pref_pose_refine), true) && !isFaceModeOn(this) && !texturize;
    boolean lowLight = pref.getBoolean(getString(R.string.pref_low_light), false) && !isFaceModeOn(this) && !texturize;
    mPowerPref = PowerGovernor.PowerModePref.fromString(
        pref.getString(getString(R.string.pref_power_mode), "auto"));
    String aiDepthPref = pref.getString(getString(R.string.pref_ai_depth), AiModelManager.PREF_MODE_AUTO);
    DeviceProfile profile = DeviceProfile.detect(this);
    mDeviceProfile = profile;
    AiModelManager.ModelSpec activeAiModel = (!isFaceModeOn(this) && !texturize)
        ? AiModelManager.resolveActiveModel(this, aiDepthPref, profile) : null;
    boolean aiActive = activeAiModel != null;
    mUserEnhance = enhance;
    mUserPoseRefine = poseRefine;
    mUserAiReady = aiActive;
    dmax = Integer.parseInt(pref.getString(getString(R.string.pref_limit), "4"));
    mMaxDepthMeters = (float) Math.max(1.0, Math.min(8.0, dmax));
    PowerGovernor.Decision powerDecision = PowerGovernor.evaluate(
        profile, PowerGovernor.sample(this), mPowerPref, mUserEnhance, mUserAiReady);
    boolean disto = false;
    boolean poses = pref.getBoolean(getString(R.string.pref_slow), false);
    boolean offst = pref.getBoolean(getString(R.string.pref_offset), true) && !poses;
    boolean holes = mode == 3; // HUAWEI_SFM
    boolean flash = pref.getBoolean(getString(R.string.pref_flash), false) && !isFaceModeOn(this) && !texturize;
    boolean poiss = pref.getBoolean(getString(R.string.pref_poisson), false);

    if (!texturize && pref.getBoolean(getString(R.string.pref_gps), false)) {
      mGPS = new GPS();
      mGPS.start(this, 100);
    }

    if (texturize) {
      m3drRunning = false;
    } else if (!isFaceModeOn(this)) {
      m3drRunning = true;
      File scratch = getTempPath();
      if (new File(scratch, "state.txt").length() > 0) {
        File recovered = new File(getPath(false), "Recovered_" + System.currentTimeMillis() + Exporter.EXT_DATASET);
        if (!scratch.renameTo(recovered)) {
          showFailure(R.string.scan_failed);
          return;
        }
      } else {
        deleteRecursive(scratch);
      }
      if (!getTempPath().canWrite()) {
        showFailure(R.string.scan_failed);
        return;
      }
    }

    int decimation = Integer.parseInt(pref.getString(getString(R.string.pref_decimation), "1"));
    ActivityManager actManager = (ActivityManager) getSystemService(Context.ACTIVITY_SERVICE);
    ActivityManager.MemoryInfo memInfo = new ActivityManager.MemoryInfo();
    actManager.getMemoryInfo(memInfo);
    int MB = (int) (memInfo.totalMem / 1048576L);
    String texturesPref = pref.getString(getString(R.string.pref_textures), "4");
    int texture_max = ScanPreset.recommendedMaxTextures(MB, texturesPref);
    int texture_res = ScanPreset.recommendedTextureResolution(MB, texturesPref);

    String t = mToPostprocess != null ? mToPostprocess : getTempPath().getAbsolutePath();
    JNI.motionTrackingMessages = !isFaceModeOn(this);
    JNI.setTextureParams(decimation, texture_res, texture_max);
    JNI.setLowLightCamera(lowLight);
    JNI.setPoseRefinement(poseRefine && powerDecision.tier != PowerGovernor.PowerTier.CRITICAL_PROTECT);
    JNI.configureDepthEnhancement(
        powerDecision.guidedEnabled,
        powerDecision.temporalEnabled,
        powerDecision.aiEnabled,
        powerDecision.bilateralRadius,
        powerDecision.maxDepthWidth,
        mMaxDepthMeters);
    if (!JNI.onARServiceConnected(this, res, dmin, dmax, noise, holes, poses, disto, offst,
                              flash, mode, clear, floor, t.getBytes())) {
      int status = JNI.getARStatus();
      Log.e(TAG, "Session setup failed: " + status);
      showFailure(status == 0 ? R.string.scan_failed : R.string.scan_unavailable);
      return;
    }
    if (aiActive && m3drRunning) {
      File modelFile = AiModelManager.getModelFile(this, activeAiModel.id);
      mLocalDepthEngine.start(this, profile, activeAiModel, modelFile);
      mLocalDepthEngine.setIntervalMs(powerDecision.aiIntervalMs);
      mLocalDepthEngine.setPaused(!powerDecision.aiEnabled);
    } else {
      mLocalDepthEngine.stop();
    }
    mPowerHandler.removeCallbacks(mPowerTick);
    if (m3drRunning) {
      mPowerHandler.postDelayed(mPowerTick, 3000);
    }
    JNI.onToggleButtonClicked(m3drRunning);
    mCameraControl.updateView();
    final File input = new File(Service.getLink(Main.this));
    final File obj = new File(getTempPath(), System.currentTimeMillis() + Exporter.EXT_OBJ);

    if (m3drRunning) {
      runOnUiThread(() -> mHandMotionView.setVisibility(View.VISIBLE));
    }

    if (texturize) {
      String export = pref.getString(getString(com.lvonasek.arcore3dscanner.R.string.pref_mode), "realtime");
      processing = true;
      Service.process(getString(R.string.postprocessing), Service.SERVICE_POSTPROCESS,
              Main.this, () -> {
                stopForProcessing();

                JNI.motionTrackingMessages = false;
                if (export.compareTo("exp_floorplan") == 0) {
                  String path = mToPostprocess + "/";
                  JNI.extract(path.getBytes(), Exporter.EXPORT_TYPE_FLOORPLAN);
                  Service.finish(path + "floorplan.obj");
                } else if (export.compareTo("exp_pointcloud") == 0) {
                  if (mToPostprocess != null) {
                    JNI.onUndoButtonClicked(false, true);
                  }
                  String path = mToPostprocess + "/";
                  JNI.extract((path + "pointcloud.ply").getBytes(), Exporter.EXPORT_TYPE_POINTCLOUD);
                  Service.finish(path + "pointcloud.ply");
                } else {
                  if (mToPostprocess != null) {
                    JNI.onUndoButtonClicked(false, false);
                  }

                  File i = input;
                  File o = obj;
                  if (mToPostprocess != null) {
                    i = new File(mToPostprocess, "model" + Exporter.EXT_OBJ);
                    o = new File(mToPostprocess, System.currentTimeMillis() + Exporter.EXT_OBJ);
                    if (!JNI.save(i.getAbsolutePath().getBytes())) {
                      Service.fail(Main.this);
                      return;
                    }
                  }
                  JNI.texturize(i.getAbsolutePath().getBytes(), o.getAbsolutePath().getBytes(), poiss, analy);
                  Service.finish(o.getAbsolutePath());
                }
              });
    } else {
      Main.this.runOnUiThread(() -> mProgress.setVisibility(View.GONE));
    }
    mInitialised = true;
  }

  @Override
  protected void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);
    setContentView(R.layout.activity_main);
    registerBackHandler();

    // Setup UI elements and listeners.
    mHandMotionView = findViewById(R.id.ar_hand_layout);
    mLayoutQuickMenu = findViewById(R.id.layout_quickmenu);
    mLayoutRec = findViewById(R.id.layout_rec);
    mLayoutUndo = findViewById(R.id.layout_undo);
    mLayoutView = findViewById(R.id.layout_view);
    mLayoutWait = findViewById(R.id.layout_wait);
    findViewById(R.id.clear_button).setOnClickListener(this);
    findViewById(R.id.save_button).setOnClickListener(this);
    mViewButton = findViewById(R.id.view_button);
    mViewButton.setVisibility(View.GONE);
    mViewButton.setOnClickListener(this);
    mToggleButton = findViewById(R.id.toggle_button);
    mToggleButton.setOnClickListener(this);
    mUndoButton = findViewById(R.id.undo_button);
    mUndoButton.setOnClickListener(this);
    findViewById(R.id.undo_apply).setOnClickListener(this);
    findViewById(R.id.undo_cancel).setOnClickListener(this);
    findViewById(R.id.undo_back).setOnClickListener(this);
    findViewById(R.id.undo_back_fast).setOnClickListener(this);
    findViewById(R.id.undo_fwd).setOnClickListener(this);
    findViewById(R.id.undo_fwd_fast).setOnClickListener(this);

    if (isFaceModeOn(this)) {
      findViewById(R.id.clear_button).setVisibility(View.GONE);
      findViewById(R.id.view_button).setVisibility(View.GONE);
      mToggleButton.setVisibility(View.GONE);
      mUndoButton.setVisibility(View.GONE);
    }

    CheckBox photoMode = findViewById(R.id.photo_mode);
    photoMode.setOnCheckedChangeListener((buttonView, isChecked) -> {
      mPhotoMode = isChecked;
      m3drRunning = false;
      mToggleButton.setImageResource(isChecked ? R.drawable.ic_capture : R.drawable.ic_record);
      JNI.setPhotoMode(isChecked);
    });
    CheckBox showNormals = findViewById(R.id.show_normals);
    showNormals.setOnCheckedChangeListener((buttonView, isChecked) -> mEditor.swapNormals());

    // Buttons and record info
    mEditorButton = findViewById(R.id.editor_button);
    mThumbnailButton = findViewById(R.id.thumbnail_button);
    mLayoutViewerBar = findViewById(R.id.layout_viewer_bar);
    mViewerStats = findViewById(R.id.viewer_stats);
    mRenderModeButton = findViewById(R.id.render_mode_button);
    mJustFinished = getIntent().getBooleanExtra(EXTRA_JUST_FINISHED, false);

    // Editor
    mLayoutEditor = findViewById(R.id.layout_editor);
    mEditorDeselect = findViewById(R.id.editorDeselect);
    mEditorMsg = findViewById(R.id.editorMsg);
    mEditorSeek = findViewById(R.id.editorSeek);
    mEditorAction = new ArrayList<>();
    mEditorAction.add(findViewById(R.id.editor0));
    mEditorAction.add(findViewById(R.id.editor1));
    mEditorAction.add(findViewById(R.id.editor2));
    mEditorAction.add(findViewById(R.id.editor3));
    mEditorAction.add(findViewById(R.id.editor4));
    mEditorAction.add(findViewById(R.id.editor1a));
    mEditorAction.add(findViewById(R.id.editor1b));
    mEditorAction.add(findViewById(R.id.editor1c));
    mEditorAction.add(findViewById(R.id.editor1d));
    mEditorAction.add(findViewById(R.id.editor1e));
    mEditorAction.add(findViewById(R.id.editor1f));
    mEditorAction.add(findViewById(R.id.editor2a));
    mEditorAction.add(findViewById(R.id.editor2b));
    mEditorAction.add(findViewById(R.id.editor2c));
    mEditorAction.add(findViewById(R.id.editor2d));
    mEditorAction.add(findViewById(R.id.editor2e));
    mEditorAction.add(findViewById(R.id.editor3a));
    mEditorAction.add(findViewById(R.id.editor3b));
    mEditorAction.add(findViewById(R.id.editor3c));
    mEditorAction.add(findViewById(R.id.editor4a));
    mEditorAction.add(findViewById(R.id.editor4b));
    mEditorAction.add(findViewById(R.id.editor4c));
    mEditorAction.add(findViewById(R.id.editor4d));
    mEditorAction.add(findViewById(R.id.editorX));
    mEditorAction.add(findViewById(R.id.editorY));
    mEditorAction.add(findViewById(R.id.editorZ));

    // OpenGL view where all of the graphics are drawn
    if (!isCameraFeedOn(this)) {
      mViewCamera = 3;
    }
    mGLView = findViewById(R.id.gl_surface_view);
    mGLView.setRenderer(this);
    mGLView.setOnTouchListener(this);
    mGLView.addOnLayoutChangeListener((v, left, top, right, bottom, oldLeft, oldTop, oldRight, oldBottom) -> {
      if (right - left != oldRight - oldLeft || bottom - top != oldBottom - oldTop) {
        v.post(this::onViewResized);
      }
    });

    mDistance = findViewById(R.id.distance);
    mEditor = findViewById(R.id.editor);
    mProgress = findViewById(R.id.progressBar);
    mCameraControl = new CameraControl(this, mDistance, mEditor);

    //open file
    mToLoad = null;
    mToPostprocess = null;
    String filename = getIntent().getStringExtra(FILE_KEY);
    if ((filename != null) && (filename.length() > 0))
    {
      m3drRunning = false;
      try
      {
        if (filename.endsWith(Exporter.EXT_DATASET)) {
          mLayoutView.setVisibility(View.GONE);
          mLayoutRec.setVisibility(View.GONE);
          mLayoutWait.setVisibility(View.VISIBLE);
          mRes = getResolution(this);
          mProgress.setVisibility(View.VISIBLE);
          mToPostprocess = filename;
          return;
        }
        else if (new File(filename).isFile())
          mToLoad = new File(filename).toString();
        else
          mToLoad = getModel(new File(filename)).toString();
        setViewerMode(mToLoad);
      } catch (Exception e) {
        Log.e(TAG, "Unable to load " + filename);
        showFailure(R.string.scan_failed);
      }
    }
    else {
      // Workaround to incorrect uv transition
      CommonDialogs.setImmersive(getWindow());

      mLayoutView.setVisibility(View.GONE);
      mRes = getResolution(this);
    }
    mProgress.setVisibility(View.VISIBLE);
  }

  @Override
  public void onClick(View v) {
    int id = v.getId();

    if (id == R.id.toggle_button) {
      if (mPhotoMode) {
        JNI.onToggleButtonClicked(true);
      } else {
        m3drRunning = !m3drRunning;
        JNI.onToggleButtonClicked(m3drRunning);
      }
      runOnUiThread(() -> mHandMotionView.setVisibility(View.GONE));
    } else if (id == R.id.clear_button) {
      pauseScanning();
      if (JNI.getScanSize() > 0) {
        CommonDialogs.confirmDialog(this, R.string.scan_discard, JNI::onClearButtonClicked);
      }
    } else if (id == R.id.view_button) {
      boolean visible = mLayoutQuickMenu.getVisibility() == View.VISIBLE;
      mLayoutQuickMenu.setVisibility(visible ? View.GONE : View.VISIBLE);
      mViewButton.setImageResource(visible ? R.drawable.ic_arrow_up : R.drawable.ic_arrow_down);
    } else if (id == R.id.undo_button) {
      pauseScanning();
      mIndicators.setOverrideMessage(getString(R.string.scan_rewind));
      mLayoutRec.setVisibility(View.GONE);
      mLayoutUndo.setVisibility(View.VISIBLE);
      mLayoutQuickMenu.setVisibility(View.GONE);
      mViewButton.setImageResource(R.drawable.ic_arrow_up);
    } else if (id == R.id.undo_apply) {
      mIndicators.setOverrideMessage(null);
      mLayoutUndo.setVisibility(View.GONE);
      mLayoutWait.setVisibility(View.VISIBLE);
      new Thread(() -> {
        JNI.onUndoButtonClicked(true, true);
        runOnUiThread(() -> {
          mLayoutRec.setVisibility(View.VISIBLE);
          mLayoutWait.setVisibility(View.GONE);
        });
      }).start();
    } else if (id == R.id.undo_cancel) {
      mIndicators.setOverrideMessage(null);
      new Thread(() -> {
        JNI.onUndoPreviewUpdate(Integer.MAX_VALUE);
        runOnUiThread(() -> {
          mLayoutRec.setVisibility(View.VISIBLE);
          mLayoutUndo.setVisibility(View.GONE);
        });
      }).start();
    } else if (id == R.id.undo_back) {
      new Thread(() -> JNI.onUndoPreviewUpdate(-1)).start();
    } else if (id == R.id.undo_back_fast) {
      new Thread(() -> JNI.onUndoPreviewUpdate(-10)).start();
    } else if (id == R.id.undo_fwd) {
      new Thread(() -> JNI.onUndoPreviewUpdate(1)).start();
    } else if (id == R.id.undo_fwd_fast) {
      new Thread(() -> JNI.onUndoPreviewUpdate(10)).start();
    } else if (id == R.id.save_button) {
      if (isFaceModeOn(this)) {
        save();
        finish();
      } else {
        pauseScanning();
        CommonDialogs.confirmDialog(this, R.string.scan_finish, new Runnable() {
          @Override
          public void run() {
            save();
          }
        });
      }
    }

    if (!mPhotoMode) {
      mToggleButton.setImageResource(m3drRunning ? R.drawable.ic_pause : R.drawable.ic_record);
    }
  }


  @Override
  public boolean onKeyUp(int keyCode, KeyEvent keyEvent) {
    if (keyCode == KeyEvent.KEYCODE_ENTER) {
      onClick(mToggleButton);
      mToggleButton.requestFocus();
      return true;
    }
    return super.onKeyUp(keyCode, keyEvent);
  }

  @Override
  public int getNavigationBarColor() {
    return getStatusBarColor();
  }

  @Override
  public int getStatusBarColor() {
    return Color.BLACK;
  }

  public GLESSurfaceView getGLView() {
    return mGLView;
  }

  @Override
  protected void onResume() {
    super.onResume();

    if (mRestoreViewOnResume) {
      mCameraControl.restoreView();
      mRestoreViewOnResume = false;
    }
    if (mGPS != null) mGPS.start(this, 100);
    mGLView.setPaused(false);

    if (mCameraControl.isViewMode()) {
      if (mToLoad != null) {
        final String file = "" + mToLoad;
        mOpenedFile = mToLoad;
        mToLoad = null;

        new Thread(() -> {
          // The native reader cannot handle a missing file, such as a model folder without a model.
          if (!new File(file).isFile() || !JNI.load(file.getBytes())) {
            showFailure(R.string.scan_failed);
            return;
          };
          if (mOpenedFile.endsWith(Exporter.EXT_OBJ))
            mCameraControl.captureBitmap(false, mOpenedFile);
          final float[] modelStats = JNI.getModelStats();
          Main.this.runOnUiThread(() -> {
            mProgress.setVisibility(View.GONE);
            updateViewerStats(modelStats);
            if (mJustFinished && !isFinishing() && !isDestroyed()) {
              mJustFinished = false;
              showExportStudio();
            }
          });
          mInitialised = true;
        }).start();
      }
    } else {
      CommonDialogs.setImmersive(getWindow());
      mIndicators = new Indicators(this);
    }
  }

  @Override
  protected void handleBack() {
    if (processing) return;
    if (mARBinded && !isFaceModeOn(this)) {
      pauseScanning();
      if (JNI.getScanSize() > 0) {
        CommonDialogs.confirmDialog(this, R.string.scan_discard, () -> {
          JNI.onClearButtonClicked();
          finish();
        });
        return;
      }
    }
    finish();
  }

  private void pauseScanning() {
    if (!mPhotoMode) {
      m3drRunning = false;
      JNI.onToggleButtonClicked(m3drRunning);
      runOnUiThread(() -> {
        mToggleButton.setImageResource(m3drRunning ? R.drawable.ic_pause : R.drawable.ic_record);
      });
    }
  }

  @Override
  protected void onPause() {
    mPowerHandler.removeCallbacks(mPowerTick);
    mLocalDepthEngine.stop();
    mGLView.setPaused(true);
    if (mGPS != null) mGPS.stop();
    if (mARBinded && !processing && !failed) {
      if (!isFaceModeOn(this)) pauseScanning();
      JNI.onPause();
    }
    super.onPause();
  }

  @Override
  protected void onDestroy() {
    mPowerHandler.removeCallbacks(mPowerTick);
    mLocalDepthEngine.stop();
    mGLView.stop();
    if (mARBinded && !processing) JNI.onDestroy();
    super.onDestroy();
  }

  private void applyPowerPolicy() {
    if (mDeviceProfile == null) {
      mDeviceProfile = DeviceProfile.detect(this);
    }
    PowerGovernor.Decision d = PowerGovernor.evaluate(
        mDeviceProfile, PowerGovernor.sample(this), mPowerPref, mUserEnhance, mUserAiReady);
    JNI.setPoseRefinement(mUserPoseRefine && d.tier != PowerGovernor.PowerTier.CRITICAL_PROTECT);
    JNI.configureDepthEnhancement(
        d.guidedEnabled, d.temporalEnabled, d.aiEnabled,
        d.bilateralRadius, d.maxDepthWidth, mMaxDepthMeters);
    mLocalDepthEngine.setIntervalMs(d.aiIntervalMs);
    mLocalDepthEngine.setPaused(!d.aiEnabled);
    if (mIndicators != null) {
      mIndicators.setPowerTier(d.tier);
    }
  }

  private void stopForProcessing() {
    mGLView.stop();
    JNI.onPause();
    JNI.onDestroy();
    runOnUiThread(this::finish);
  }

  private Runnable onLongClick = () -> {
    long timestamp = System.currentTimeMillis();
    while (System.currentTimeMillis() - timestamp < 500) {
      try {
        Thread.sleep(10);
      } catch (Exception e) {
        e.printStackTrace();
      }
      if (!mLongClick) {
        return;
      }
    }
    //Place for long click actions
    mSelection = true;
  };

  @Override
  public boolean onTouch(View v, MotionEvent event) {
    if (mRecording) {
      return true;
    } else if (mEditor.initialized())
    {
      mEditor.touchEvent(event);
      if (mEditor.movingLocked())
        return true;
    }

    //double click to zoom
    float move = 0;
    move += Math.abs(mLastClickX - event.getX()) / (float)Math.max(1, v.getWidth());
    move += Math.abs(mLastClickY - event.getY()) / (float)Math.max(1, v.getHeight());
    if (event.getAction() == MotionEvent.ACTION_DOWN) {
      if (System.currentTimeMillis() - mLastClick < 500) {
        mCameraControl.onDoubleClick(move);
      }
      //begin long click
      else if (!mEditor.initialized()) {
        mLongClick = true;
        new Thread(onLongClick).start();
      }
      mLastClick = System.currentTimeMillis();
      mLastClickX = event.getX();
      mLastClickY = event.getY();

    } else if (event.getAction() == MotionEvent.ACTION_UP) {
      if (move > 0.05f) {
        mLastClick = 0;
      }
      //short click
      else if (System.currentTimeMillis() - mLastClick < 500) {
        if (mSelection) {
          new Thread(() -> {
            JNI.completeSelection(true);
            mSelection = false;
          }).start();
        } else if (!mCameraControl.isViewMode()) {
            if (isCameraFeedOn(this)) {
              if (mViewCamera == 0) {
                if (mLastClickY < mGLView.getHeight() / 6) {
                  if (mLastClickX < mGLView.getWidth() / 6) {
                    mViewCamera = 1;
                  } else if (mLastClickX > 5 * mGLView.getWidth() / 6) {
                    mViewCamera = 2;
                  }
                }
              } else {
                mViewCamera = 0;
              }
            }
        }
      }
      mLongClick = false;
    }
    //cancel long click
    else if (event.getAction() == MotionEvent.ACTION_MOVE) {
      if (move > 0.05f) {
        mLongClick = false;
      }
    }

    //camera control gestures
    mCameraControl.updateMotion(event);
    return true;
  }

  private void setViewerMode(final String filename)
  {
    boolean floorplan = new File(new File(filename).getParentFile(), "floorplan.png").exists();
    boolean face = new File(new File(filename).getParentFile(), "model_face.jpg").exists();
    boolean pointcloud = filename.endsWith(Exporter.EXT_PLY);
    if (mIndicators != null) {
      mIndicators.disable();
    }
    mLayoutRec.setVisibility(View.GONE);
    if (face || floorplan)
      mLayoutView.setVisibility(View.GONE);

    if (!face && !floorplan && !pointcloud)
      mEditorButton.setVisibility(View.VISIBLE);
    if (mLayoutViewerBar != null) {
      mLayoutViewerBar.setVisibility(View.VISIBLE);
    }
    if (mRenderModeButton != null) {
      updateRenderModeLabel();
      mRenderModeButton.setVisibility(pointcloud ? View.GONE : View.VISIBLE);
      mRenderModeButton.setOnClickListener(view -> {
        mRenderMode = (mRenderMode + 1) % 4;
        JNI.setRenderMode(mRenderMode);
        updateRenderModeLabel();
      });
    }
    mEditorButton.setOnClickListener(view -> {
      resizeEditorToolbar();

      mDistance.reset();
      mCameraControl.getVRButton().setVisibility(View.GONE);
      mThumbnailButton.setVisibility(View.GONE);
      mEditorButton.setVisibility(View.GONE);
      if (mLayoutViewerBar != null) mLayoutViewerBar.setVisibility(View.GONE);
      mLayoutEditor.setVisibility(View.VISIBLE);
      getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
      mEditor.init(mEditorAction, mEditorMsg, mEditorSeek, mProgress, mEditorDeselect,Main.this);
    });
    if (!face && !floorplan && !pointcloud && Compatibility.isPlayStoreSupported(this))
      mCameraControl.getVRButton().setVisibility(View.VISIBLE);
    mCameraControl.getVRButton().setOnClickListener(view -> {
      mDistance.reset();
      mRestoreViewOnResume = true;
      mCameraControl.enterVR(filename);
    });

    if (!pointcloud) {
      mThumbnailButton.setVisibility(View.VISIBLE);
      mThumbnailButton.setOnClickListener(view -> {
        mDistance.reset();
        showExportStudio();
      });
    }
    mCameraControl.setViewerMode(face, floorplan);
  }

  private void updateRenderModeLabel() {
    if (mRenderModeButton == null) return;
    int res;
    switch (mRenderMode) {
      case 1:
        res = R.string.render_mode_lit;
        break;
      case 2:
        res = R.string.render_mode_clay;
        break;
      case 3:
        res = R.string.render_mode_normals;
        break;
      default:
        res = R.string.render_mode_textured;
        break;
    }
    mRenderModeButton.setText(res);
  }

  private void updateViewerStats(float[] stats) {
    if (mViewerStats == null) return;
    if (stats != null && stats.length >= 7 && stats[1] > 0) {
      String tris = ScanPreset.formatPointCount(Math.round(stats[1]));
      mViewerStats.setText(String.format(Locale.US, "%s tris · %.1f×%.1f×%.1f m",
          tris, stats[3], stats[4], stats[5]));
    } else if (mOpenedFile != null) {
      File parent = new File(mOpenedFile).getParentFile();
      mViewerStats.setText(parent != null ? parent.getName() : new File(mOpenedFile).getName());
    }
  }

  private void showExportStudio() {
    if (mOpenedFile == null) return;
    ScanCompleteDialog.show(this, mOpenedFile, true, new ScanCompleteDialog.ExportActionListener() {
      @Override
      public void onExportSave(ExportFormat format) {
        mPendingExportFormat = format;
        File parent = new File(mOpenedFile).getParentFile();
        String base = parent != null ? parent.getName() : "3DScan";
        String suggested = ExportFormat.sanitizeFilename(base, format.extension);
        Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);
        intent.setType(format.mimeType);
        intent.putExtra(Intent.EXTRA_TITLE, suggested);
        try {
          startActivityForResult(intent, REQ_EXPORT_SAF);
        } catch (RuntimeException e) {
          Log.w(TAG, "Document picker unavailable, falling back to share", e);
          onExportShare(format);
        }
      }

      @Override
      public void onExportShare(ExportFormat format) {
        mProgress.setVisibility(View.VISIBLE);
        new Thread(() -> {
          File out = ScanCompleteDialog.runExportToTemp(new File(mOpenedFile), format);
          runOnUiThread(() -> {
            mProgress.setVisibility(View.GONE);
            if (out == null) {
              Toast.makeText(Main.this, R.string.export_failed, Toast.LENGTH_LONG).show();
              return;
            }
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType(format.mimeType);
            intent.putExtra(Intent.EXTRA_STREAM,
                FileProvider.getUriForFile(Main.this, BuildConfig.APPLICATION_ID + ".provider", out));
            intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            startActivity(Intent.createChooser(intent, getString(R.string.share_via)));
          });
        }, "viewer-export-share").start();
      }

      @Override
      public void onScreenshot() {
        captureScreenshot();
      }

      @Override
      public void onVideo() {
        mCameraRecordYaw = 0;
        mLayoutView.setVisibility(View.GONE);
        if (mLayoutViewerBar != null) mLayoutViewerBar.setVisibility(View.GONE);
        mProgress.setVisibility(View.VISIBLE);
        mEditorButton.setVisibility(View.GONE);
        mThumbnailButton.setVisibility(View.GONE);
        mRecording = true;
        Recorder.setCustomRoot(getTempPath());
        Recorder.setVideoDownscale(1280);
        Recorder.setVideoFPS(30);
        Recorder.startCapturingVideo(Main.this, false);
      }

      @Override
      public void onSketchfab() {
        mLayoutView.setVisibility(View.GONE);
        if (mLayoutViewerBar != null) mLayoutViewerBar.setVisibility(View.GONE);
        mProgress.setVisibility(View.VISIBLE);
        mEditorButton.setVisibility(View.GONE);
        mThumbnailButton.setVisibility(View.GONE);
        new Thread(() -> {
          File folder = new File(mOpenedFile).getParentFile();
          if ((folder == null) || (folder.getAbsolutePath().length() <= getPath(false).length())) {
            folder = new File(getPath(false));
          }
          final String zip = Exporter.compressModel(folder);
          runOnUiThread(() -> {
            Intent intent = new Intent(Main.this, OAuth.class);
            intent.putExtra(AbstractActivity.FILE_KEY, zip);
            startActivity(intent);
            finish();
          });
        }).start();
      }
    });
  }

  @Override
  protected void onActivityResult(int requestCode, int resultCode, Intent data) {
    super.onActivityResult(requestCode, resultCode, data);
    if (requestCode == REQ_EXPORT_SAF && resultCode == RESULT_OK && data != null && data.getData() != null) {
      final Uri uri = data.getData();
      final ExportFormat format = mPendingExportFormat;
      mPendingExportFormat = null;
      if (format == null || mOpenedFile == null) return;
      mProgress.setVisibility(View.VISIBLE);
      new Thread(() -> {
        File out = ScanCompleteDialog.runExportToTemp(new File(mOpenedFile), format);
        boolean ok = false;
        if (out != null && out.isFile()) {
          try (InputStream in = new FileInputStream(out);
               OutputStream os = getContentResolver().openOutputStream(uri)) {
            if (os != null) {
              byte[] buf = new byte[65536];
              int n;
              while ((n = in.read(buf)) >= 0) {
                os.write(buf, 0, n);
              }
              os.flush();
              ok = true;
            }
          } catch (Exception e) {
            Log.e(TAG, "SAF export failed", e);
          } finally {
            out.delete();
          }
        }
        final boolean saved = ok;
        final String name = ExportFormat.sanitizeFilename(
            new File(mOpenedFile).getParentFile() != null
                ? new File(mOpenedFile).getParentFile().getName() : "3DScan",
            format.extension);
        runOnUiThread(() -> {
          mProgress.setVisibility(View.GONE);
          Toast.makeText(Main.this,
              saved ? getString(R.string.export_saved_ok, name) : getString(R.string.export_failed),
              Toast.LENGTH_LONG).show();
        });
      }, "viewer-export-saf").start();
    }
  }

  private void resizeEditorToolbar() {
    ViewGroup.LayoutParams lp = mLayoutView.getLayoutParams();
    lp.width = Math.min(mGLView.getWidth(), mGLView.getHeight()) * 2 / 3;
    mLayoutView.setLayoutParams(lp);
  }

  // Rotation, folding, unfolding or a change of the split screen.
  private void onViewResized() {
    if (isDestroyed()) return;
    mDistance.reset();
    if (mLayoutEditor.getVisibility() == View.VISIBLE) resizeEditorToolbar();
  }

  @Override
  public void onConfigurationChanged(Configuration config) {
    super.onConfigurationChanged(config);
    if (!mCameraControl.isViewMode()) CommonDialogs.setImmersive(getWindow());
  }

  private void captureScreenshot() {
    mProgress.setVisibility(View.VISIBLE);
    mThumbnailButton.setVisibility(View.GONE);
    new Thread(() -> {
      mCameraControl.captureBitmap(true, mOpenedFile);
      runOnUiThread(() -> {
        mProgress.setVisibility(View.GONE);
        mThumbnailButton.setVisibility(View.VISIBLE);
      });
    }).start();
  }

  @Override
  public synchronized void onDrawFrame(GL10 gl) {
    boolean texturize = (mToPostprocess != null) || (Math.abs(Service.getRunning(this)) == Service.SERVICE_SAVE);
    if (texturize || failed || processing) return;
    updateGeometry();

    boolean face = mCameraControl.getViewMode() == CameraControl.ViewMode.FACE;
    boolean grid = mShowGrid && !face && !mRecording;
    boolean tracked = JNI.onGlSurfaceDrawFrame(face, Compass.getValue(), mViewCamera, mAnchors, grid, !mRecording);
    if (mARBinded && JNI.getARStatus() < 0) {
      showFailure(R.string.scan_unavailable);
      return;
    }
    if (tracked) {
      runOnUiThread(() -> mHandMotionView.setVisibility(View.GONE));
    }
    if (JNI.didARjump()) {
      m3drRunning = false;
      JNI.onToggleButtonClicked(false);
      runOnUiThread(() -> mToggleButton.setImageResource(m3drRunning ? R.drawable.ic_pause : R.drawable.ic_record));
    }

    if (mRecording) {
      if (mCameraRecordYaw > 360) {
        mCameraRecordYaw = Integer.MAX_VALUE;
        mCameraControl.updateViewYaw(0);
        mRecording = false;
        new Thread(() -> {
          Recorder.stopCapturingVideo(Main.this, false);
          runOnUiThread(() -> {
            mLayoutView.setVisibility(View.VISIBLE);
            if (mLayoutViewerBar != null) mLayoutViewerBar.setVisibility(View.VISIBLE);
            mProgress.setVisibility(View.GONE);
            mEditorButton.setVisibility(View.VISIBLE);
            mThumbnailButton.setVisibility(View.VISIBLE);

            File file = Recorder.getVideoFile();
            if (file != null) {
              Intent intent = new Intent(Intent.ACTION_SEND);
              intent.setType("video/mp4");
              intent.putExtra(Intent.EXTRA_STREAM, FileProvider.getUriForFile(Main.this, BuildConfig.APPLICATION_ID + ".provider", file));
              startActivity(Intent.createChooser(intent, getString(com.lvonasek.arcore3dscanner.R.string.share_via)));
            }
          });
        }).start();
      } else if (mCameraRecordYaw < Integer.MAX_VALUE * 0.5f) {
        Recorder.captureVideoFrame(gl, mGLView, false, 1, false);
        mCameraRecordYaw += 1;
        mCameraControl.updateViewYaw(mCameraRecordYaw);
      }
    } else {
      mCameraControl.updateCapture(gl, mGLView);
      mCameraControl.updateButtons();
    }
  }

  @Override
  public void onSurfaceCreated(GL10 gl10, EGLConfig eglConfig) {
    int generation = GLESSurfaceView.getContextGeneration();
    if (glGeneration != generation) {
      glGeneration = generation;
      JNI.onGlContextCreated();
    }
    if(!mCameraControl.isViewMode() && !mInitialised && !mARBinded) {
      bindAR();
      mARBinded = mInitialised;
    }
  }

  @Override
  public void onSurfaceChanged(GL10 gl, int width, int height) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    boolean poses = pref.getBoolean(getString(R.string.pref_slow), false);
    boolean fullhd = pref.getBoolean(getString(R.string.pref_fullhd), false) || isFaceModeOn(this) || poses;
    mShowGrid = pref.getBoolean(getString(R.string.pref_grid), true);
    surfaceWidth = width;
    surfaceHeight = height;
    fullHd = fullhd;
    geometryChanged = true;
    updateGeometry();
  }

  private void updateGeometry() {
    Display display = mGLView.getDisplay();
    if (display == null || surfaceWidth <= 0 || surfaceHeight <= 0 || failed) return;
    int current = display.getRotation();
    if (geometryChanged || rotation != current) {
      geometryChanged = false;
      rotation = current;
      JNI.onGlSurfaceChanged(surfaceWidth, surfaceHeight, fullHd, current);
    }
  }

  private void save()
  {
    //save GPS coordinate
    if (mGPS != null && mGPS.getLastLocation() != null) {
      mGPS.stop();
      Location gps = mGPS.getLastLocation();
      try {
        FileOutputStream info = new FileOutputStream(new File(getTempPath(), "position.txt").getAbsolutePath());
        String lat = Double.toString(gps.getLatitude()).replace(',', '.');
        String lon = Double.toString(gps.getLongitude()).replace(',', '.');
        info.write((lon + " " + lat).getBytes());
        info.close();
      } catch (Exception e) {
        e.printStackTrace();
      }
    }
    mViewCamera = -1;

    //save face scan
    if (isFaceModeOn(this)) {
      JNI.onToggleButtonClicked(false);
      File input = new File(getTempPath(), "model" + Exporter.EXT_OBJ);
      if (JNI.save(input.getAbsolutePath().getBytes()))
        Service.forceState(this,getTempPath().getAbsolutePath() + "/" + input.getName(), Service.SERVICE_POSTPROCESS);
      else
        Service.fail(this);
      return;
    }
    processing = true;
    Service.process(getString(R.string.saving), Service.SERVICE_SAVE, this, () -> {
      stopForProcessing();
      File input = new File(getTempPath(), "model" + Exporter.EXT_OBJ);
      if (!JNI.save(input.getAbsolutePath().getBytes())) {
        Service.fail(this);
      } else if (isPostProcessLaterOn(this)) {
        String name = new SimpleDateFormat("yyyyMMdd_HHmmss_SSS", java.util.Locale.US).format(new Date());
        File dataset = new File(getPath(false), name + Exporter.EXT_DATASET);
        if (!getTempPath().renameTo(dataset)) {
          Service.fail(this);
          return;
        }
        File[] cache = dataset.listFiles((dir, file) -> file.endsWith(".bin"));
        if (cache != null)
          for (File file : cache) file.delete();
        Service.reset(this);
      } else {
        Service.finish(input.getAbsolutePath());
      }
    });
  }

  private void showFailure(int message) {
    failed = true;
    runOnUiThread(() -> {
      if (isFinishing() || isDestroyed()) return;
      if (Service.getRunning(this) == -Service.SERVICE_SAVE) Service.reset(this);
      new AlertDialog.Builder(this)
          .setTitle(R.string.app_name)
          .setMessage(message)
          .setPositiveButton(android.R.string.ok, null)
          .setOnDismissListener(dialog -> finish())
          .show();
    });
  }
}
