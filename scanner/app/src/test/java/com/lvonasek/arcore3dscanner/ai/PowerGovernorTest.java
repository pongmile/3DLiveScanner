package com.lvonasek.arcore3dscanner.ai;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class PowerGovernorTest {

    private final DeviceProfile s26Ultra = new DeviceProfile(
            "samsung", "SM-S948B", "SM8850", "qcom", "canoe",
            12288, 412, 1440, 3120);

    @Test
    public void normalConditionsRunFullPerformance() {
        PowerGovernor.ThermalState state = new PowerGovernor.ThermalState(0, 85, false, false);
        PowerGovernor.Decision d = PowerGovernor.evaluate(
                s26Ultra, state, PowerGovernor.PowerModePref.AUTO, true, true);
        assertEquals(PowerGovernor.PowerTier.PERFORMANCE, d.tier);
        assertTrue(d.guidedEnabled);
        assertTrue(d.temporalEnabled);
        assertTrue(d.aiEnabled);
        assertEquals(2, d.bilateralRadius);
        assertEquals(640, d.maxDepthWidth);
        assertFalse(d.thermalWarning);
        assertFalse(d.batteryWarning);
    }

    @Test
    public void saverAndModerateHeatScaleToBalanced() {
        PowerGovernor.ThermalState moderate = new PowerGovernor.ThermalState(2, 70, false, false);
        PowerGovernor.Decision d = PowerGovernor.evaluate(
                s26Ultra, moderate, PowerGovernor.PowerModePref.AUTO, true, true);
        assertEquals(PowerGovernor.PowerTier.BALANCED, d.tier);
        assertEquals(1, d.bilateralRadius);
        assertEquals(480, d.maxDepthWidth);
        assertTrue(d.aiIntervalMs >= 240);

        PowerGovernor.ThermalState cool = new PowerGovernor.ThermalState(0, 90, false, false);
        PowerGovernor.Decision saver = PowerGovernor.evaluate(
                s26Ultra, cool, PowerGovernor.PowerModePref.SAVER, true, true);
        assertEquals(PowerGovernor.PowerTier.BALANCED, saver.tier);
    }

    @Test
    public void severeThermalAlwaysOverridesPerformanceMode() {
        PowerGovernor.ThermalState severe = new PowerGovernor.ThermalState(3, 80, false, false);
        PowerGovernor.Decision d = PowerGovernor.evaluate(
                s26Ultra, severe, PowerGovernor.PowerModePref.PERFORMANCE, true, true);
        assertEquals(PowerGovernor.PowerTier.THERMAL_SAVER, d.tier);
        assertFalse(d.aiEnabled);
        assertEquals(360, d.maxDepthWidth);
        assertTrue(d.thermalWarning);

        PowerGovernor.ThermalState critical = new PowerGovernor.ThermalState(4, 80, false, false);
        PowerGovernor.Decision dc = PowerGovernor.evaluate(
                s26Ultra, critical, PowerGovernor.PowerModePref.PERFORMANCE, true, true);
        assertEquals(PowerGovernor.PowerTier.CRITICAL_PROTECT, dc.tier);
        assertFalse(dc.guidedEnabled);
        assertFalse(dc.aiEnabled);
        assertTrue(dc.thermalWarning);
    }

    @Test
    public void lowBatteryThrottlesOnlyWhenNotCharging() {
        PowerGovernor.ThermalState low = new PowerGovernor.ThermalState(0, 12, false, false);
        PowerGovernor.Decision d = PowerGovernor.evaluate(
                s26Ultra, low, PowerGovernor.PowerModePref.AUTO, true, true);
        assertEquals(PowerGovernor.PowerTier.THERMAL_SAVER, d.tier);
        assertTrue(d.batteryWarning);
        assertFalse(d.aiEnabled);

        PowerGovernor.ThermalState charging = new PowerGovernor.ThermalState(0, 12, true, false);
        PowerGovernor.Decision dc = PowerGovernor.evaluate(
                s26Ultra, charging, PowerGovernor.PowerModePref.AUTO, true, true);
        assertEquals(PowerGovernor.PowerTier.PERFORMANCE, dc.tier);
        assertFalse(dc.batteryWarning);
        assertTrue(dc.aiEnabled);
    }
}
