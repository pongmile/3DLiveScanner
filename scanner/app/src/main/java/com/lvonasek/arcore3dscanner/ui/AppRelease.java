package com.lvonasek.arcore3dscanner.ui;

import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** One published version of the app, named the way .github/workflows/android.yml publishes it. */
final class AppRelease {
    private static final Pattern VERSION = Pattern.compile("(\\d{1,6})\\.(\\d{1,6})\\.(\\d{1,6})");
    private static final Pattern TAG_URL = Pattern.compile(".*/releases/tag/v([\\d.]+)");
    private static final Pattern CHECKSUM = Pattern.compile("([0-9a-fA-F]{64})(\\s.*)?", Pattern.DOTALL);

    final String version;

    private AppRelease(String version) {
        this.version = version;
    }

    /** Null unless the text is a version such as 3.2.0. */
    static AppRelease of(String version) {
        return version != null && VERSION.matcher(version).matches() ? new AppRelease(version) : null;
    }

    /** The "latest release" address redirects to the page of the newest tag. */
    static AppRelease fromTagUrl(String url) {
        Matcher matcher = TAG_URL.matcher(url == null ? "" : url);
        return matcher.matches() ? of(matcher.group(1)) : null;
    }

    /** Null unless the text starts with a SHA-256, as sha256sum writes it. */
    static String parseChecksum(String text) {
        Matcher matcher = CHECKSUM.matcher(text == null ? "" : text.trim());
        return matcher.matches() ? matcher.group(1).toLowerCase(Locale.ROOT) : null;
    }

    boolean isNewerThan(String installed) {
        AppRelease other = of(installed);
        if (other == null) return false;
        String[] a = version.split("\\.");
        String[] b = other.version.split("\\.");
        for (int i = 0; i < a.length; i++) {
            int order = Integer.compare(Integer.parseInt(a[i]), Integer.parseInt(b[i]));
            if (order != 0) return order > 0;
        }
        return false;
    }

    String fileName() {
        return "3DLiveScanner-v" + version + "-arm64.apk";
    }

    String downloadUrl(String releases) {
        return releases + "/download/v" + version + "/" + fileName();
    }
}
