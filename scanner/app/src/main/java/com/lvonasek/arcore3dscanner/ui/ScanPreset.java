package com.lvonasek.arcore3dscanner.ui;

import android.content.SharedPreferences;

/**
 * Scanning detail presets and flagship texture/HUD helpers.
 */
public enum ScanPreset {
    ULTRA("0.005", "1", "9", true),
    FINE("0.01", "2", "9", false),
    ROOM("0.02", "4", "9", false),
    FAST("0.04", "4", "9", false);

    public static final String DEFAULT_RESOLUTION = ROOM.resolution;

    private static final int FLAGSHIP_4K_RAM_MB = 7500;
    private static final int HIGH_RAM_TEXTURE_TIER_MB = 10000;

    public final String resolution;
    public final String distanceLimit;
    public final String noiseFilter;
    public final boolean fullHd;

    ScanPreset(String resolution, String distanceLimit, String noiseFilter, boolean fullHd) {
        this.resolution = resolution;
        this.distanceLimit = distanceLimit;
        this.noiseFilter = noiseFilter;
        this.fullHd = fullHd;
    }

    public String getResolution() {
        return resolution;
    }

    public String getDistanceLimit() {
        return distanceLimit;
    }

    public String getNoiseFilter() {
        return noiseFilter;
    }

    public boolean isFullHd() {
        return fullHd;
    }

    public static ScanPreset fromResolution(String value) {
        String normalized = value == null ? "" : value.trim();
        switch (normalized) {
            case "0.005":
                return ULTRA;
            case "0.01":
                return FINE;
            case "0.02":
                return ROOM;
            default:
                return FAST;
        }
    }

    public void applyTo(SharedPreferences.Editor editor, String resKey, String limitKey,
                        String noiseKey, String fullHdKey) {
        editor.putString(resKey, resolution);
        editor.putString(limitKey, distanceLimit);
        editor.putString(noiseKey, noiseFilter);
        editor.putBoolean(fullHdKey, fullHd);
    }

    public static int recommendedTextureResolution(int totalRamMb, String texturesPref) {
        if ("1".equals(texturesPref)) {
            return 2048;
        }
        return totalRamMb >= FLAGSHIP_4K_RAM_MB ? 4096 : 2048;
    }

    public static int recommendedMaxTextures(int totalRamMb, String texturesPref) {
        if ("1".equals(texturesPref)) {
            return 1;
        }
        if ("4".equals(texturesPref)) {
            return 4;
        }
        int cap = totalRamMb >= HIGH_RAM_TEXTURE_TIER_MB ? 12 : 8;
        return Math.min(Math.max(1, totalRamMb / 512), cap);
    }

    public static String formatPointCount(int count) {
        if (count <= 0) {
            return "0";
        }
        if (count < 1000) {
            return Integer.toString(count);
        }
        if (count < 99_950) {
            int tenths = (count + 50) / 100;
            return (tenths / 10) + "." + (tenths % 10) + "k";
        }
        if (count < 999_500) {
            int thousands = (count + 500) / 1000;
            return thousands + "k";
        }
        long tenthsMillions = (count + 50_000L) / 100_000L;
        return (tenthsMillions / 10) + "." + (tenthsMillions % 10) + "M";
    }
}
