package com.lvonasek.arcore3dscanner.ui;

import android.content.Context;
import android.content.Intent;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.os.Build;
import android.widget.Toast;

import androidx.core.app.NotificationCompat;
import androidx.core.content.ContextCompat;

import com.lvonasek.arcore3dscanner.R;
import android.os.IBinder;
import android.preference.PreferenceManager;
import android.util.Log;

import com.lvonasek.arcore3dscanner.main.JNI;

public class Service extends android.app.Service
{
  public static final String SERVICE_LINK = "service_link";
  public static final String SERVICE_RUNNING = "service_running";

  public static final int SERVICE_NOT_RUNNING = 0;
  public static final int SERVICE_POSTPROCESS = 1;
  public static final int SERVICE_SAVE = 2;
  public static final int SERVICE_SKETCHFAB = 3;
  public static final int SERVICE_PHOTOGRAMMETRY = 4;

  private static Runnable action;
  private static String description;
  private static Service instance;
  private static boolean busy;
  private static final String CHANNEL = "processing";

  @Override
  public int onStartCommand(Intent intent, int flags, int startId) {
    Runnable task;
    synchronized (Service.class) {
      task = action;
      action = null;
      if (task == null) {
        if (!busy) stopSelf(startId);
        return START_NOT_STICKY;
      }
      instance = this;
    }

    try {
      if (Build.VERSION.SDK_INT >= 26) {
        getSystemService(NotificationManager.class).createNotificationChannel(
            new NotificationChannel(CHANNEL, getString(R.string.working), NotificationManager.IMPORTANCE_LOW));
      }
      Intent open = new Intent(this, FileManager.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP
          | Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
      Notification notification = new NotificationCompat.Builder(this, CHANNEL)
          .setSmallIcon(R.drawable.ic_launcher)
          .setContentTitle(getString(R.string.app_name))
          .setContentText(description)
          .setContentIntent(PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE))
          .setOngoing(true)
          .build();
      startForeground(1, notification);
      new Thread(() -> {
        try {
          task.run();
        } catch (RuntimeException e) {
          Log.e(AbstractActivity.TAG, "Processing failed", e);
          fail(this);
        }
      }, "scan-processing").start();
    } catch (RuntimeException e) {
      Log.e(AbstractActivity.TAG, "Cannot promote service", e);
      fail(this);
    }
    return START_NOT_STICKY;
  }

  @Override
  public void onTimeout(int startId, int type) {
    // Native work cannot be interrupted safely. Keep it serialized until it returns.
    stopForeground(STOP_FOREGROUND_REMOVE);
    stopSelf(startId);
  }

  @Override
  public IBinder onBind(Intent intent) {
    return null;
  }

  public static synchronized void finish(String link) {
    if (instance != null)
      complete(instance, link, getRunning(instance));
  }

  public static synchronized void forceState(AbstractActivity activity, String link, int state) {
    if (state != SERVICE_NOT_RUNNING && link == null)
      fail(activity);
    else
      complete(activity, link, state);
  }

  public static synchronized void fail(Context context) {
    reset(context);
    Context app = context.getApplicationContext();
    new android.os.Handler(android.os.Looper.getMainLooper()).post(
        () -> Toast.makeText(app, R.string.scan_failed, Toast.LENGTH_LONG).show());
  }

  private static void complete(Context context, String link, int state) {
    PreferenceManager.getDefaultSharedPreferences(context).edit()
        .putInt(SERVICE_RUNNING, -Math.abs(state)).putString(SERVICE_LINK, link).commit();
    if (instance != null) {
      instance.stopForeground(STOP_FOREGROUND_REMOVE);
      instance.stopSelf();
      instance = null;
    }
    action = null;
    busy = false;
  }

  public static synchronized void process(String message, int serviceId, AbstractActivity activity, Runnable runnable) {
    if (busy) return;
    busy = true;
    action = runnable;
    description = message;
    PreferenceManager.getDefaultSharedPreferences(activity).edit()
        .putInt(SERVICE_RUNNING, serviceId).putString(SERVICE_LINK, "").commit();
    activity.runOnUiThread(() -> {
      try {
        ContextCompat.startForegroundService(activity, new Intent(activity, Service.class));
      } catch (RuntimeException e) {
        Log.e(AbstractActivity.TAG, "Cannot start service", e);
        fail(activity);
        activity.finish();
      }
    });
  }

  public static synchronized String getLink(Context context) {
    return PreferenceManager.getDefaultSharedPreferences(context).getString(SERVICE_LINK, "");
  }

  public static synchronized String getMessage() {
    if (instance != null && getRunning(instance) != SERVICE_SKETCHFAB)
      return description + "\n" + JNI.getEvent(instance.getResources());
    return description;
  }

  public static synchronized int getRunning(Context context) {
    int state = PreferenceManager.getDefaultSharedPreferences(context).getInt(SERVICE_RUNNING, SERVICE_NOT_RUNNING);
    if (state > 0 && !busy) {
      // A process restart cannot restore a pending native Runnable.
      fail(context);
      return SERVICE_NOT_RUNNING;
    }
    return state;
  }

  public static synchronized void reset(Context context) {
    complete(context, "", SERVICE_NOT_RUNNING);
  }
}
