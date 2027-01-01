package com.lvonasek.arcore3dscanner.ui;

import android.app.AlertDialog;
import android.app.Dialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.drawable.Drawable;
import android.media.ThumbnailUtils;
import android.net.Uri;
import android.preference.PreferenceManager;
import android.util.Log;
import android.util.LruCache;
import android.view.LayoutInflater;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;

import androidx.core.content.FileProvider;

import com.lvonasek.arcore3dscanner.BuildConfig;
import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.main.ExportFormat;
import com.lvonasek.arcore3dscanner.main.Exporter;
import com.lvonasek.arcore3dscanner.main.Main;
import com.lvonasek.arcore3dscanner.sketchfab.OAuth;
import com.lvonasek.utils.GestureDetector;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Locale;
import java.util.Scanner;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;

class FileAdapter extends BaseAdapter
{
  private FileManager mContext;
  private String mPath;
  private ArrayList<Integer> mSelected;
  private GestureDetector mGesture;
  private float mColumns;

  private static final ExecutorService THUMBNAILS = Executors.newSingleThreadExecutor();
  private final LruCache<File, Bitmap> mIcons = new LruCache<>(32);
  private final ArrayList<String> mItems = new ArrayList<>();

  FileAdapter(FileManager context, int columns)
  {
    mContext = context;
    mColumns = columns;
    mPath = AbstractActivity.getPath(false);
    mSelected = new ArrayList<>();

    mContext.setColumns(columns);
    mGesture = new GestureDetector(new GestureDetector.GestureListener() {
      @Override
      public boolean IsAcceptingRotation() {
        return false;
      }

      @Override
      public void OnDrag(float dx, float dy) {
      }

      @Override
      public void OnTwoFingerMove(float dx, float dy) {
      }

      @Override
      public void OnTwoFingerRotation(float angle) {
      }

      @Override
      public void OnPinchToZoom(float diff) {
        int before = (int)mColumns;
        mColumns -= diff * 0.75f;
        if (mColumns < 2) {
          mColumns = 2;
        }
        if (mColumns > 5) {
          mColumns = 5;
        }
        int after = (int)mColumns;

        if (before != after) {
          mContext.setColumns(after);
        }
      }
    }, mContext);
  }

  @Override
  public int getCount()
  {
    return mItems.size();
  }

  @Override
  public Object getItem(int i)
  {
    return mItems.get(i);
  }

  @Override
  public long getItemId(int i)
  {
    return i;
  }

  @Override
  public View getView(final int index, View view, ViewGroup viewGroup)
  {
    if (view == null) {
      view = LayoutInflater.from(mContext).inflate(R.layout.view_item, viewGroup, false);
    }
    if (getCount() <= index) {
      return view;
    }
    String key = (String)getItem(index);
    TextView name = view.findViewById(R.id.name);
    if (key.lastIndexOf('.') > 0) {
      name.setText(key.substring(0, key.lastIndexOf('.')));
    } else {
      name.setText(key);
    }

    //set icon
    boolean hasExtension = false;
    ImageView icon = view.findViewById(R.id.icon);
    icon.setImageDrawable(mContext.getDrawable(R.drawable.ic_folder));
    if (key.compareTo(mContext.getString(R.string.folder_up)) == 0) {
      icon.setImageDrawable(mContext.getDrawable(R.drawable.ic_folder_up));
    }
    for (String ext : Exporter.FILE_EXT) {
      if (key.endsWith(ext)) {
        icon.setImageDrawable(mContext.getDrawable(R.drawable.ic_model_icon));
        hasExtension = true;
        break;
      }
    }
    loadIcon(new File(getPath(), key), icon);

    //set extension
    View extension = view.findViewById(R.id.extension);
    extension.setVisibility(key.endsWith(Exporter.EXT_DATASET) ? View.VISIBLE : View.GONE);

    //set selection
    View selection = view.findViewById(R.id.selection);
    boolean selected = mSelected.contains(index);
    selection.setVisibility(selected ? View.VISIBLE : View.GONE);
    view.setSelected(selected);
    view.setContentDescription(key);

    //set open action
    boolean finalHasExtension = hasExtension;
    view.setOnClickListener(v -> {
      if (!mSelected.isEmpty()) {
        setSelected(selection, index);
        return;
      }

      if (!finalHasExtension) {
        if (hasParent() && (index == 0)) {
          mPath = new File(mPath).getParentFile().getAbsolutePath();
        } else {
          mPath = new File(mPath, key).getAbsolutePath();
        }
        mContext.refreshUI();
      } else if (key.endsWith(Exporter.EXT_DATASET)) {
        startPostprocess(key);
      } else {
        File f = new File(getPath(), key);
        Intent intent = new Intent(mContext, Main.class);
        intent.putExtra(AbstractActivity.FILE_KEY, f.getAbsolutePath());
        mContext.showProgress();
        mContext.startActivity(intent);
      }
    });

    view.setOnLongClickListener(view1 -> {
      setSelected(selection, index);
      return true;
    });

    return view;
  }

