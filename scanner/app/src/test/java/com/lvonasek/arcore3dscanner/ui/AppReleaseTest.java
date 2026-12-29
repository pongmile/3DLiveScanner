package com.lvonasek.arcore3dscanner.ui;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class AppReleaseTest {
    private static final String RELEASES = "https://github.com/pongmile/3DLiveScanner/releases";

    @Test
    public void readsTheVersionFromTheLatestReleaseRedirect() {
        assertEquals("3.1.0", AppRelease.fromTagUrl(RELEASES + "/tag/v3.1.0").version);
        // GitHub sends this one when nothing has been published.
        assertNull(AppRelease.fromTagUrl(RELEASES));
        assertNull(AppRelease.fromTagUrl(RELEASES + "/tag/v3.1"));
        assertNull(AppRelease.fromTagUrl(RELEASES + "/tag/nightly"));
        assertNull(AppRelease.fromTagUrl(RELEASES + "/tag/v3.1.0/../../other"));
        assertNull(AppRelease.fromTagUrl(null));
    }

    @Test
    public void comparesVersionsAsNumbers() {
        assertTrue(AppRelease.of("3.2.1").isNewerThan("3.2.0"));
        assertTrue(AppRelease.of("3.10.0").isNewerThan("3.9.9"));
        assertTrue(AppRelease.of("4.0.0").isNewerThan("3.99.99"));
        assertFalse(AppRelease.of("3.2.0").isNewerThan("3.2.0"));
        assertFalse(AppRelease.of("3.1.0").isNewerThan("3.2.0"));
        assertFalse(AppRelease.of("3.9.9").isNewerThan("3.10.0"));
        assertFalse(AppRelease.of("3.2.0").isNewerThan("unknown"));
    }

    @Test
    public void usesTheFileNamesOfTheReleaseWorkflow() {
        assertEquals(RELEASES + "/download/v3.1.0/3DLiveScanner-v3.1.0-arm64.apk",
                AppRelease.of("3.1.0").downloadUrl(RELEASES));
    }

    @Test
    public void readsTheChecksumFile() {
        String sum = "32f298f6a12bacf2242375f211463062277dd17df7d1870f685a047efe32f462";
        assertEquals(sum, AppRelease.parseChecksum(sum + "  3DLiveScanner-v3.1.0-arm64.apk\n"));
        assertEquals(sum, AppRelease.parseChecksum(sum.toUpperCase()));
        assertNull(AppRelease.parseChecksum(sum.substring(1)));
        assertNull(AppRelease.parseChecksum("0" + sum));
        assertNull(AppRelease.parseChecksum("<html>Not found</html>"));
        assertNull(AppRelease.parseChecksum(null));
    }
}
