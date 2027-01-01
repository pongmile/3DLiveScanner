package com.lvonasek.arcore3dscanner.ui;

import android.Manifest;
import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.InsetDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.preference.PreferenceManager;
import android.text.Html;
import android.util.Log;
import android.view.LayoutInflater;
import android.view.View;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.GridView;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.RelativeLayout;
import android.widget.TextView;
import android.widget.Toast;

import com.google.ar.core.ArCoreApk;
import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.main.ExportFormat;
import com.lvonasek.arcore3dscanner.main.Exporter;
import com.lvonasek.arcore3dscanner.main.Main;
import com.lvonasek.utils.Compatibility;
import com.lvonasek.utils.IO;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.Locale;

public class FileManager extends AbstractActivity implements View.OnClickListener {
  private FileAdapter mAdapter;
  private GridView mList;
  private Button mAdd;
  private Button mCancel;
  private CheckBox mCheckbox;
  private ProgressBar mProgress;
  private TextView mText;
  private RelativeLayout mHeader;
  private LinearLayout mOptions;
  private TextView mName;
  private View mPosition;
  private View mRename;
  private View mShare;
  private Button mUpdate;
  private UpdateDialog mUpdateDialog;
  private static final int REQ_EXPORT_SAF = 4103;
  private File mPendingExportFolder;
  private ExportFormat mPendingExportFormat;
  private boolean installRequested;
  private boolean importing;
  private boolean exporting;
  private boolean resumed;
  private static boolean first = true;
  private final Runnable pollService = this::refreshState;
  private final Runnable updateListener = this::refreshUpdateButton;

  @Override
  protected void onCreate(Bundle savedInstanceState)
  {
    super.onCreate(savedInstanceState);
    setContentView(R.layout.activity_files);
    registerBackHandler();

    boolean showPro = Compatibility.isPlayStoreSupported(this) && !isProVersion(this);
    findViewById(R.id.settings).setOnClickListener(this);
    mUpdate = findViewById(R.id.update);
    mUpdate.setOnClickListener(this);

    mName = findViewById(R.id.name);
    mRename = findViewById(R.id.rename);
    mPosition = findViewById(R.id.position);
    mShare = findViewById(R.id.share);
    mHeader = findViewById(R.id.header);
    mOptions = findViewById(R.id.options);
    mPosition.setOnClickListener(this);
    mRename.setOnClickListener(this);
    mShare.setOnClickListener(this);
    findViewById(R.id.delete).setOnClickListener(this);

    mAdd = findViewById(R.id.add_button);
    mCancel = findViewById(R.id.service_cancel);
    mCheckbox = findViewById(R.id.checkbox);
    mList = findViewById(R.id.list);
    mText = findViewById(R.id.info_text);
    mProgress = findViewById(R.id.progressBar);
    mAdd.setOnClickListener(this);
    mCancel.setOnClickListener(this);

    int columns = 3;
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    columns = pref.getInt(getString(R.string.pref_layout), columns);

    mAdapter = new FileAdapter(this, columns);
    mList.setOnTouchListener((view, event) -> {
      mAdapter.forwardTouch(event);
      return false;
    });
  }

  @Override
  protected void handleBack()
  {
    if (mProgress.getVisibility() == View.VISIBLE) {
      moveTaskToBack(true);
    } else if (mAdapter.hasParent()) {
      mAdapter.toParent();
    } else if (mAdapter.getSelected() != null) {
      mAdapter.update();
    } else {
      moveTaskToBack(true);
    }
  }

  @Override
  public int getNavigationBarColor() {
    return getColor(R.color.canvas);
  }

  @Override
  public int getStatusBarColor() {
    return getColor(R.color.canvas);
  }

  @Override
  protected void onResume()
  {
    super.onResume();
    resumed = true;
    Updater.get().addListener(updateListener);
    refreshUpdateButton();
    if (installRequested) {
      prepareScan();
      return;
    }
    refreshState();
  }

