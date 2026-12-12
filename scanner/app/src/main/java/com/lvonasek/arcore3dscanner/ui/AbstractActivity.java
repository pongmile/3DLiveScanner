package com.lvonasek.arcore3dscanner.ui;

import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Window;

import androidx.core.graphics.Insets;
import androidx.core.view.ViewCompat;
import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsCompat;
import androidx.core.view.WindowInsetsControllerCompat;
import android.os.Parcelable;
import android.preference.PreferenceManager;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;

import com.lvonasek.arcore3dscanner.main.Exporter;
import com.lvonasek.utils.Compass;
import com.lvonasek.utils.Compatibility;
import com.lvonasek.utils.IO;

import java.io.File;
import java.util.ArrayList;
import java.util.List;

public abstract class AbstractActivity extends Activity {
  protected static final String DELETE_POSTFIX = ".#$%";
  protected static final String FILE_KEY = "FILE2OPEN";
  protected static final String TEMP_DIRECTORY = "dataset";
  protected static final String URL_KEY = "URL2OPEN";

  private static File models;
  private static final int PERMISSIONS_CODE = 1987;
  public static final String TAG = "arcore_app";

  private Compass mCompass;
  private Object backCallback;
  private boolean backRegistered;
  protected Runnable onPermissionFail = null;
  protected Runnable onPermissionSuccess = null;
  private static final ArrayList<File> toDelete = new ArrayList<>();

  @Override
  protected void onCreate(Bundle state) {
    super.onCreate(state);
    models = new File(getFilesDir(), "Models");
    if (!models.isDirectory() && !models.mkdirs())
      Log.e(TAG, "Cannot create model directory");
    applyInsets(getWindow());
  }

  static void applyInsets(Window window) {
    WindowCompat.setDecorFitsSystemWindows(window, false);
    View content = window.findViewById(android.R.id.content);
    if (content == null) return;
    ViewCompat.setOnApplyWindowInsetsListener(content, (view, insets) -> {
      Insets safe = insets.getInsets(WindowInsetsCompat.Type.systemBars()
          | WindowInsetsCompat.Type.displayCutout() | WindowInsetsCompat.Type.ime());
      view.setPadding(safe.left, safe.top, safe.right, safe.bottom);
      return insets;
    });
    ViewCompat.requestApplyInsets(content);
  }

