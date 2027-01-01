package com.lvonasek.arcore3dscanner.ai;

import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.Build;
import android.os.PowerManager;

import java.util.Locale;

/**
 * Adapts depth processing resolution, bilateral filter radius, and local AI cadence
 * dynamically in response to thermal pressure, battery level, charging state, and
 * Android Battery Saver mode without interrupting an active scan.
 */
public final class PowerGovernor {

    public enum PowerTier {
        PERFORMANCE,
        BALANCED,
        THERMAL_SAVER,
        CRITICAL_PROTECT
    }

    public enum PowerModePref {
        AUTO,
        PERFORMANCE,
        SAVER;

        public static PowerModePref fromString(String value) {
            if (value == null) return AUTO;
            switch (value.trim().toLowerCase(Locale.US)) {
                case "performance":
                    return PERFORMANCE;
                case "saver":
                    return SAVER;
                default:
                    return AUTO;
            }
        }
    }

    public static final class ThermalState {
        public final int thermalStatus; // PowerManager.THERMAL_STATUS_* (0..6)
        public final int batteryPercent; // 0..100, or -1 if unknown
        public final boolean charging;
        public final boolean powerSaveMode;

        public ThermalState(int thermalStatus, int batteryPercent,
                            boolean charging, boolean powerSaveMode) {
            this.thermalStatus = Math.max(0, thermalStatus);
            this.batteryPercent = batteryPercent;
            this.charging = charging;
            this.powerSaveMode = powerSaveMode;
        }
    }

    public static final class Decision {
        public final PowerTier tier;
        public final boolean guidedEnabled;
        public final boolean temporalEnabled;
        public final boolean aiEnabled;
        public final int bilateralRadius;
        public final int maxDepthWidth;
        public final int aiIntervalMs;
        public final boolean thermalWarning;
        public final boolean batteryWarning;

        public Decision(PowerTier tier, boolean guidedEnabled, boolean temporalEnabled,
                        boolean aiEnabled, int bilateralRadius, int maxDepthWidth,
                        int aiIntervalMs, boolean thermalWarning, boolean batteryWarning) {
            this.tier = tier;
            this.guidedEnabled = guidedEnabled;
            this.temporalEnabled = temporalEnabled;
            this.aiEnabled = aiEnabled;
            this.bilateralRadius = bilateralRadius;
            this.maxDepthWidth = maxDepthWidth;
            this.aiIntervalMs = aiIntervalMs;
            this.thermalWarning = thermalWarning;
            this.batteryWarning = batteryWarning;
        }
    }

    private PowerGovernor() {}

    public static ThermalState sample(Context context) {
        int thermal = 0;
        boolean powerSave = false;
        PowerManager pm = (PowerManager) context.getSystemService(Context.POWER_SERVICE);
        if (pm != null) {
            powerSave = pm.isPowerSaveMode();
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                thermal = pm.getCurrentThermalStatus();
            }
        }

        int pct = -1;
        boolean charging = false;
        Intent battery = context.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (battery != null) {
            int level = battery.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            int scale = battery.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
            if (level >= 0 && scale > 0) {
                pct = Math.min(100, Math.round(100f * level / scale));
            }
            int plugged = battery.getIntExtra(BatteryManager.EXTRA_PLUGGED, 0);
            charging = plugged != 0;
        }
        return new ThermalState(thermal, pct, charging, powerSave);
    }

    public static Decision evaluate(DeviceProfile profile,
                                    ThermalState state,
                                    PowerModePref pref,
                                    boolean userEnhance,
                                    boolean userAiReady) {
        int baseRadius = profile != null ? profile.adaptive.bilateralRadius : 1;
        int baseWidth = profile != null ? profile.adaptive.maxDepthWidth : 480;
        int baseAiMs = profile != null ? profile.adaptive.aiIntervalMs : 250;
        PowerModePref mode = pref == null ? PowerModePref.AUTO : pref;

        int thermal = state.thermalStatus;
        int bat = state.batteryPercent;
        boolean lowCritical = !state.charging && bat >= 0 && bat < 8;
        boolean lowSevere = !state.charging && bat >= 0 && bat < 15;
        boolean lowModerate = !state.charging && bat >= 0 && bat < 25;

        // Hardware thermal protection always takes precedence over user preference.
        PowerTier tier;
        if (thermal >= 4 || lowCritical) {
            tier = PowerTier.CRITICAL_PROTECT;
        } else if (thermal == 3 || lowSevere) {
            tier = PowerTier.THERMAL_SAVER;
        } else if (mode == PowerModePref.SAVER || state.powerSaveMode || thermal == 2 || lowModerate) {
            tier = PowerTier.BALANCED;
        } else {
            tier = PowerTier.PERFORMANCE;
        }

        boolean thermalWarn = thermal >= 3;
        boolean batteryWarn = lowSevere;

        switch (tier) {
            case CRITICAL_PROTECT:
                return new Decision(
                        tier,
                        false,
                        userEnhance,
                        false,
                        1,
                        Math.min(baseWidth, 320),
                        Math.max(baseAiMs * 4, 1000),
                        thermalWarn,
                        batteryWarn
                );
            case THERMAL_SAVER:
                return new Decision(
                        tier,
                        userEnhance,
                        userEnhance,
                        userAiReady && state.charging,
                        1,
                        Math.min(baseWidth, 360),
                        Math.max(baseAiMs * 3, 600),
                        thermalWarn,
                        batteryWarn
                );
            case BALANCED:
                return new Decision(
                        tier,
                        userEnhance,
                        userEnhance,
                        userAiReady,
                        1,
                        Math.min(baseWidth, 480),
                        Math.max(baseAiMs * 2, 260),
                        false,
                        false
                );
            default:
                return new Decision(
                        tier,
                        userEnhance,
                        userEnhance,
                        userAiReady,
                        baseRadius,
                        baseWidth,
                        baseAiMs,
                        false,
                        false
                );
        }
    }
}
