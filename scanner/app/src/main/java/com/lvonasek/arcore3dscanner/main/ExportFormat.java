package com.lvonasek.arcore3dscanner.main;

import com.lvonasek.arcore3dscanner.R;

/**
 * Supported universal 3D export formats for downstream workflows (Blender, Unity,
 * Unreal, 3D printing slicers, CAD, MeshLab, CloudCompare).
 */
public enum ExportFormat {
    GLB(1, ".glb", "model/gltf-binary", R.string.export_glb_title, R.string.export_glb_desc),
    STL_MM(2, ".stl", "model/stl", R.string.export_stl_mm_title, R.string.export_stl_mm_desc),
    STL_M(3, ".stl", "model/stl", R.string.export_stl_m_title, R.string.export_stl_m_desc),
    PLY_MESH(4, ".ply", "application/octet-stream", R.string.export_ply_title, R.string.export_ply_desc),
    OBJ_ZIP(0, ".scan.zip", "application/zip", R.string.export_obj_zip_title, R.string.export_obj_zip_desc);

    public final int nativeFormatId;
    public final String extension;
    public final String mimeType;
    public final int titleRes;
    public final int subtitleRes;

    ExportFormat(int nativeFormatId, String extension, String mimeType,
                 int titleRes, int subtitleRes) {
        this.nativeFormatId = nativeFormatId;
        this.extension = extension;
        this.mimeType = mimeType;
        this.titleRes = titleRes;
        this.subtitleRes = subtitleRes;
    }

    public static String sanitizeFilename(String rawName, String extension) {
        String ext = extension == null ? "" : extension;
        String base = rawName == null ? "" : rawName.trim();
        // Strip directory prefix if full path was passed.
        int lastSlash = Math.max(base.lastIndexOf('/'), base.lastIndexOf('\\'));
        if (lastSlash >= 0 && lastSlash + 1 < base.length()) {
            base = base.substring(lastSlash + 1);
        }
        // Remove known trailing model extensions.
        String lower = base.toLowerCase();
        String[] known = {".scan.zip", ".dataset", ".obj", ".ply", ".glb", ".stl"};
        for (String k : known) {
            if (lower.endsWith(k)) {
                base = base.substring(0, base.length() - k.length());
                lower = base.toLowerCase();
            }
        }
        // Replace filesystem-unsafe characters.
        base = base.replaceAll("[^A-Za-z0-9._\\-\\u0E00-\\u0E7F ]+", "_").trim();
        while (base.startsWith(".")) {
            base = base.substring(1).trim();
        }
        if (base.isEmpty()) {
            base = "3DScan";
        }
        if (base.length() > 64) {
            base = base.substring(0, 64).trim();
        }
        return base + ext;
    }
}
