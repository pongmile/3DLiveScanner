package com.lvonasek.arcore3dscanner.ui;

import android.app.Activity;
import android.app.AlertDialog;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.ai.AiModelManager;
import com.lvonasek.arcore3dscanner.ai.DeviceProfile;

import java.io.IOException;
import java.util.List;

/**
 * Dialog allowing users to inspect detected hardware acceleration and download or remove
 * local on-device AI depth models stored inside app-private storage.
 */
final class AiModelDialog {
    private AiModelDialog() {}

    static void show(Activity activity, Runnable onChanged) {
        DeviceProfile profile = DeviceProfile.detect(activity);
        List<AiModelManager.ModelSpec> catalog = AiModelManager.getCatalog();
        CharSequence[] items = new CharSequence[catalog.size()];
        for (int i = 0; i < catalog.size(); ++i) {
            AiModelManager.ModelSpec spec = catalog.get(i);
            boolean installed = AiModelManager.isModelInstalled(activity, spec.id);
            boolean rec = spec.id.equals(profile.adaptive.recommendedModelId);
            String state = installed
                    ? activity.getString(R.string.ai_model_installed)
                    : activity.getString(R.string.ai_model_not_installed);
            String suffix = rec ? " · " + activity.getString(R.string.ai_model_recommended) : "";
            items[i] = spec.displayName + " (" + spec.approxSizeMb + " MB)\n" + state + suffix;
        }

        AlertDialog dlg = new AlertDialog.Builder(activity)
                .setTitle(activity.getString(R.string.ai_model_dialog_title, profile.adaptive.hardwareSummary))
                .setItems(items, (dialog, which) -> {
                    AiModelManager.ModelSpec chosen = catalog.get(which);
                    if (AiModelManager.isModelInstalled(activity, chosen.id)) {
                        confirmDelete(activity, chosen, onChanged);
                    } else {
                        download(activity, chosen, onChanged);
                    }
                })
                .setNegativeButton(android.R.string.cancel, null)
                .create();
        GlassStyle.applyDialogGlass(dlg, activity);
        dlg.show();
    }

    private static void confirmDelete(Activity activity, AiModelManager.ModelSpec spec, Runnable onChanged) {
        AlertDialog dlg = new AlertDialog.Builder(activity)
                .setTitle(spec.displayName)
                .setMessage(activity.getString(R.string.ai_model_delete_confirm, spec.displayName))
                .setPositiveButton(R.string.delete, (d, w) -> {
                    AiModelManager.deleteModel(activity, spec.id);
                    if (onChanged != null) onChanged.run();
                })
                .setNegativeButton(android.R.string.cancel, null)
                .create();
        GlassStyle.applyDialogGlass(dlg, activity);
        dlg.show();
    }

    private static void download(Activity activity, AiModelManager.ModelSpec spec, Runnable onChanged) {
        int pad = Math.round(activity.getResources().getDisplayMetrics().density * 20f);
        LinearLayout container = new LinearLayout(activity);
        container.setOrientation(LinearLayout.VERTICAL);
        container.setPadding(pad, pad, pad, pad);
        TextView label = new TextView(activity);
        label.setText(activity.getString(R.string.ai_model_downloading, spec.displayName, 0));
        ProgressBar bar = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        bar.setProgress(0);
        container.addView(label);
        container.addView(bar);

        final AlertDialog progressDialog = new AlertDialog.Builder(activity)
                .setTitle(spec.displayName)
                .setView(container)
                .setCancelable(false)
                .create();
        final Thread[] workerRef = new Thread[1];
        progressDialog.setButton(AlertDialog.BUTTON_NEGATIVE, activity.getString(android.R.string.cancel),
                (d, w) -> {
                    if (workerRef[0] != null) workerRef[0].interrupt();
                });
        GlassStyle.applyDialogGlass(progressDialog, activity);
        progressDialog.show();

        Thread t = new Thread(() -> {
            try {
                AiModelManager.downloadModel(activity.getApplicationContext(), spec, pct ->
                        activity.runOnUiThread(() -> {
                            bar.setProgress(pct);
                            label.setText(activity.getString(R.string.ai_model_downloading, spec.displayName, pct));
                        }));
                activity.runOnUiThread(() -> {
                    progressDialog.dismiss();
                    Toast.makeText(activity,
                            activity.getString(R.string.ai_model_ready, spec.displayName),
                            Toast.LENGTH_SHORT).show();
                    if (onChanged != null) onChanged.run();
                });
            } catch (IOException e) {
                activity.runOnUiThread(() -> {
                    progressDialog.dismiss();
                    Toast.makeText(activity,
                            activity.getString(R.string.ai_model_download_failed, e.getMessage()),
                            Toast.LENGTH_LONG).show();
                });
            }
        }, "AiModelDownload");
        workerRef[0] = t;
        t.start();
    }
}
