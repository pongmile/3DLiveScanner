package com.lvonasek.arcore3dscanner.ai;

import android.content.Context;

import java.io.BufferedInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Manages on-demand local AI depth models (Qualcomm AI Hub official TFLite releases).
 * Models are stored inside app-private storage under files/ai_models/.
 */
public final class AiModelManager {

    public static final String PREF_MODE_AUTO = "auto";
    public static final String PREF_MODE_OFF = "off";

    public static final String MODEL_MIDAS_FAST = "midas_v2_w8a8";
    public static final String MODEL_DA2 = "depth_anything_v2";
    public static final String MODEL_DA3 = "depth_anything_v3";

    public static final class ModelSpec {
        public final String id;
        public final String displayName;
        public final String license;
        public final int inputWidth;
        public final int inputHeight;
        public final int approxSizeMb;
        public final boolean isInverseDepth;
        public final String downloadUrl;

        public ModelSpec(String id, String displayName, String license,
                         int inputWidth, int inputHeight, int approxSizeMb,
                         boolean isInverseDepth, String downloadUrl) {
            this.id = id;
            this.displayName = displayName;
            this.license = license;
            this.inputWidth = inputWidth;
            this.inputHeight = inputHeight;
            this.approxSizeMb = approxSizeMb;
            this.isInverseDepth = isInverseDepth;
            this.downloadUrl = downloadUrl;
        }
    }

    public interface DownloadCallback {
        void onProgress(int percent);
    }

    private static final List<ModelSpec> CATALOG = Collections.unmodifiableList(Arrays.asList(
            new ModelSpec(
                    MODEL_MIDAS_FAST,
                    "MiDaS V2 Fast (W8A8)",
                    "MIT",
                    256, 256, 15, true,
                    "https://qaihub-public-assets.s3.us-west-2.amazonaws.com/qai-hub-models/models/midas/releases/v0.70.0/midas-tflite-w8a8.zip"
            ),
            new ModelSpec(
                    MODEL_DA2,
                    "Depth Anything V2 Small",
                    "Apache 2.0",
                    518, 518, 88, true,
                    "https://qaihub-public-assets.s3.us-west-2.amazonaws.com/qai-hub-models/models/depth_anything_v2/releases/v0.70.0/depth_anything_v2-tflite-float.zip"
            ),
            new ModelSpec(
                    MODEL_DA3,
                    "Depth Anything V3 (Flagship)",
                    "Apache 2.0",
                    518, 518, 101, true,
                    "https://qaihub-public-assets.s3.us-west-2.amazonaws.com/qai-hub-models/models/depth_anything_v3/releases/v0.70.0/depth_anything_v3-tflite-float.zip"
            )
    ));

    private AiModelManager() {}

    public static List<ModelSpec> getCatalog() {
        return CATALOG;
    }

    public static ModelSpec findSpec(String id) {
        if (id == null) return null;
        for (ModelSpec spec : CATALOG) {
            if (spec.id.equals(id)) return spec;
        }
        return null;
    }

    public static File getModelsDir(Context context) {
        File dir = new File(context.getFilesDir(), "ai_models");
        if (!dir.isDirectory()) {
            dir.mkdirs();
        }
        return dir;
    }

    public static File getModelFile(Context context, String id) {
        return new File(getModelsDir(context), id + ".tflite");
    }

    public static boolean isModelInstalled(Context context, String id) {
        ModelSpec spec = findSpec(id);
        if (spec == null) return false;
        File file = getModelFile(context, id);
        return file.isFile() && file.length() > 1024 && hasTfliteMagic(file);
    }

    public static boolean deleteModel(Context context, String id) {
        File file = getModelFile(context, id);
        return !file.exists() || file.delete();
    }

    /**
     * Resolves the best installed model matching the user preference and device profile,
     * or returns null if AI is disabled or no model is installed.
     */
    public static ModelSpec resolveActiveModel(Context context, String prefMode, DeviceProfile profile) {
        if (PREF_MODE_OFF.equals(prefMode)) {
            return null;
        }
        if (prefMode != null && !PREF_MODE_AUTO.equals(prefMode)) {
            ModelSpec explicit = findSpec(prefMode);
            if (explicit != null && isModelInstalled(context, explicit.id)) {
                return explicit;
            }
            return null;
        }
        // Auto mode: prefer device-recommended model first, then best installed fallback.
        if (profile != null && profile.adaptive != null
                && isModelInstalled(context, profile.adaptive.recommendedModelId)) {
            return findSpec(profile.adaptive.recommendedModelId);
        }
        String[] priority = {MODEL_DA3, MODEL_DA2, MODEL_MIDAS_FAST};
        for (String id : priority) {
            if (isModelInstalled(context, id)) {
                return findSpec(id);
            }
        }
        return null;
    }

