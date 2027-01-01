package com.lvonasek.arcore3dscanner.ui;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.text.format.Formatter;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.main.ExportFormat;
import com.lvonasek.arcore3dscanner.main.Exporter;
import com.lvonasek.arcore3dscanner.main.JNI;
import com.lvonasek.arcore3dscanner.main.Main;

import java.io.File;
import java.util.Locale;

/**
 * Responsive post-scan completion & universal 3D export studio dialog.
 * Shown automatically after a scan finishes and accessible anytime from Viewer or Library.
 */
public final class ScanCompleteDialog {

    public interface ExportActionListener {
        void onExportSave(ExportFormat format);
        void onExportShare(ExportFormat format);
        void onScreenshot();
        void onVideo();
        void onSketchfab();
    }

    private ScanCompleteDialog() {}

    public static void show(Activity activity, String modelPath, boolean includeViewerMedia,
                            ExportActionListener listener) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed() || modelPath == null) {
            return;
        }
        final File modelFile = new File(modelPath);
        final File modelFolder = modelFile.isFile() ? modelFile.getParentFile() : modelFile;
        final String displayName = modelFolder != null ? modelFolder.getName() : modelFile.getName();
        final String cleanName = ExportFormat.sanitizeFilename(displayName, "");
        final long folderSizeBytes = computeFolderSize(modelFolder);

        float[] stats = null;
        if (activity instanceof Main) {
            try {
                stats = JNI.getModelStats();
            } catch (UnsatisfiedLinkError ignored) {
                stats = null;
            }
        }

        final float density = activity.getResources().getDisplayMetrics().density;
        final int pad = dp(density, 18);
        final int gap = dp(density, 8);

        ScrollView scroll = new ScrollView(activity);
        LinearLayout root = new LinearLayout(activity);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);

        // Header
        TextView title = new TextView(activity);
        title.setText(R.string.export_studio_title);
        title.setTextSize(20f);
        title.setTypeface(null, Typeface.BOLD);
        title.setTextColor(activity.getColor(R.color.ink));
        root.addView(title);

        TextView subtitle = new TextView(activity);
        subtitle.setText(cleanName);
        subtitle.setTextSize(14f);
        subtitle.setTextColor(activity.getColor(R.color.subtle));
        subtitle.setPadding(0, dp(density, 2), 0, gap);
        root.addView(subtitle);

        // Summary telemetry card
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(density, 12), dp(density, 10), dp(density, 12), dp(density, 10));
        GradientDrawable cardBg = new GradientDrawable();
        cardBg.setColor(activity.getColor(R.color.panel));
        cardBg.setCornerRadius(dp(density, 10));
        card.setBackground(cardBg);

        if (stats != null && stats.length >= 7 && stats[1] > 0) {
            String triStr = ScanPreset.formatPointCount(Math.round(stats[1]));
            String vertStr = ScanPreset.formatPointCount(Math.round(stats[0]));
            TextView geomLine = new TextView(activity);
            geomLine.setText(activity.getString(R.string.export_stats_geometry, triStr, vertStr));
            geomLine.setTextColor(activity.getColor(R.color.accent));
            geomLine.setTextSize(14f);
            geomLine.setTypeface(null, Typeface.BOLD);
            card.addView(geomLine);

            TextView dimLine = new TextView(activity);
            String sizeStr = Formatter.formatShortFileSize(activity, folderSizeBytes);
            dimLine.setText(String.format(Locale.US, "%.2f × %.2f × %.2f m · %s",
                    stats[3], stats[4], stats[5], sizeStr));
            dimLine.setTextColor(activity.getColor(R.color.subtle));
            dimLine.setTextSize(13f);
            dimLine.setPadding(0, dp(density, 2), 0, 0);
            card.addView(dimLine);
        } else {
            TextView sizeLine = new TextView(activity);
            sizeLine.setText(activity.getString(R.string.export_stats_size,
                    Formatter.formatShortFileSize(activity, folderSizeBytes)));
            sizeLine.setTextColor(activity.getColor(R.color.subtle));
            sizeLine.setTextSize(13f);
            card.addView(sizeLine);
        }
        LinearLayout.LayoutParams cardLp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        cardLp.bottomMargin = dp(density, 12);
        root.addView(card, cardLp);

        final AlertDialog[] dialogRef = new AlertDialog[1];

        // Quick Rename (when opened from Library)
        if (activity instanceof FileManager && modelFolder != null && modelFolder.isDirectory()) {
            Button renameBtn = makeSecondaryButton(activity, density, activity.getString(R.string.rename_model));
            renameBtn.setOnClickListener(v -> {
                if (modelFolder.getParentFile() != null) {
                    if (dialogRef[0] != null) dialogRef[0].dismiss();
                    new RenameDialog((FileManager) activity, modelFolder.getParentFile().getAbsolutePath(),
                            modelFolder.getName());
                }
            });
            LinearLayout.LayoutParams renLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            renLp.bottomMargin = dp(density, 10);
            root.addView(renameBtn, renLp);
        }

        // Export formats header
        TextView fmtHeader = new TextView(activity);
        fmtHeader.setText(R.string.export_choose_format);
        fmtHeader.setTextColor(activity.getColor(R.color.ink));
        fmtHeader.setTextSize(14f);
        fmtHeader.setTypeface(null, Typeface.BOLD);
        fmtHeader.setPadding(0, dp(density, 4), 0, dp(density, 6));
        root.addView(fmtHeader);

        final AlertDialog dialog = new AlertDialog.Builder(activity)
                .setView(scroll)
                .setNegativeButton(R.string.export_done, null)
                .create();
        dialogRef[0] = dialog;
        if (dialog.getWindow() != null) {
            dialog.getWindow().setBackgroundDrawable(activity.getDrawable(R.drawable.background_dialog));
        }

        for (ExportFormat fmt : ExportFormat.values()) {
            LinearLayout row = new LinearLayout(activity);
            row.setOrientation(LinearLayout.VERTICAL);
            row.setPadding(dp(density, 12), dp(density, 10), dp(density, 12), dp(density, 10));
            GradientDrawable rowBg = new GradientDrawable();
            rowBg.setColor(activity.getColor(R.color.panel));
            rowBg.setCornerRadius(dp(density, 8));
            row.setBackground(rowBg);

            TextView fmtTitle = new TextView(activity);
            fmtTitle.setText(fmt.titleRes);
            fmtTitle.setTextColor(activity.getColor(R.color.ink));
            fmtTitle.setTextSize(15f);
            fmtTitle.setTypeface(null, Typeface.BOLD);
            row.addView(fmtTitle);

            TextView fmtDesc = new TextView(activity);
            fmtDesc.setText(fmt.subtitleRes);
            fmtDesc.setTextColor(activity.getColor(R.color.subtle));
            fmtDesc.setTextSize(12f);
            fmtDesc.setPadding(0, dp(density, 2), 0, dp(density, 6));
            row.addView(fmtDesc);

            LinearLayout actions = new LinearLayout(activity);
            actions.setOrientation(LinearLayout.HORIZONTAL);
            actions.setGravity(Gravity.END);

            Button saveBtn = makePrimaryButton(activity, density, activity.getString(R.string.export_save_device));
            saveBtn.setOnClickListener(v -> {
                dialog.dismiss();
                if (listener != null) listener.onExportSave(fmt);
            });
            LinearLayout.LayoutParams saveLp = new LinearLayout.LayoutParams(
                    0, dp(density, 40), 1f);
            saveLp.setMarginEnd(dp(density, 6));
            actions.addView(saveBtn, saveLp);

            Button shareBtn = makeSecondaryButton(activity, density, activity.getString(R.string.export_share));
            shareBtn.setOnClickListener(v -> {
                dialog.dismiss();
                if (listener != null) listener.onExportShare(fmt);
            });
            LinearLayout.LayoutParams shareLp = new LinearLayout.LayoutParams(
                    0, dp(density, 40), 1f);
            actions.addView(shareBtn, shareLp);

            row.addView(actions);
            LinearLayout.LayoutParams rowLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            rowLp.bottomMargin = gap;
            root.addView(row, rowLp);
        }

        // Extra media actions (Viewer mode)
        if (includeViewerMedia) {
            TextView mediaHeader = new TextView(activity);
            mediaHeader.setText(R.string.share_via);
            mediaHeader.setTextColor(activity.getColor(R.color.ink));
            mediaHeader.setTextSize(14f);
            mediaHeader.setTypeface(null, Typeface.BOLD);
            mediaHeader.setPadding(0, dp(density, 8), 0, dp(density, 6));
            root.addView(mediaHeader);

            LinearLayout mediaRow = new LinearLayout(activity);
            mediaRow.setOrientation(LinearLayout.HORIZONTAL);

            Button shotBtn = makeSecondaryButton(activity, density, activity.getString(R.string.screenshot));
            shotBtn.setOnClickListener(v -> {
                dialog.dismiss();
                if (listener != null) listener.onScreenshot();
            });
            LinearLayout.LayoutParams m1 = new LinearLayout.LayoutParams(0, dp(density, 44), 1f);
            m1.setMarginEnd(dp(density, 6));
            mediaRow.addView(shotBtn, m1);

            Button vidBtn = makeSecondaryButton(activity, density, activity.getString(R.string.videoshot));
            vidBtn.setOnClickListener(v -> {
                dialog.dismiss();
                if (listener != null) listener.onVideo();
            });
            LinearLayout.LayoutParams m2 = new LinearLayout.LayoutParams(0, dp(density, 44), 1f);
            mediaRow.addView(vidBtn, m2);

            LinearLayout.LayoutParams mrLp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            mrLp.bottomMargin = gap;
            root.addView(mediaRow, mrLp);
        }

        Button sfBtn = makeSecondaryButton(activity, density, activity.getString(R.string.sketchfab_dialog_title));
        sfBtn.setOnClickListener(v -> {
            dialog.dismiss();
            if (listener != null) listener.onSketchfab();
        });
        root.addView(sfBtn, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(density, 44)));

        dialog.show();
    }

    public static File runExportToTemp(File modelObjFile, ExportFormat format) {
        if (modelObjFile == null || format == null) return null;
        File folder = modelObjFile.isFile() ? modelObjFile.getParentFile() : modelObjFile;
        if (folder == null || !folder.isDirectory()) return null;

        if (format == ExportFormat.OBJ_ZIP) {
            String zip = Exporter.compressModel(folder);
            File zf = new File(zip);
            return zf.isFile() && zf.length() > 0 ? zf : null;
        }

        File actualObj = modelObjFile.isFile() ? modelObjFile : AbstractActivity.getModel(folder);
        if (actualObj == null || !actualObj.isFile()) return null;

        String outName = ExportFormat.sanitizeFilename(folder.getName(), format.extension);
        File outFile = new File(AbstractActivity.getTempPath(), outName);
        if (outFile.exists()) {
            outFile.delete();
        }
        boolean ok = JNI.exportModel(
                actualObj.getAbsolutePath().getBytes(),
                outFile.getAbsolutePath().getBytes(),
                format.nativeFormatId);
        return (ok && outFile.isFile() && outFile.length() > 0) ? outFile : null;
    }

    private static Button makePrimaryButton(Activity activity, float density, String text) {
        Button b = new Button(activity);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextSize(13f);
        b.setTextColor(activity.getColor(R.color.canvas));
        b.setPadding(dp(density, 8), 0, dp(density, 8), 0);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(activity.getColor(R.color.accent));
        bg.setCornerRadius(dp(density, 6));
        b.setBackground(bg);
        return b;
    }

    private static Button makeSecondaryButton(Activity activity, float density, String text) {
        Button b = new Button(activity);
        b.setText(text);
        b.setAllCaps(false);
        b.setTextSize(13f);
        b.setTextColor(activity.getColor(R.color.ink));
        b.setPadding(dp(density, 8), 0, dp(density, 8), 0);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(activity.getColor(R.color.canvas));
        bg.setStroke(dp(density, 1), activity.getColor(R.color.divider));
        bg.setCornerRadius(dp(density, 6));
        b.setBackground(bg);
        return b;
    }

    private static long computeFolderSize(File folder) {
        if (folder == null || !folder.exists()) return 0;
        if (folder.isFile()) return folder.length();
        long total = 0;
        File[] children = folder.listFiles();
        if (children != null) {
            for (File f : children) {
                if (f.isFile()) total += f.length();
            }
        }
        return total;
    }

    private static int dp(float density, int value) {
        return Math.round(value * density);
    }
}