  @Override
  protected void onPause() {
    resumed = false;
    mText.removeCallbacks(pollService);
    Updater.get().removeListener(updateListener);
    super.onPause();
  }

  @Override
  protected void onDestroy() {
    if (mUpdateDialog != null) mUpdateDialog.dismiss();
    super.onDestroy();
  }

  /** The icon is always there. It turns into a labelled button once a newer version is known. */
  private void refreshUpdateButton() {
    AppRelease update = Updater.getKnownUpdate(this);
    if (update == null) return;
    int inset = Math.round(convertDpToPx(4));
    int padding = Math.round(convertDpToPx(12));
    String label = getString(R.string.update_chip, update.version);
    mUpdate.setText(label);
    mUpdate.setContentDescription(label);
    mUpdate.setCompoundDrawableTintList(ColorStateList.valueOf(getColor(R.color.canvas)));
    mUpdate.setBackground(new InsetDrawable(getDrawable(R.drawable.scan_chip_selected), 0, inset, 0, inset));
    mUpdate.setPaddingRelative(padding, 0, padding, 0);
  }

  @Override
  protected void onNewIntent(Intent intent) {
    super.onNewIntent(intent);
    setIntent(intent);
  }

  private void refreshState() {
    if (importing || exporting || !resumed) return;
    mAdd.setVisibility(View.VISIBLE);
    mCancel.setVisibility(View.GONE);
    mProgress.setVisibility(View.GONE);

    int service = Service.getRunning(this);
    if (service > Service.SERVICE_NOT_RUNNING) {
      mAdd.setVisibility(View.GONE);
      mList.setVisibility(View.GONE);
      mText.setVisibility(View.VISIBLE);
      mText.setText(getString(R.string.working) + "\n\n" + Service.getMessage());
      mText.postDelayed(pollService, 1000);
    } else if (Service.getRunning(this) < Service.SERVICE_NOT_RUNNING)
    {
      service = Math.abs(Service.getRunning(this));
      mAdd.setVisibility(View.GONE);
      if (service != Service.SERVICE_SAVE) {
        mCancel.setVisibility(View.VISIBLE);
        mList.setVisibility(View.GONE);
        mText.setVisibility(View.VISIBLE);
      }
      boolean paused = service == Service.SERVICE_SAVE;
      int text = paused ? R.string.paused : R.string.finished;
      mText.setText(getString(text) + "\n" + getString(R.string.turn_off));
      if (service == Service.SERVICE_SAVE) {
        showProgress();
        startActivity(new Intent(this, Main.class));
      } else if ((service == Service.SERVICE_POSTPROCESS) || (service == Service.SERVICE_PHOTOGRAMMETRY)) {
        finishScanning();
      } else if (service == Service.SERVICE_SKETCHFAB) {
        Intent intent = new Intent(Intent.ACTION_VIEW);
        intent.setData(Uri.parse(Service.getLink(this)));
        Service.reset(this);
        startActivity(intent);
      }
    } else
      openLibrary();
  }

