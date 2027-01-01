package com.lvonasek.arcore3dscanner.ai;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertTrue;

import org.junit.Rule;
import org.junit.Test;
import org.junit.rules.TemporaryFolder;

import java.io.File;
import java.io.FileOutputStream;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

public class AiModelManagerTest {

    @Rule
    public TemporaryFolder tmp = new TemporaryFolder();

    @Test
    public void catalogContainsExpectedModelsWithHttpsUrls() {
        List<AiModelManager.ModelSpec> catalog = AiModelManager.getCatalog();
        assertEquals(3, catalog.size());
        for (AiModelManager.ModelSpec spec : catalog) {
            assertTrue(spec.downloadUrl.startsWith("https://"));
            assertTrue(spec.inputWidth >= 256);
            assertTrue(spec.inputHeight >= 256);
            assertTrue(spec.approxSizeMb > 0);
        }
        assertNotNull(AiModelManager.findSpec(AiModelManager.MODEL_DA3));
        assertNotNull(AiModelManager.findSpec(AiModelManager.MODEL_DA2));
        assertNotNull(AiModelManager.findSpec(AiModelManager.MODEL_MIDAS_FAST));
        assertNull(AiModelManager.findSpec("nonexistent"));
    }

    @Test
    public void rejectsUnsafeZipEntryNames() {
        assertTrue(AiModelManager.isSafeTfliteEntryName("model.tflite"));
        assertTrue(AiModelManager.isSafeTfliteEntryName("sub/depth_anything_v3.tflite"));
        assertFalse(AiModelManager.isSafeTfliteEntryName("../evil.tflite"));
        assertFalse(AiModelManager.isSafeTfliteEntryName("sub/../../evil.tflite"));
        assertFalse(AiModelManager.isSafeTfliteEntryName("/abs/model.tflite"));
        assertFalse(AiModelManager.isSafeTfliteEntryName("C:\\abs\\model.tflite"));
        assertFalse(AiModelManager.isSafeTfliteEntryName("readme.txt"));
        assertFalse(AiModelManager.isSafeTfliteEntryName(""));
        assertFalse(AiModelManager.isSafeTfliteEntryName(null));
    }

    @Test
    public void validatesTfliteMagicAndExtractsSafely() throws Exception {
        File zipFile = tmp.newFile("test.zip");
        byte[] payload = new byte[64];
        payload[4] = 'T';
        payload[5] = 'F';
        payload[6] = 'L';
        payload[7] = '3';
        try (ZipOutputStream zos = new ZipOutputStream(new FileOutputStream(zipFile))) {
            zos.putNextEntry(new ZipEntry("../escape.tflite"));
            zos.write(payload);
            zos.closeEntry();

            zos.putNextEntry(new ZipEntry("nested/valid_model.tflite"));
            zos.write(payload);
            zos.closeEntry();
        }
        File outFile = new File(tmp.getRoot(), "extracted.tflite");
        assertTrue(AiModelManager.extractTfliteFromZip(zipFile, outFile));
        assertTrue(AiModelManager.hasTfliteMagic(outFile));

        File badFile = tmp.newFile("bad.tflite");
        try (FileOutputStream fos = new FileOutputStream(badFile)) {
            fos.write(new byte[]{1, 2, 3, 4, 5, 6, 7, 8, 9, 10});
        }
        assertFalse(AiModelManager.hasTfliteMagic(badFile));
    }
}
