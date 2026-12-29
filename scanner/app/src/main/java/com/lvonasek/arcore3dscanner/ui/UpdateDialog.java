package com.lvonasek.arcore3dscanner.ui;

import android.app.Activity;
import android.app.AlertDialog;
import android.text.format.Formatter;
import android.view.View;
import android.widget.Button;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.widget.Toast;

import com.lvonasek.arcore3dscanner.BuildConfig;
import com.lvonasek.arcore3dscanner.R;

/** Shows what the {@link Updater} is doing. Closing it does not stop a download. */
final class UpdateDialog {
    private final Activity activity;
    private final Updater updater = Updater.get();
    private final Runnable listener = this::update;
    private final AlertDialog dialog;
    private final TextView message;
    private final ProgressBar progress;
    private final Button primary;
    private final Button secondary;
    private boolean downloading;

    UpdateDialog(Activity activity) {
        this.activity = activity;
        dialog = new AlertDialog.Builder(activity).setView(R.layout.dialog_update).create();
        if (dialog.getWindow() != null)
            dialog.getWindow().setBackgroundDrawable(activity.getDrawable(R.drawable.background_dialog));
        dialog.setCanceledOnTouchOutside(false);
        dialog.setOnDismissListener(d -> updater.removeListener(listener));
        dialog.show();
        message = dialog.findViewById(R.id.update_message);
        progress = dialog.findViewById(R.id.update_progress);
        primary = dialog.findViewById(R.id.update_primary);
        secondary = dialog.findViewById(R.id.update_secondary);

        updater.addListener(listener);
        updater.check(activity);
        update();
    }

    boolean isShowing() {
        return dialog.isShowing();
    }

    void dismiss() {
        dialog.dismiss();
    }

    private void update() {
        Updater.State state = updater.getState();
        boolean busy = state == Updater.State.CHECKING || state == Updater.State.DOWNLOADING;
        progress.setVisibility(busy ? View.VISIBLE : View.GONE);
        progress.setIndeterminate(state == Updater.State.CHECKING || updater.getProgress() == 0);
        progress.setProgress(updater.getProgress());

        String version = updater.getRelease() == null ? "" : updater.getRelease().version;
        switch (state) {
            case IDLE:
            case CHECKING:
                message.setText(R.string.update_checking);
                setButtons(0, null, android.R.string.cancel, this::dismiss);
                break;
            case CURRENT:
                message.setText(activity.getString(R.string.update_current, BuildConfig.VERSION_NAME));
                setButtons(android.R.string.ok, this::dismiss, 0, null);
                break;
            case AVAILABLE:
                String size = updater.getSize() > 0 ? Formatter.formatShortFileSize(activity, updater.getSize()) : "?";
                message.setText(activity.getString(R.string.update_available, version, BuildConfig.VERSION_NAME, size));
                setButtons(R.string.update_download, () -> updater.download(activity), R.string.update_later, this::dismiss);
                break;
            case DOWNLOADING:
                message.setText(activity.getString(R.string.update_downloading, version, updater.getProgress()));
                setButtons(0, null, android.R.string.cancel, updater::cancelDownload);
                break;
            case READY:
                message.setText(activity.getString(R.string.update_ready, version));
                setButtons(R.string.update_install, this::install, R.string.update_later, this::dismiss);
                break;
            case FAILED:
                message.setText(updater.getError());
                setButtons(R.string.update_retry, () -> updater.check(activity), R.string.update_page,
                        () -> AbstractActivity.openURL(activity, Updater.RELEASES));
                break;
        }

        // Continue to the installer by itself, but only while the user is still looking at the download.
        boolean finished = downloading && state == Updater.State.READY;
        downloading = state == Updater.State.DOWNLOADING;
        if (finished && message.hasWindowFocus()) install();
    }

    private void install() {
        // Installing ends the app, and with it a scan that is still being processed.
        if (Service.getRunning(activity) > Service.SERVICE_NOT_RUNNING)
            Toast.makeText(activity, R.string.update_busy, Toast.LENGTH_LONG).show();
        else
            updater.install(activity);
    }

    private void setButtons(int primaryText, Runnable primaryAction, int secondaryText, Runnable secondaryAction) {
        setButton(primary, primaryText, primaryAction);
        setButton(secondary, secondaryText, secondaryAction);
    }

    private static void setButton(Button button, int text, Runnable action) {
        button.setVisibility(action == null ? View.GONE : View.VISIBLE);
        if (action == null) return;
        button.setText(text);
        button.setOnClickListener(v -> action.run());
    }
}