  public boolean hasParent() {
    return (getPath() + "/").compareTo(AbstractActivity.getPath(false)) != 0;
  }

  public void toParent() {
    mPath = new File(mPath).getParentFile().getAbsolutePath();
    mContext.refreshUI();
  }

  private void loadIcon(File folder, ImageView view) {
    Future<?> previous = (Future<?>) view.getTag();
    if (previous != null) {
      previous.cancel(false);
      view.setTag(null);
    }
    view.setTag(R.id.icon, folder);
    if (!folder.getName().endsWith(Exporter.EXT_DATASET) && !folder.getName().endsWith(Exporter.EXT_OBJ)) {
      return;
    }
    Bitmap cached = mIcons.get(folder);
    if (cached != null) {
      view.setImageBitmap(cached);
      return;
    }

    view.setTag(THUMBNAILS.submit(() -> {
      try {
        Bitmap image = readThumbnail(folder);
        if (image == null) {
          return;
        }
        mIcons.put(folder, image);
        mContext.runOnUiThread(() -> {
          if (view.getTag(R.id.icon) == folder) {
            view.setImageBitmap(image);
          }
        });
      } catch (IOException | RuntimeException e) {
        Log.w("FileAdapter", "Unable to load model preview", e);
      }
    }));
  }

  private static Bitmap readThumbnail(File folder) throws IOException {
    File thumbnail = new File(folder, "thumbnail.jpg");
    File source = thumbnail;
    if (!thumbnail.exists()) {
      if (folder.getName().endsWith(Exporter.EXT_DATASET)) {
        source = new File(folder, "00000000.jpg");
      } else {
        File model = AbstractActivity.getModel(folder);
        if (model == null || !model.isFile()) {
          return null;
        }
        String texture = Exporter.getMtlResource(model.getAbsolutePath());
        if (texture == null) {
          return null;
        }
        source = new File(model.getParentFile(), texture + ".png");
        if (!source.getCanonicalPath().startsWith(folder.getCanonicalPath() + File.separator)) {
          return null;
        }
      }
    }
    if (!source.isFile()) {
      return null;
    }
    BitmapFactory.Options options = new BitmapFactory.Options();
    options.inJustDecodeBounds = true;
    BitmapFactory.decodeFile(source.getPath(), options);
    options.inJustDecodeBounds = false;
    options.inSampleSize = 1;
    while (Math.max(options.outWidth, options.outHeight) / options.inSampleSize > 512) {
      options.inSampleSize *= 2;
    }
    Bitmap image = BitmapFactory.decodeFile(source.getPath(), options);
    if (image == null) {
      return null;
    }
    if (!source.equals(thumbnail)) {
      try (FileOutputStream out = new FileOutputStream(thumbnail)) {
        image.compress(Bitmap.CompressFormat.JPEG, 75, out);
      } catch (IOException e) {
        Log.w("FileAdapter", "Unable to cache model preview", e);
      }
    }
    return ThumbnailUtils.extractThumbnail(image, 256, 256);
  }

  public String getPath() {
    return new File(mPath).getAbsolutePath();
  }

