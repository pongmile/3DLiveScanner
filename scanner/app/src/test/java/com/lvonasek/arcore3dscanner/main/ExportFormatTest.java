package com.lvonasek.arcore3dscanner.main;

import static org.junit.Assert.assertEquals;

import org.junit.Test;

public class ExportFormatTest {

    @Test
    public void sanitizeFilenameStripsExtensionsAndUnsafeChars() {
        assertEquals("LivingRoom.glb", ExportFormat.sanitizeFilename("LivingRoom.obj", ".glb"));
        assertEquals("Part_1_.stl", ExportFormat.sanitizeFilename("/storage/Models/Part:1?.ply", ".stl"));
        assertEquals("3DScan.stl", ExportFormat.sanitizeFilename("   ", ".stl"));
        assertEquals("20270102_scan.scan.zip", ExportFormat.sanitizeFilename("20270102_scan.dataset", ".scan.zip"));
        assertEquals("ห้องนั่งเล่น.glb", ExportFormat.sanitizeFilename("ห้องนั่งเล่น.obj", ".glb"));
    }

    @Test
    public void formatMetadataMatchesNativeIds() {
        assertEquals(1, ExportFormat.GLB.nativeFormatId);
        assertEquals(".glb", ExportFormat.GLB.extension);
        assertEquals("model/gltf-binary", ExportFormat.GLB.mimeType);
        assertEquals(2, ExportFormat.STL_MM.nativeFormatId);
        assertEquals(3, ExportFormat.STL_M.nativeFormatId);
        assertEquals(4, ExportFormat.PLY_MESH.nativeFormatId);
        assertEquals(0, ExportFormat.OBJ_ZIP.nativeFormatId);
    }
}
