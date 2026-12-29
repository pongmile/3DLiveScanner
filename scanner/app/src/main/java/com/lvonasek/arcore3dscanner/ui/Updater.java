package com.lvonasek.arcore3dscanner.ui;

import android.annotation.SuppressLint;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.content.pm.Signature;
import android.net.Uri;
import android.os.Handler;
import android.os.Looper;
import android.preference.PreferenceManager;
import android.util.Log;

import androidx.core.content.FileProvider;

import com.lvonasek.arcore3dscanner.BuildConfig;
import com.lvonasek.arcore3dscanner.R;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.security.GeneralSecurityException;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Locale;

/**
 * Finds, downloads and installs newer releases of the app. It outlives the screens, so a download
 * continues when a screen is recreated. Public methods and listeners run on the main thread.
 */
final class Updater {
    enum State { IDLE, CHECKING, CURRENT, AVAILABLE, DOWNLOADING, READY, FAILED }

    static final String RELEASES = BuildConfig.RELEASES_URL;

    private static final String KEY_CHECKED = "update_checked";
    private static final String KEY_VERSION = "update_version";
    private static final long CHECK_INTERVAL_MS = 24 * 60 * 60 * 1000L;
    private static final Updater INSTANCE = new Updater();

    private final Handler main = new Handler(Looper.getMainLooper());
    private final List<Runnable> listeners = new ArrayList<>();
    private State state = State.IDLE;
    private AppRelease release;
    private long size;
    private int progress;
    private int error;
    // A job that is no longer the current one has been cancelled and must not report anything.
    private volatile int job;

    private interface Work {
        void run(int id) throws IOException, GeneralSecurityException;
    }

    /** A failure the user can be told more about than "try again". */
    private static final class UpdateException extends IOException {
        final int message;

        UpdateException(int message, String detail) {
            super(detail);
            this.message = message;
        }
    }

    private Updater() {}

    static Updater get() {
        return INSTANCE;
    }

    State getState() {
        return state;
    }

    AppRelease getRelease() {
        return release;
    }

    /** Download size in bytes, 0 when unknown. */
    long getSize() {
        return size;
    }

    int getProgress() {
        return progress;
    }

    int getError() {
        return error;
    }

    void addListener(Runnable listener) {
        listeners.add(listener);
    }

    void removeListener(Runnable listener) {
        listeners.remove(listener);
    }

    /** The newer version found by the last successful check, or null. */
    static AppRelease getKnownUpdate(Context context) {
        AppRelease known = AppRelease.of(PreferenceManager.getDefaultSharedPreferences(context)
                .getString(KEY_VERSION, null));
        return known != null && known.isNewerThan(BuildConfig.VERSION_NAME) ? known : null;
    }

    /** Looks for a new version at most once a day. */
    void checkDaily(Context context) {
        long age = System.currentTimeMillis() - PreferenceManager.getDefaultSharedPreferences(context)
                .getLong(KEY_CHECKED, 0);
        if (age < 0 || age > CHECK_INTERVAL_MS) check(context);
    }

    void check(Context context) {
        if (state == State.CHECKING || state == State.DOWNLOADING) return;
        Context app = context.getApplicationContext();
        start(State.CHECKING, R.string.update_check_failed, id -> {
            AppRelease latest = findLatest();
            boolean newer = latest.isNewerThan(BuildConfig.VERSION_NAME);
            long bytes = newer ? querySize(latest) : 0;
            File apk = new File(getFolder(app), latest.fileName());
            boolean downloaded = newer && apk.isFile();
            if (!downloaded) clean(app);
            finish(id, () -> {
                SharedPreferences.Editor e = PreferenceManager.getDefaultSharedPreferences(app).edit();
                e.putLong(KEY_CHECKED, System.currentTimeMillis());
                e.putString(KEY_VERSION, latest.version);
                e.apply();
                release = latest;
                size = bytes;
                state = !newer ? State.CURRENT : downloaded ? State.READY : State.AVAILABLE;
            });
        });
    }

    void download(Context context) {
        if (release == null || state == State.CHECKING || state == State.DOWNLOADING) return;
        Context app = context.getApplicationContext();
        AppRelease target = release;
        progress = 0;
        start(State.DOWNLOADING, R.string.update_download_failed, id -> {
            File part = null;
            try {
                clean(app);
                File folder = getFolder(app);
                if (!folder.isDirectory() && !folder.mkdirs()) throw new IOException("No space for the update");
                part = new File(folder, id + ".part");
                String url = target.downloadUrl(RELEASES);
                String expected = AppRelease.parseChecksum(readText(url + ".sha256"));
                if (expected == null || !expected.equals(fetch(url, part, id)))
                    throw new IOException("The checksum does not match");
                verify(app, part);
                // The final name exists only for a complete and verified file.
                if (id != job || !part.renameTo(new File(folder, target.fileName())))
                    throw new IOException("The download was not completed");
            } finally {
                if (part != null && part.exists() && !part.delete()) Log.w(AbstractActivity.TAG, "Update file left");
            }
            finish(id, () -> state = State.READY);
        });
    }

    void cancelDownload() {
        if (state != State.DOWNLOADING) return;
        job++;
        state = State.AVAILABLE;
        notifyListeners();
    }