  private void startPostprocess(String key) {

    AlertDialog.Builder builder = new AlertDialog.Builder(mContext);
    builder.setView(R.layout.dialog_scan);
    Dialog dialog = builder.create();
    GlassStyle.applyDialogGlass(dialog, mContext);
    dialog.show();
    ((TextView)dialog.findViewById(R.id.name)).setText(R.string.export);
    View presetLabel = dialog.findViewById(R.id.preset_label);
    View presetRow = dialog.findViewById(R.id.preset_row);
    View presetSummary = dialog.findViewById(R.id.preset_summary);
    if (presetLabel != null) presetLabel.setVisibility(View.GONE);
    if (presetRow != null) presetRow.setVisibility(View.GONE);
    if (presetSummary != null) presetSummary.setVisibility(View.GONE);

    ArrayList<Drawable> icons = new ArrayList<>();
    ArrayList<String> values = new ArrayList<>();
    ArrayList<String> subtitles = new ArrayList<>();
    values.add(mContext.getString(R.string.export_model));
    subtitles.add(mContext.getString(R.string.export_model_desc));
    values.add(mContext.getString(R.string.export_floorplan));
    subtitles.add(mContext.getString(R.string.export_floorplan_desc));
    values.add(mContext.getString(R.string.export_pointcloud));
    subtitles.add(mContext.getString(R.string.export_pointcloud_desc));
    icons.add(mContext.getDrawable(R.drawable.ic_type_scan));
    icons.add(mContext.getDrawable(R.drawable.ic_type_floorplan));
    icons.add(mContext.getDrawable(R.drawable.ic_type_pointcloud));

    SharedPreferences pref = PreferenceManager.getDefaultSharedPreferences(mContext);
    LinearLayout list = dialog.findViewById(R.id.list);
    ArrayAdapterWithIcons.populate(list, values, subtitles, icons, index -> {
      String mode = values.get(index);
      SharedPreferences.Editor e = pref.edit();
      e.putBoolean(mContext.getString(R.string.pref_later), true);
      if (mode.compareTo(mContext.getString(R.string.export_floorplan)) == 0) {
        e.putString(mContext.getString(R.string.pref_mode), "exp_floorplan");
      } else if (mode.compareTo(mContext.getString(R.string.export_pointcloud)) == 0) {
        e.putString(mContext.getString(R.string.pref_mode), "exp_pointcloud");
      } else if (mode.compareTo(mContext.getString(R.string.export_model)) == 0) {
        e.putString(mContext.getString(R.string.pref_mode), "realtime");
      }
      e.commit();

      File file = new File(getPath(), key);
      Intent intent = new Intent(mContext, Main.class);
      intent.putExtra(AbstractActivity.FILE_KEY, file.getAbsolutePath());
      dialog.dismiss();
      mContext.startActivity(intent);
    });
  }

  public void update() {
    mItems.clear();
    mIcons.evictAll();
    mSelected.clear();
    mContext.setOptions(mSelected.size());

    if (hasParent()) {
      mItems.add(mContext.getString(R.string.folder_up));
    }

    String[] files = new File(getPath()).list();
    if (files != null) {
      Arrays.sort(files);

      ArrayList<String> folders = new ArrayList<>();
      for (String s : files) {
        if (s.contains(AbstractActivity.DELETE_POSTFIX)) {
          continue;
        }
        File f = new File(getPath(), s);
        if (f.isDirectory()) {
          if (f.getAbsolutePath().compareTo(mContext.getTempPath().getAbsolutePath()) != 0) {
            if (Exporter.isFolder(s)) {
              folders.add(s);
            }
          }
        }
      }

      ArrayList<String> data = new ArrayList<>();
      for (String s : files) {
        if (s.contains(AbstractActivity.DELETE_POSTFIX)) {
          continue;
        }
        if (Exporter.isFolder(s)) {
          continue;
        }
        File f = new File(getPath(), s);
        if (f.isDirectory()) {
          if (f.getAbsolutePath().compareTo(mContext.getTempPath().getAbsolutePath()) != 0) {
            if (s.startsWith("20")) {
              data.add(0, s);
            } else {
              data.add(s);
            }
          }
        }
      }

      mItems.addAll(folders);
      mItems.addAll(data);
    }
    notifyDataSetChanged();
  }

  public boolean hasPosition() {
    if (mSelected.isEmpty()) {
      return false;
    }
    String key = (String)getItem(mSelected.get(0));
    File gpsFile = new File(new File(getPath(), key), "position.txt");
    return gpsFile.exists();
  }

  public void showPosition() {
    String key = (String)getItem(mSelected.get(0));
    File gpsFile = new File(new File(getPath(), key), "position.txt");
    try {
      Scanner sc = new Scanner(new FileInputStream(gpsFile.getAbsolutePath()));
      sc.useLocale(Locale.US);
      String lon = sc.next();
      String lat = sc.next();
      sc.close();

      Uri uri = Uri.parse("geo:" + lat + "," + lon + "");
      Intent intent = new Intent(android.content.Intent.ACTION_VIEW, uri);
      mContext.startActivity(intent);
    } catch (Exception e) {
      e.printStackTrace();
    }
  }