  protected void registerBackHandler() {
    backRegistered = true;
    if (Build.VERSION.SDK_INT >= 33 && backCallback == null) {
      android.window.OnBackInvokedCallback callback = this::handleBack;
      backCallback = callback;
      getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
          android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, callback);
    }
  }

  protected void handleBack() {
    finish();
  }

  @Override
  @SuppressWarnings("deprecation")
  @SuppressLint("GestureBackNavigation")
  public void onBackPressed() {
    if (backRegistered)
      handleBack();
    else
      super.onBackPressed();
  }

  @Override
  protected void onDestroy() {
    if (Build.VERSION.SDK_INT >= 33 && backCallback != null) {
      getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(
          (android.window.OnBackInvokedCallback) backCallback);
      backCallback = null;
    }
    super.onDestroy();
  }

  public float convertDpToPx(float dp) {
    return dp * ((float) getResources().getDisplayMetrics().densityDpi / DisplayMetrics.DENSITY_DEFAULT);
  }

  public float convertPxToDp(float px) {
    return px / ((float) getResources().getDisplayMetrics().densityDpi / DisplayMetrics.DENSITY_DEFAULT);
  }

  public static void deleteOnBackground(File file) {
    synchronized (toDelete) {

      //add file into queue
      boolean start = toDelete.isEmpty();
      toDelete.add(file);

      //start background thread
      if (start) {
        new Thread(() -> {
          while (true) {

            //get next file
            File f;
            synchronized (toDelete) {
              if (toDelete.isEmpty()) {
                return;
              }
              f = toDelete.get(0);
              toDelete.remove(0);
            }

            //delete file
            IO.deleteRecursive(f);
          }
        }).start();
      }
    }
  }

  public static void deleteRecursive(File file) {
    for (int i = 0; i < 50; i++) {
      File finalFile = new File(file.getAbsolutePath() + DELETE_POSTFIX + i);
      if (file.renameTo(finalFile)) {
        deleteOnBackground(finalFile);
        return;
      }
    }
    IO.deleteRecursive(file);
  }

  public abstract int getNavigationBarColor();

  public abstract int getStatusBarColor();

  public static int getBackend(Activity context)
  {
    return Compatibility.shouldUseHuawei(context) ? 1 : 0;
  }

  public static float getResolution(Context context)
  {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    String value = pref.getString(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_resolution), ScanPreset.DEFAULT_RESOLUTION);
    if (value == null || value.compareTo("0") == 0) value = ScanPreset.DEFAULT_RESOLUTION;
    return Float.parseFloat(value);
  }

  public static boolean isCameraFeedOn(Context context) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    return pref.getBoolean(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_camera), false);
  }

  public static boolean isFaceModeOn(Context context)
  {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    return pref.getString(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_mode), "realtime").compareTo("face") == 0;
  }

  public static boolean isProVersion(Context context) {
    return true;
  }

  public static boolean isPostProcessLaterOn(Context context) {
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(context);
    boolean later = pref.getBoolean(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_later), false);
    String mode = pref.getString(context.getString(com.lvonasek.arcore3dscanner.R.string.pref_mode), "realtime");
    return later || (mode.compareTo("dataset") == 0);
  }

  public static boolean isTofOn(Activity activity)
  {
    boolean supported = isTofSupported(activity);
    String key = activity.getString(com.lvonasek.arcore3dscanner.R.string.pref_depth);
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(activity);
    return pref.getBoolean(key, supported) && supported;
  }

  public static boolean isTofSupported(Activity activity)
  {
    switch (getBackend(activity)) {
      case 0:
        return Compatibility.isGoogleToFSupported(activity);
      case 1:
        return Compatibility.isHuaweiToFSupported(activity);
      default:
        return false;
    }
  }

  public static ArrayList<String> listFiles(File file) {
    ArrayList<String> output = new ArrayList<>();
    File[] files = file.listFiles();
    if (files != null) {
      for (File f : files) {
        if (!f.getAbsolutePath().contains(DELETE_POSTFIX)) {
          output.add(f.getAbsolutePath());
        } else {
          deleteOnBackground(f);
        }
      }
    }
    return output;
  }

  public static void openURL(Activity context, String url) {

    //get apps capable of opening URL
    Intent intent = new Intent(Intent.ACTION_VIEW);
    intent.setData(Uri.parse(url));
    List<Intent> targetedShareIntents = new ArrayList<>();
    for (ResolveInfo info : context.getPackageManager().queryIntentActivities(intent, 0)) {
      Intent targetedShare = new Intent(Intent.ACTION_VIEW);
      targetedShare.setData(Uri.parse(url));
      if (!info.activityInfo.packageName.equalsIgnoreCase(context.getPackageName())) {
        targetedShare.setPackage(info.activityInfo.packageName);
        targetedShareIntents.add(targetedShare);
      }
    }

    //show chooser
    if (!targetedShareIntents.isEmpty()) {
      Intent chooserIntent = Intent.createChooser(targetedShareIntents.remove(0), url);
      chooserIntent.putExtra(Intent.EXTRA_INITIAL_INTENTS, targetedShareIntents.toArray(new Parcelable[0]));
      context.startActivity(chooserIntent);
    }
  }

  @Override
  protected void onPause() {
    mCompass.onPause();
    super.onPause();
  }

  @Override
  protected void onResume() {
    super.onResume();
    setWindow(getStatusBarColor(), getNavigationBarColor());

    mCompass = new Compass(this);
    mCompass.onResume();
  }

  public void setWindow(int statusBarColor, int navigationBarColor) {
    Window window = getWindow();
    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    window.setStatusBarColor(statusBarColor);
    window.setNavigationBarColor(navigationBarColor);
    WindowInsetsControllerCompat controller = WindowCompat.getInsetsController(window, window.getDecorView());
    controller.setAppearanceLightStatusBars(Color.red(statusBarColor) > 128);
    controller.setAppearanceLightNavigationBars(Color.red(navigationBarColor) > 128);
  }

  @Override
  public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
    if (requestCode == PERMISSIONS_CODE) {
      boolean granted = grantResults.length > 0;
      for (int result : grantResults)
        granted &= result == PackageManager.PERMISSION_GRANTED;
      Runnable callback = granted ? onPermissionSuccess : onPermissionFail;
      onPermissionSuccess = null;
      onPermissionFail = null;
      if (callback != null) callback.run();
    }
    else
    {
      super.onRequestPermissionsResult(requestCode, permissions, grantResults);
    }
  }

  protected void askForPermissions(String[] permissions) {
    boolean ok = true;
    for (String s : permissions)
      if (checkSelfPermission(s) != PackageManager.PERMISSION_GRANTED)
        ok = false;

    if (!ok)
      requestPermissions(permissions, PERMISSIONS_CODE);
    else
      onRequestPermissionsResult(PERMISSIONS_CODE, null, new int[]{PackageManager.PERMISSION_GRANTED});
  }

  public static File getModel(File folder) {
    ArrayList<String> files = AbstractActivity.listFiles(folder);
    if (folder.getAbsolutePath().endsWith(Exporter.EXT_OBJ)) {
      for (String s : files) {
        File f = new File(s);
        if (f.getAbsolutePath().toLowerCase().endsWith(Exporter.EXT_OBJ))
          return f;
      }
      return folder;
    }
    if (folder.getAbsolutePath().endsWith(Exporter.EXT_PLY)) {
      for (String s : files) {
        File f = new File(s);
        if (f.getAbsolutePath().toLowerCase().endsWith(Exporter.EXT_PLY))
          return f;
        return folder;
      }
    }
    return null;
  }

  public static String getPath(boolean ignored) {
    return models.getAbsolutePath() + File.separator;
  }

  public static File getTempPath() {
    File dir = new File(models, TEMP_DIRECTORY);
    if (!dir.isDirectory() && !dir.mkdirs())
      Log.e(TAG, "Cannot create scan workspace");
    return dir;
  }
}