    /**
     * Validates that a TFLite flatbuffer file contains the "TFL3" identifier at bytes 4..7.
     */
    public static boolean hasTfliteMagic(File file) {
        if (file == null || !file.isFile() || file.length() < 8) return false;
        byte[] header = new byte[8];
        try (FileInputStream fis = new FileInputStream(file)) {
            int read = 0;
            while (read < 8) {
                int n = fis.read(header, read, 8 - read);
                if (n < 0) return false;
                read += n;
            }
            return header[4] == 'T' && header[5] == 'F' && header[6] == 'L' && header[7] == '3';
        } catch (IOException e) {
            return false;
        }
    }

    /**
     * Checks whether a ZIP entry name is a safe flat/relative path ending with .tflite.
     */
    public static boolean isSafeTfliteEntryName(String entryName) {
        if (entryName == null || entryName.isEmpty()) return false;
        String lower = entryName.toLowerCase();
        if (!lower.endsWith(".tflite")) return false;
        if (entryName.startsWith("/") || entryName.startsWith("\\")) return false;
        if (entryName.contains("..") || entryName.contains(":")) return false;
        return true;
    }

    public static void downloadModel(Context context, ModelSpec spec, DownloadCallback callback)
            throws IOException {
        if (spec == null) throw new IOException("Unknown model");
        File dir = getModelsDir(context);
        File target = new File(dir, spec.id + ".tflite");
        File zipTemp = new File(dir, spec.id + ".zip.part");
        File tfliteTemp = new File(dir, spec.id + ".tflite.part");

        HttpURLConnection conn = null;
        try {
            URL url = new URL(spec.downloadUrl);
            conn = (HttpURLConnection) url.openConnection();
            conn.setConnectTimeout(15000);
            conn.setReadTimeout(30000);
            conn.setInstanceFollowRedirects(true);
            int code = conn.getResponseCode();
            if (code != HttpURLConnection.HTTP_OK) {
                throw new IOException("HTTP " + code);
            }
            long totalBytes = conn.getContentLengthLong();
            long downloaded = 0;
            int lastPct = -1;
            byte[] buf = new byte[65536];
            try (InputStream in = new BufferedInputStream(conn.getInputStream());
                 FileOutputStream out = new FileOutputStream(zipTemp)) {
                int n;
                while ((n = in.read(buf)) >= 0) {
                    if (Thread.currentThread().isInterrupted()) {
                        throw new IOException("Cancelled");
                    }
                    out.write(buf, 0, n);
                    downloaded += n;
                    if (callback != null && totalBytes > 0) {
                        int pct = (int) Math.min(95, (downloaded * 95L) / totalBytes);
                        if (pct != lastPct) {
                            lastPct = pct;
                            callback.onProgress(pct);
                        }
                    }
                }
            }

            if (!extractTfliteFromZip(zipTemp, tfliteTemp)) {
                throw new IOException("No valid .tflite file inside archive");
            }
            if (!hasTfliteMagic(tfliteTemp)) {
                throw new IOException("Invalid TFLite header");
            }
            if (target.exists() && !target.delete()) {
                throw new IOException("Cannot replace existing model");
            }
            if (!tfliteTemp.renameTo(target)) {
                throw new IOException("Cannot finalize model file");
            }
            if (callback != null) {
                callback.onProgress(100);
            }
        } finally {
            if (conn != null) conn.disconnect();
            if (zipTemp.exists()) zipTemp.delete();
            if (tfliteTemp.exists()) tfliteTemp.delete();
        }
    }

    static boolean extractTfliteFromZip(File zipFile, File outFile) throws IOException {
        byte[] buf = new byte[65536];
        try (ZipInputStream zis = new ZipInputStream(new BufferedInputStream(new FileInputStream(zipFile)))) {
            ZipEntry entry;
            while ((entry = zis.getNextEntry()) != null) {
                if (!entry.isDirectory() && isSafeTfliteEntryName(entry.getName())) {
                    try (FileOutputStream out = new FileOutputStream(outFile)) {
                        int n;
                        while ((n = zis.read(buf)) >= 0) {
                            out.write(buf, 0, n);
                        }
                    }
                    return outFile.length() > 8;
                }
                zis.closeEntry();
            }
        }
        return false;
    }
}