  public void refreshUI()
  {
    String link = "https://lvonasek.github.io/policy-3dls.html";
    String info = getString(R.string.info).split("\n\n", 2)[0] + "<br><br>" + getString(R.string.scan_storage);
    info = info.replaceAll("#BEGIN#", "<a href=" + link + ">").replaceAll("#END#", "</a>");

    AlertDialog d;
    String policyKey = "KEY_POLICY_ACCEPTED";
    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(this);
    if (!pref.getBoolean(policyKey, false) && !Compatibility.isPlayStoreSupported(this)) {
      mAdd.setVisibility(View.GONE);
      mCancel.setVisibility(View.VISIBLE);
      mCheckbox.setVisibility(View.VISIBLE);
      mCheckbox.setOnCheckedChangeListener((buttonView, isChecked) -> mCancel.setBackgroundResource(isChecked ? R.drawable.background_button : R.drawable.background_button_selected));
      mList.setVisibility(View.GONE);
      mCancel.setBackgroundResource(R.drawable.background_button_selected);
      mCancel.setText(android.R.string.ok);
      mCancel.setOnClickListener(view -> {
        if (mCheckbox.isChecked()) {
          SharedPreferences.Editor e = pref.edit();
          e.putBoolean(policyKey, true);
          e.apply();
          refreshUI();
        }
      });
      mText.setText(Html.fromHtml(info, Html.FROM_HTML_MODE_LEGACY));
      mText.setOnClickListener(v -> openURL(FileManager.this, link));
      return;
    } else if (first && Compatibility.isPlayStoreSupported(this)) {
      first = false;
      LayoutInflater inflater = (LayoutInflater)getSystemService(Context.LAYOUT_INFLATER_SERVICE);
      View view = inflater.inflate(R.layout.dialog_start, null);

      TextView text = view.findViewById(R.id.info);
      text.setText(Html.fromHtml(info, Html.FROM_HTML_MODE_LEGACY));
      text.setOnClickListener(v -> openURL(FileManager.this, link));

      AlertDialog.Builder dialog = new AlertDialog.Builder(this);
      dialog.setView(view);

      d = dialog.create();
      GlassStyle.applyDialogGlass(d, this);
      d.show();
      d.findViewById(R.id.button_ok).setVisibility(View.VISIBLE);
      d.findViewById(R.id.button_ok).setOnClickListener(v -> d.dismiss());

      if (checkSelfPermission(Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED
          && !Compatibility.isGoogleDepthSupported(this) && !Compatibility.hasToFSensor(this)) {
        d.findViewById(R.id.lowend_device).setVisibility(View.VISIBLE);
      }
    }

    Updater.get().checkDaily(this);
    long time = System.currentTimeMillis();
    mCancel.setVisibility(View.GONE);
    mCheckbox.setVisibility(View.GONE);
    mList.setVisibility(View.VISIBLE);
    mText.setOnClickListener(null);
    mText.setText(R.string.wait);
    mText.setVisibility(mAdapter.isEmpty() ? View.VISIBLE : View.GONE);
    new Thread(() -> {

      //update file structure
      Exporter.makeStructure(getPath(false));

      //get list of files
      runOnUiThread(() -> {
        mAdapter.update();
        Log.d(TAG, "Listing files took " + (System.currentTimeMillis() - time) + "ms");

        mText.setText(R.string.no_data);
        mText.setVisibility(mAdapter.getCount() == 0 ? View.VISIBLE : View.GONE);
        mList.setAdapter(mAdapter);
        mAdd.setVisibility(View.VISIBLE);
        mProgress.setVisibility(View.GONE);

        mAdapter.notifyDataSetChanged();
        if (mAdapter.getCount() > 0) {
          mList.setSelection(0);
        }
      });
    }).start();
  }

  private void openLibrary() {
    Uri uri = getIntent().getData();
    if (uri == null) {
      refreshUI();
      return;
    }
    getIntent().setData(null);
    importing = true;
    showProgress();
    new Thread(() -> {
      File folder = new File(getPath(false), "Import_" + System.currentTimeMillis() + ".obj");
      boolean imported = false;
      if (folder.mkdir()) {
        try (java.io.InputStream input = getContentResolver().openInputStream(uri)) {
          imported = input != null && IO.unzip(folder.getAbsolutePath() + "/", input)
              && getModel(folder).isFile();
        } catch (Exception e) {
          Log.e(TAG, "Import failed", e);
        }
        if (!imported) deleteRecursive(folder);
      }
      boolean success = imported;
      runOnUiThread(() -> {
        importing = false;
        if (!resumed) return;
        if (success) {
          startActivity(new Intent(this, Main.class).putExtra(FILE_KEY, folder.getAbsolutePath()));
        } else {
          Toast.makeText(this, R.string.scan_failed, Toast.LENGTH_LONG).show();
          refreshUI();
        }
      });
    }, "scan-import").start();
  }

  private void prepareScan() {
    if (checkSelfPermission(Manifest.permission.CAMERA) != PackageManager.PERMISSION_GRANTED) {
      onPermissionSuccess = this::prepareScan;
      onPermissionFail = () -> {
        AlertDialog.Builder dialog = new AlertDialog.Builder(this)
            .setMessage(R.string.scan_camera_required)
            .setNegativeButton(android.R.string.cancel, null);
        if (!shouldShowRequestPermissionRationale(Manifest.permission.CAMERA)) {
          dialog.setPositiveButton(android.R.string.ok, (d, which) ->
              startActivity(new Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                  Uri.fromParts("package", getPackageName(), null))));
        }
        dialog.show();
      };
      askForPermissions(new String[]{Manifest.permission.CAMERA});
      return;
    }
    try {
      if (!Compatibility.shouldUseHuawei(this) &&
          ArCoreApk.getInstance().requestInstall(this, !installRequested) == ArCoreApk.InstallStatus.INSTALL_REQUESTED) {
        installRequested = true;
        return;
      }
      installRequested = false;
      if (!Compatibility.isARSupported(this)) {
        Toast.makeText(this, R.string.scan_unavailable, Toast.LENGTH_LONG).show();
        return;
      }
    } catch (Exception e) {
      installRequested = false;
      Log.e(TAG, "AR service unavailable", e);
      Toast.makeText(this, R.string.scan_unavailable, Toast.LENGTH_LONG).show();
      return;
    }
    if (PreferenceManager.getDefaultSharedPreferences(this).getBoolean(getString(R.string.pref_gps), false)
        && checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
      onPermissionSuccess = onPermissionFail = this::startScanning;
      askForPermissions(new String[]{Manifest.permission.ACCESS_COARSE_LOCATION, Manifest.permission.ACCESS_FINE_LOCATION});
    } else {
      startScanning();
    }
  }