    /** Opens the Android installer. It asks for confirmation, and for permission the first time. */
    void install(Context context) {
        File apk = release == null ? null : new File(getFolder(context), release.fileName());
        if (apk == null || !apk.isFile()) {
            // Android may clear the cache at any time.
            state = State.IDLE;
            check(context);
            return;
        }
        Uri uri = FileProvider.getUriForFile(context, context.getPackageName() + ".provider", apk);
        try {
            context.startActivity(new Intent(Intent.ACTION_VIEW)
                    .setDataAndType(uri, "application/vnd.android.package-archive")
                    .addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
        } catch (RuntimeException e) {
            Log.e(AbstractActivity.TAG, "Cannot open the installer", e);
            error = R.string.update_install_failed;
            state = State.FAILED;
            notifyListeners();
        }
    }

    private void start(State running, int failure, Work work) {
        int id = ++job;
        state = running;
        notifyListeners();
        new Thread(() -> {
            try {
                work.run(id);
            } catch (IOException | GeneralSecurityException | RuntimeException e) {
                Log.w(AbstractActivity.TAG, "Update failed", e);
                int message = e instanceof UpdateException ? ((UpdateException) e).message : failure;
                finish(id, () -> {
                    error = message;
                    state = State.FAILED;
                });
            }
        }, "app-update").start();
    }

    private void finish(int id, Runnable change) {
        main.post(() -> {
            if (id != job) return;
            change.run();
            notifyListeners();
        });
    }

    private void notifyListeners() {
        for (Runnable listener : new ArrayList<>(listeners)) listener.run();
    }

    private static File getFolder(Context context) {
        return new File(context.getCacheDir(), "updates");
    }

    private static void clean(Context context) {
        File[] files = getFolder(context).listFiles();
        if (files == null) return;
        for (File file : files)
            if (!file.delete()) Log.w(AbstractActivity.TAG, "Old update file left");
    }

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection connection = (HttpURLConnection) new URL(url).openConnection();
        connection.setConnectTimeout(15000);
        connection.setReadTimeout(30000);
        // The default agent would name the phone model.
        connection.setRequestProperty("User-Agent", "3DLiveScanner");
        connection.setRequestProperty("Accept-Encoding", "identity");
        return connection;
    }

    private static void requireOk(HttpURLConnection connection) throws IOException {
        if (connection.getResponseCode() != HttpURLConnection.HTTP_OK)
            throw new IOException("HTTP " + connection.getResponseCode());
    }

    // The redirect needs no API, whose hourly limit is shared by everyone behind a mobile network.
    private static AppRelease findLatest() throws IOException {
        HttpURLConnection connection = open(RELEASES + "/latest");
        try {
            connection.setInstanceFollowRedirects(false);
            connection.setRequestMethod("HEAD");
            int code = connection.getResponseCode();
            AppRelease latest = AppRelease.fromTagUrl(connection.getHeaderField("Location"));
            if (latest == null) throw new IOException("No release found, HTTP " + code);
            return latest;
        } finally {
            connection.disconnect();
        }
    }

    private static long querySize(AppRelease release) throws IOException {
        HttpURLConnection connection = open(release.downloadUrl(RELEASES));
        try {
            connection.setRequestMethod("HEAD");
            requireOk(connection);
            return Math.max(0, connection.getContentLengthLong());
        } finally {
            connection.disconnect();
        }
    }

    private static String readText(String url) throws IOException {
        HttpURLConnection connection = open(url);
        try {
            requireOk(connection);
            ByteArrayOutputStream text = new ByteArrayOutputStream();
            try (InputStream input = connection.getInputStream()) {
                byte[] buffer = new byte[1024];
                for (int read; text.size() < 4096 && (read = input.read(buffer)) > 0; )
                    text.write(buffer, 0, read);
            }
            return text.toString("UTF-8");
        } finally {
            connection.disconnect();
        }
    }

    /** Returns the SHA-256 of what was written. */
    private String fetch(String url, File file, int id) throws IOException, GeneralSecurityException {
        MessageDigest digest = MessageDigest.getInstance("SHA-256");
        HttpURLConnection connection = open(url);
        try {
            requireOk(connection);
            long total = connection.getContentLengthLong();
            long done = 0;
            int shown = 0;
            try (InputStream input = connection.getInputStream(); OutputStream output = new FileOutputStream(file)) {
                byte[] buffer = new byte[64 * 1024];
                for (int read; (read = input.read(buffer)) >= 0; ) {
                    if (id != job) throw new IOException("Cancelled");
                    output.write(buffer, 0, read);
                    digest.update(buffer, 0, read);
                    done += read;
                    int percent = total > 0 ? (int) Math.min(100, done * 100 / total) : 0;
                    if (percent != shown) {
                        shown = percent;
                        finish(id, () -> progress = percent);
                    }
                }
            }
        } finally {
            connection.disconnect();
        }
        StringBuilder hex = new StringBuilder();
        for (byte b : digest.digest()) hex.append(String.format(Locale.ROOT, "%02x", b));
        return hex.toString();
    }

    // Android itself refuses a foreign signature. This only explains it before the installer opens.
    // GET_SIGNATURES is the one flag that reports the signature of a file on every Android version.
    @SuppressWarnings("deprecation")
    @SuppressLint("PackageManagerGetSignatures")
    private static void verify(Context context, File apk) throws IOException {
        PackageManager manager = context.getPackageManager();
        PackageInfo update = manager.getPackageArchiveInfo(apk.getAbsolutePath(), PackageManager.GET_SIGNATURES);
        if (update == null || !context.getPackageName().equals(update.packageName))
            throw new IOException("The file is not this app");
        try {
            Signature[] own = manager.getPackageInfo(context.getPackageName(), PackageManager.GET_SIGNATURES).signatures;
            if (own != null && update.signatures != null && !Arrays.equals(own, update.signatures))
                throw new UpdateException(R.string.update_other_signature, "Signed with another key");
        } catch (PackageManager.NameNotFoundException e) {
            throw new IOException(e);
        }
    }
}
