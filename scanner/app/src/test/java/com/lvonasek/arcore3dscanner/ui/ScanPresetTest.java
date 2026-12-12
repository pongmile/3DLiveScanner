package com.lvonasek.arcore3dscanner.ui;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class ScanPresetTest {

    @Test
    public void fromResolutionMapsKnownValuesAndFallbacks() {
        assertEquals(ScanPreset.ULTRA, ScanPreset.fromResolution("0.005"));
        assertEquals(ScanPreset.ULTRA, ScanPreset.fromResolution(" 0.005 "));
        assertEquals(ScanPreset.FINE, ScanPreset.fromResolution("0.01"));
        assertEquals(ScanPreset.ROOM, ScanPreset.fromResolution("0.02"));
        assertEquals(ScanPreset.FAST, ScanPreset.fromResolution("0.04"));
        assertEquals(ScanPreset.FAST, ScanPreset.fromResolution("0.08"));
        assertEquals(ScanPreset.FAST, ScanPreset.fromResolution(null));
        assertEquals(ScanPreset.FAST, ScanPreset.fromResolution(""));
        assertEquals(ScanPreset.FAST, ScanPreset.fromResolution("invalid"));
    }

    @Test
    public void presetParametersMatchExpectedProfiles() {
        assertEquals("0.02", ScanPreset.DEFAULT_RESOLUTION);

        assertEquals("0.005", ScanPreset.ULTRA.getResolution());
        assertEquals("1", ScanPreset.ULTRA.getDistanceLimit());
        assertEquals("9", ScanPreset.ULTRA.getNoiseFilter());
        assertTrue(ScanPreset.ULTRA.isFullHd());

        assertEquals("0.01", ScanPreset.FINE.getResolution());
        assertEquals("2", ScanPreset.FINE.getDistanceLimit());
        assertEquals("9", ScanPreset.FINE.getNoiseFilter());
        assertFalse(ScanPreset.FINE.isFullHd());

        assertEquals("0.02", ScanPreset.ROOM.getResolution());
        assertEquals("4", ScanPreset.ROOM.getDistanceLimit());
        assertEquals("9", ScanPreset.ROOM.getNoiseFilter());
        assertFalse(ScanPreset.ROOM.isFullHd());

        assertEquals("0.04", ScanPreset.FAST.getResolution());
        assertEquals("4", ScanPreset.FAST.getDistanceLimit());
        assertEquals("9", ScanPreset.FAST.getNoiseFilter());
        assertFalse(ScanPreset.FAST.isFullHd());
    }

    @Test
    public void recommendedTextureResolutionScalesForFlagshipRam() {
        assertEquals(2048, ScanPreset.recommendedTextureResolution(4096, "4"));
        assertEquals(2048, ScanPreset.recommendedTextureResolution(6144, "4"));
        assertEquals(2048, ScanPreset.recommendedTextureResolution(7499, "-1"));
        assertEquals(4096, ScanPreset.recommendedTextureResolution(7500, "4"));
        assertEquals(4096, ScanPreset.recommendedTextureResolution(8192, "4"));
        assertEquals(4096, ScanPreset.recommendedTextureResolution(12288, "4"));
        assertEquals(4096, ScanPreset.recommendedTextureResolution(16384, "-1"));
        assertEquals(4096, ScanPreset.recommendedTextureResolution(8192, null));

        // Minimal single-texture mode stays at 2048 even on high-RAM flagships.
        assertEquals(2048, ScanPreset.recommendedTextureResolution(8192, "1"));
        assertEquals(2048, ScanPreset.recommendedTextureResolution(12288, "1"));
        assertEquals(2048, ScanPreset.recommendedTextureResolution(16384, "1"));
    }

    @Test
    public void recommendedMaxTexturesRespectsUserPreferenceAndRam() {
        assertEquals(1, ScanPreset.recommendedMaxTextures(4096, "1"));
        assertEquals(1, ScanPreset.recommendedMaxTextures(8192, "1"));
        assertEquals(1, ScanPreset.recommendedMaxTextures(12288, "1"));
        assertEquals(1, ScanPreset.recommendedMaxTextures(16384, "1"));

        assertEquals(4, ScanPreset.recommendedMaxTextures(4096, "4"));
        assertEquals(4, ScanPreset.recommendedMaxTextures(8192, "4"));
        assertEquals(4, ScanPreset.recommendedMaxTextures(12288, "4"));
        assertEquals(4, ScanPreset.recommendedMaxTextures(16384, "4"));

        assertEquals(1, ScanPreset.recommendedMaxTextures(0, "-1"));
        assertEquals(4, ScanPreset.recommendedMaxTextures(2048, "-1"));
        assertEquals(8, ScanPreset.recommendedMaxTextures(4096, "-1"));
        assertEquals(8, ScanPreset.recommendedMaxTextures(8192, "-1"));
        assertEquals(12, ScanPreset.recommendedMaxTextures(12288, "-1"));
        assertEquals(12, ScanPreset.recommendedMaxTextures(16384, "-1"));
        assertEquals(12, ScanPreset.recommendedMaxTextures(12288, null));
    }

    @Test
    public void formatPointCountFormatsSmallAndLargeCounts() {
        assertEquals("0", ScanPreset.formatPointCount(-5));
        assertEquals("0", ScanPreset.formatPointCount(0));
        assertEquals("42", ScanPreset.formatPointCount(42));
        assertEquals("850", ScanPreset.formatPointCount(850));
        assertEquals("999", ScanPreset.formatPointCount(999));
        assertEquals("1.0k", ScanPreset.formatPointCount(1000));
        assertEquals("12.5k", ScanPreset.formatPointCount(12450));
        assertEquals("99.9k", ScanPreset.formatPointCount(99949));
        assertEquals("100k", ScanPreset.formatPointCount(99950));
        assertEquals("105k", ScanPreset.formatPointCount(105000));
        assertEquals("1.3M", ScanPreset.formatPointCount(1250000));
    }
}