  public void showProgress()
  {
    try {
      mAdd.setVisibility(View.GONE);
      mProgress.setVisibility(View.VISIBLE);
    } catch (Exception e) {
      e.printStackTrace();
    }
  }

  @Override
  public void onClick(View v) {
    int id = v.getId();

    if (id == R.id.delete) {
      mAdapter.deleteModel();
    } else if (id == R.id.position) {
      mAdapter.showPosition();
    } else if (id == R.id.rename) {
      mAdapter.rename();
    } else if (id == R.id.share) {
      mAdapter.shareModel();
    } else if (id == R.id.add_button) {
      prepareScan();
    } else if (id == R.id.settings) {
      startActivity(new Intent(this, Settings.class));
    } else if (id == R.id.update) {
      if (mUpdateDialog == null || !mUpdateDialog.isShowing()) mUpdateDialog = new UpdateDialog(this);
    }
  }


  private void startScanning()
  {
    AlertDialog.Builder builder = new AlertDialog.Builder(this);
    builder.setView(R.layout.dialog_scan);
    Dialog dialog = builder.create();
    GlassStyle.applyDialogGlass(dialog, this);
    dialog.show();

    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(FileManager.this);
    final ScanPreset[] selectedPreset = {
        ScanPreset.fromResolution(
            pref.getString(getString(R.string.pref_resolution), ScanPreset.DEFAULT_RESOLUTION))
    };

    TextView[] chips = {
        dialog.findViewById(R.id.preset_ultra),
        dialog.findViewById(R.id.preset_fine),
        dialog.findViewById(R.id.preset_room),
        dialog.findViewById(R.id.preset_fast)
    };
    ScanPreset[] presets = {
        ScanPreset.ULTRA,
        ScanPreset.FINE,
        ScanPreset.ROOM,
        ScanPreset.FAST
    };
    int[] summaries = {
        R.string.preset_ultra_summary,
        R.string.preset_fine_summary,
        R.string.preset_room_summary,
        R.string.preset_fast_summary
    };
    TextView presetSummary = dialog.findViewById(R.id.preset_summary);

    Runnable updatePresetUi = () -> {
      for (int i = 0; i < chips.length; i++) {
        TextView chip = chips[i];
        if (chip == null) continue;
        boolean selected = presets[i] == selectedPreset[0];
        chip.setSelected(selected);
        chip.setBackgroundResource(selected ? R.drawable.scan_chip_selected : R.drawable.scan_chip);
        chip.setTextColor(getColor(selected ? R.color.canvas : R.color.ink));
        chip.setTypeface(null, selected ? Typeface.BOLD : Typeface.NORMAL);
        if (selected && presetSummary != null) {
          presetSummary.setText(summaries[i]);
        }
      }
    };
    for (int i = 0; i < chips.length; i++) {
      TextView chip = chips[i];
      if (chip == null) continue;
      final ScanPreset preset = presets[i];
      chip.setOnClickListener(v -> {
        selectedPreset[0] = preset;
        updatePresetUi.run();
      });
    }
    updatePresetUi.run();

    ArrayList<Drawable> icons = new ArrayList<>();
    ArrayList<String> values = new ArrayList<>();
    ArrayList<String> subtitles = new ArrayList<>();
    {
      icons.add(getDrawable(R.drawable.ic_type_scan));
      values.add(getString(R.string.mode_realtime));
      subtitles.add(getString(R.string.mode_realtime_desc));
      icons.add(getDrawable(R.drawable.ic_type_face));
      values.add(getString(R.string.mode_face));
      subtitles.add(getString(R.string.mode_face_desc));
      if (isProVersion(this)) {
        icons.add(getDrawable(R.drawable.ic_type_dataset));
        values.add(getString(R.string.mode_dataset));
        subtitles.add(getString(R.string.mode_dataset_desc));
      }
    }

    LinearLayout list = dialog.findViewById(R.id.list);
    ArrayAdapterWithIcons.populate(list, values, subtitles, icons, index -> {
      dialog.dismiss();
      showProgress();

      String mode = values.get(index);
      SharedPreferences.Editor e = pref.edit();
      if (mode.compareTo(getString(R.string.mode_dataset)) == 0) {
        selectedPreset[0].applyTo(e,
            getString(R.string.pref_resolution),
            getString(R.string.pref_limit),
            getString(R.string.pref_noise),
            getString(R.string.pref_fullhd));
        e.putBoolean(getString(R.string.pref_later), true);
        e.putString(getString(R.string.pref_mode), "realtime");
      } else if (mode.compareTo(getString(R.string.mode_face)) == 0) {
        e.putBoolean(getString(R.string.pref_later), false);
        e.putString(getString(R.string.pref_mode), "face");
      } else if (mode.compareTo(getString(R.string.mode_realtime)) == 0) {
        selectedPreset[0].applyTo(e,
            getString(R.string.pref_resolution),
            getString(R.string.pref_limit),
            getString(R.string.pref_noise),
            getString(R.string.pref_fullhd));
        e.putBoolean(getString(R.string.pref_later), false);
        e.putString(getString(R.string.pref_mode), "realtime");
      }
      e.apply();

      startActivity(new Intent(FileManager.this, Main.class));
    });
  }

