package com.lvonasek.arcore3dscanner.main;

import android.app.ActivityManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.text.TextUtils;
import android.view.View;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.ai.PowerGovernor;
import com.lvonasek.arcore3dscanner.ui.AbstractActivity;
import com.lvonasek.arcore3dscanner.ui.ScanPreset;

public final class Indicators implements Runnable {
    private static final int[] BATTERIES = {
            R.drawable.ic_battery_0, R.drawable.ic_battery_20, R.drawable.ic_battery_40,
            R.drawable.ic_battery_60, R.drawable.ic_battery_80, R.drawable.ic_battery_100
    };

    private final ActivityManager activityManager;
    private final ActivityManager.MemoryInfo memoryInfo = new ActivityManager.MemoryInfo();
    private final AbstractActivity main;
    private final LinearLayout layout;
    private final TextView memory;
    private final TextView depth;
    private final TextView battery;
    private final TextView log;
    private final View icon;
    private String overrideMessage;
    private PowerGovernor.PowerTier currentPowerTier = PowerGovernor.PowerTier.PERFORMANCE;

    public void setPowerTier(PowerGovernor.PowerTier tier) {
        if (tier != null) {
            currentPowerTier = tier;
        }
    }

    public Indicators(AbstractActivity main) {
        this.main = main;
        layout = main.findViewById(R.id.layout_info);
        memory = main.findViewById(R.id.info_left);
        depth = main.findViewById(R.id.info_depth);
        battery = main.findViewById(R.id.info_right);
        log = main.findViewById(R.id.infolog);
        icon = main.findViewById(R.id.info_battery);
        activityManager = main.getSystemService(ActivityManager.class);

        // Main recreates the indicators on resume, even when its view hierarchy survives.
        Indicators previous = (Indicators) layout.getTag(R.id.layout_info);
        if (previous != null) {
            previous.disable();
        }
        layout.setTag(R.id.layout_info, this);
        layout.setVisibility(View.VISIBLE);
        layout.postDelayed(this, 1000);
    }

    public void disable() {
        layout.removeCallbacks(this);
        layout.setTag(R.id.layout_info, null);
        layout.setVisibility(View.GONE);
        log.setVisibility(View.GONE);
    }

    public void setOverrideMessage(String message) {
        overrideMessage = message;
        updateText("");
    }

    public static int getBatteryPercentage(Context context) {
        IntentFilter filter = new IntentFilter(Intent.ACTION_BATTERY_CHANGED);
        Intent status = context.registerReceiver(null, filter);
        if (status == null) {
            return -1;
        }
        int level = status.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
        int scale = status.getIntExtra(BatteryManager.EXTRA_SCALE, -1);
        return level < 0 || scale <= 0 ? -1 : Math.min(100, Math.round(100f * level / scale));
    }

    @Override
    public void run() {
        if (!layout.isAttachedToWindow() || main.isDestroyed() || main.isFinishing()
                || layout.getTag(R.id.layout_info) != this) {
            return;
        }
        if (layout.isShown() && layout.getWindowVisibility() == View.VISIBLE) {
            activityManager.getMemoryInfo(memoryInfo);
            long free = memoryInfo.availMem / 1048576L;
            memory.setText(main.getString(R.string.memory_badge, free));
            memory.setContentDescription(main.getString(R.string.memory_available, free));
            memory.setTextColor(main.getColor(free < 400 ? R.color.warning_text : R.color.ink));

            updateDepthBadge();

            int percent = getBatteryPercentage(main);
            battery.setVisibility(percent < 0 ? View.GONE : View.VISIBLE);
            icon.setVisibility(battery.getVisibility());
            if (percent >= 0) {
                if (currentPowerTier == PowerGovernor.PowerTier.CRITICAL_PROTECT
                        || currentPowerTier == PowerGovernor.PowerTier.THERMAL_SAVER) {
                    battery.setText(main.getString(R.string.power_badge_cool, percent));
                } else if (currentPowerTier == PowerGovernor.PowerTier.BALANCED) {
                    battery.setText(main.getString(R.string.power_badge_eco, percent));
                } else {
                    battery.setText(main.getString(R.string.battery_badge, percent));
                }
                battery.setContentDescription(main.getString(R.string.battery_percent, percent));
                boolean warn = percent < 15
                        || currentPowerTier == PowerGovernor.PowerTier.CRITICAL_PROTECT
                        || currentPowerTier == PowerGovernor.PowerTier.THERMAL_SAVER;
                battery.setTextColor(main.getColor(warn ? R.color.warning_text : R.color.ink));
                icon.setBackgroundResource(BATTERIES[(percent + 9) / 20]);
            }
            updateText(JNI.getEvent(main.getResources()));
        }
        layout.postDelayed(this, 1000);
    }

    private void updateDepthBadge() {
        if (depth == null) {
            return;
        }
        int depthMode = 0;
        int pointCount = 0;
        int trackQuality = 0;
        int trackState = 0;
        try {
            depthMode = JNI.getDepthMode();
            pointCount = JNI.getPointCount();
            trackQuality = JNI.getTrackingQuality();
            trackState = JNI.getTrackingState();
        } catch (UnsatisfiedLinkError ignored) {
            // Native methods unavailable in non-AR mode or preview.
        }
        String modeLabel = getDepthModeLabel(depthMode);
        String badgeText;
        if (pointCount > 0 && trackQuality > 0) {
            badgeText = main.getString(R.string.depth_badge_points, modeLabel,
                    ScanPreset.formatPointCount(pointCount)) + " · " + trackQuality + "%";
        } else if (pointCount > 0) {
            badgeText = main.getString(R.string.depth_badge_points, modeLabel,
                    ScanPreset.formatPointCount(pointCount));
        } else if (trackQuality > 0) {
            badgeText = modeLabel + " · " + trackQuality + "%";
        } else {
            badgeText = modeLabel;
        }
        depth.setVisibility(View.VISIBLE);
        if (!TextUtils.equals(depth.getText(), badgeText)) {
            depth.setText(badgeText);
        }
        int colorRes;
        if (trackState == 1 || trackState == 2) {
            colorRes = R.color.warning_text;
        } else if (depthMode >= 1 && pointCount > 0 && trackQuality >= 75) {
            colorRes = R.color.good_text;
        } else if (depthMode >= 1 && pointCount > 0) {
            colorRes = R.color.accent;
        } else if (depthMode >= 1) {
            colorRes = R.color.ink;
        } else {
            colorRes = R.color.subtle;
        }
        depth.setTextColor(main.getColor(colorRes));
    }

    private String getDepthModeLabel(int mode) {
        switch (mode) {
            case 7:
                return main.getString(R.string.depth_mode_ai_cpu);
            case 6:
                return main.getString(R.string.depth_mode_ai_gpu);
            case 5:
                return main.getString(R.string.depth_mode_ai_npu);
            case 4:
                return main.getString(R.string.depth_mode_enhanced);
            case 3:
                return main.getString(R.string.depth_mode_tof);
            case 2:
                return main.getString(R.string.depth_mode_auto);
            case 1:
                return main.getString(R.string.depth_mode_raw);
            default:
                return main.getString(R.string.depth_mode_sparse);
        }
    }

    private void updateText(String text) {
        String message = overrideMessage == null ? text : overrideMessage;
        log.setVisibility(TextUtils.isEmpty(message) ? View.GONE : View.VISIBLE);
        if (!TextUtils.equals(log.getText(), message)) {
            log.setText(message);
        }
    }
}