  public void deleteModel() {
    AlertDialog.Builder deleteDlg = new AlertDialog.Builder(mContext);
    deleteDlg.setTitle(mContext.getString(R.string.delete));
    deleteDlg.setMessage(mContext.getString(R.string.continue_question));
    deleteDlg.setPositiveButton(mContext.getString(android.R.string.ok), (dialogInterface, i) -> {
      for (Integer index : mSelected) {
        String key = (String)getItem(index);
        AbstractActivity.deleteRecursive(new File(getPath(), key));
      }
      mContext.refreshUI();
    });
    deleteDlg.setNegativeButton(mContext.getString(android.R.string.cancel), null);

    AlertDialog d = deleteDlg.create();
    GlassStyle.applyDialogGlass(d, mContext);
    d.show();
  }

  public void shareModel() {
    String key = (String)getItem(mSelected.get(0));
    if (key.length() <= 4) {
      Toast.makeText(mContext, R.string.invalid_name, Toast.LENGTH_LONG).show();
    } else if ((key.endsWith(Exporter.EXT_DATASET)) || (key.endsWith(Exporter.EXT_PLY))) {
      mContext.showProgress();
      new Thread(() -> {
        final String zip = Exporter.compressModel(new File(getPath(), key));
        mContext.runOnUiThread(() -> {
          Intent intent = new Intent(Intent.ACTION_SEND);
          intent.setType("application/zip");
          intent.putExtra(Intent.EXTRA_STREAM, FileProvider.getUriForFile(mContext, BuildConfig.APPLICATION_ID + ".provider", new File(zip)));
          mContext.startActivity(Intent.createChooser(intent, mContext.getString(R.string.share_via)));
        });
      }).start();
    } else {
      File folder = new File(getPath(), key);
      ScanCompleteDialog.show(mContext, folder.getAbsolutePath(), false,
          new ScanCompleteDialog.ExportActionListener() {
            @Override
            public void onExportSave(ExportFormat format) {
              mContext.startExportSave(folder, format);
            }

            @Override
            public void onExportShare(ExportFormat format) {
              shareExportedFile(folder, format);
            }

            @Override
            public void onScreenshot() {}

            @Override
            public void onVideo() {}

            @Override
            public void onSketchfab() {
              mContext.showProgress();
              new Thread(() -> {
                final String zip = Exporter.compressModel(folder);
                mContext.runOnUiThread(() -> {
                  Intent intent = new Intent(mContext, OAuth.class);
                  intent.putExtra(AbstractActivity.FILE_KEY, zip);
                  mContext.startActivity(intent);
                  mContext.refreshUI();
                });
              }).start();
            }
          });
    }
  }

  void shareExportedFile(File folder, ExportFormat format) {
    mContext.showProgress();
    new Thread(() -> {
      File out = ScanCompleteDialog.runExportToTemp(folder, format);
      mContext.runOnUiThread(() -> {
        mContext.refreshUI();
        if (out == null) {
          Toast.makeText(mContext, R.string.export_failed, Toast.LENGTH_LONG).show();
          return;
        }
        Intent intent = new Intent(Intent.ACTION_SEND);
        intent.setType(format.mimeType);
        intent.putExtra(Intent.EXTRA_STREAM,
            FileProvider.getUriForFile(mContext, BuildConfig.APPLICATION_ID + ".provider", out));
        intent.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        mContext.startActivity(Intent.createChooser(intent, mContext.getString(R.string.share_via)));
      });
    }, "library-export").start();
  }

  public void rename() {
    String key = (String)getItem(mSelected.get(0));
    new RenameDialog(mContext, getPath(), key);
  }

  public void setSelected(View selection, int index) {
    if (hasParent() && (index == 0)) {
      return;
    }
    if (mSelected.contains(index)) {
      mSelected.remove((Integer) index);
      selection.setVisibility(View.GONE);
    } else {
      mSelected.add(index);
      selection.setVisibility(View.VISIBLE);
    }

    ((View)selection.getParent()).setSelected(mSelected.contains(index));
    mContext.setOptions(mSelected.size());
  }

  public String getSelected() {
    if (mSelected.isEmpty()) {
      return null;
    } else if (mSelected.size() == 1) {
      return (String)getItem(mSelected.get(0));
    } else {
      return mContext.getString(R.string.more_items) + " (" + mSelected.size() + ")";
    }
  }

  public boolean hasExtension() {
    if (mSelected.isEmpty()) {
      return false;
    }

    String key = (String)getItem(mSelected.get(0));
    for (String ext : Exporter.FILE_EXT) {
      if (key.endsWith(ext)) {
        return true;
      }
    }
    return false;
  }

  public void forwardTouch(MotionEvent event) {
    mGesture.onTouchEvent(event);
  }
}