  void startExportSave(File folder, ExportFormat format) {
    if (folder == null || format == null) return;
    mPendingExportFolder = folder;
    mPendingExportFormat = format;
    String suggested = ExportFormat.sanitizeFilename(folder.getName(), format.extension);
    Intent intent = new Intent(Intent.ACTION_CREATE_DOCUMENT);
    intent.addCategory(Intent.CATEGORY_OPENABLE);
    intent.setType(format.mimeType);
    intent.putExtra(Intent.EXTRA_TITLE, suggested);
    try {
      startActivityForResult(intent, REQ_EXPORT_SAF);
    } catch (RuntimeException e) {
      Log.w(TAG, "Document picker unavailable, falling back to share", e);
      mPendingExportFolder = null;
      mPendingExportFormat = null;
      mAdapter.shareExportedFile(folder, format);
    }
  }

  @Override
  protected void onActivityResult(int requestCode, int resultCode, Intent data) {
    super.onActivityResult(requestCode, resultCode, data);
    if (requestCode == REQ_EXPORT_SAF) {
      final File folder = mPendingExportFolder;
      final ExportFormat format = mPendingExportFormat;
      mPendingExportFolder = null;
      mPendingExportFormat = null;
      if (resultCode == RESULT_OK && data != null && data.getData() != null
          && folder != null && format != null) {
        final Uri uri = data.getData();
        exporting = true;
        showProgress();
        new Thread(() -> {
          File out = ScanCompleteDialog.runExportToTemp(folder, format);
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
          final String name = ExportFormat.sanitizeFilename(folder.getName(), format.extension);
          runOnUiThread(() -> {
            exporting = false;
            Toast.makeText(this,
                saved ? getString(R.string.export_saved_ok, name) : getString(R.string.export_failed),
                Toast.LENGTH_LONG).show();
            refreshUI();
          });
        }, "library-export-saf").start();
      }
    }
  }

  private void finishScanning()
  {
    mCancel.setVisibility(View.GONE);
    showProgress();
    exporting = true;
    String filename = new SimpleDateFormat("yyyyMMdd_HHmmss_SSS", Locale.US).format(new Date());
    new Thread(() -> {
      File file = new File(Service.getLink(this));
      File saved = null;
      try {
        if (file.isFile() && file.length() > 0)
          saved = Exporter.export(file, filename);
      } catch (RuntimeException e) {
        Log.e(TAG, "Export failed", e);
      }
      boolean success = saved != null && saved.isFile() && saved.length() > 0;
      if (success && getTempPath().equals(file.getParentFile()))
        deleteRecursive(getTempPath());
      Service.reset(this);
      File result = saved;
      runOnUiThread(() -> {
        exporting = false;
        if (!resumed) return;
        if (success) {
          Toast.makeText(this, getString(R.string.data_saved) + " " + filename, Toast.LENGTH_LONG).show();
          startActivity(new Intent(this, Main.class)
              .putExtra(FILE_KEY, result.getAbsolutePath())
              .putExtra(Main.EXTRA_JUST_FINISHED, true));
        } else {
          Toast.makeText(this, R.string.scan_failed, Toast.LENGTH_LONG).show();
          refreshUI();
        }
      });
    }, "scan-export").start();
  }

  public void setColumns(int count) {
    mList.setNumColumns(count);

    SharedPreferences.Editor e = PreferenceManager.getDefaultSharedPreferences(this).edit();
    e.putInt(getString(R.string.pref_layout), count);
    e.apply();
  }

  public void setOptions(int size) {
    boolean on = size > 0;
    mHeader.setVisibility(on ? View.INVISIBLE : View.VISIBLE);
    mOptions.setVisibility(on ? View.VISIBLE : View.GONE);

    if (on) {
      mName.setText(mAdapter.getSelected());
    }

    boolean more = size > 1;
    boolean ext = mAdapter.hasExtension();
    mPosition.setVisibility(!more && mAdapter.hasPosition() ? View.VISIBLE : View.GONE);
    mRename.setVisibility(!more ? View.VISIBLE : View.GONE);
    mShare.setVisibility(ext && !more ? View.VISIBLE : View.GONE);

    int background = Color.argb(128, 0, 153, 204);
    setWindow(on ? background : getStatusBarColor(), getNavigationBarColor());
  }
}
