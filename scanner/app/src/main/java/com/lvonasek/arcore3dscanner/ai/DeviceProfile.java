package com.lvonasek.arcore3dscanner.ai;

import android.app.ActivityManager;
import android.content.Context;
import android.content.res.Configuration;
import android.os.Build;
import android.util.DisplayMetrics;

import java.util.Locale;

/**
 * Classifies the Android device chipset tier and foldable posture so depth filtering,
 * resolution scaling, and local AI depth inference adapt automatically across devices
 * such as Galaxy S26 / S26 Ultra (Snapdragon 8 Elite / Exynos 2600), Galaxy Z Fold 8,
 * Pixel Tensor, MediaTek Dimensity, mid-range GPUs, and emulators.
 */
public final class DeviceProfile {

    public enum ChipTier {
        FLAGSHIP_SNAPDRAGON_NPU,
        FLAGSHIP_EXYNOS_NPU,
        FLAGSHIP_TENSOR_NPU,
        FLAGSHIP_DIMENSITY_NPU,
        MIDRANGE_GPU,
        EMULATOR_CPU
    }

    public enum FoldablePosture {
        STANDARD,
        FOLDED_COVER,
        UNFOLDED_INNER
    }

    public static final class AdaptiveSettings {
        public final int bilateralRadius;
        public final int maxDepthWidth;
        public final int aiIntervalMs;
        public final String recommendedModelId;
        public final boolean preferNpu;
        public final String hardwareSummary;

        public AdaptiveSettings(int bilateralRadius, int maxDepthWidth, int aiIntervalMs,
                                String recommendedModelId, boolean preferNpu,
                                String hardwareSummary) {
            this.bilateralRadius = bilateralRadius;
            this.maxDepthWidth = maxDepthWidth;
            this.aiIntervalMs = aiIntervalMs;
            this.recommendedModelId = recommendedModelId;
            this.preferNpu = preferNpu;
            this.hardwareSummary = hardwareSummary;
        }
    }

    public final String manufacturer;
    public final String model;
    public final String socModel;
    public final String hardware;
    public final String board;
    public final int totalRamMb;
    public final int smallestWidthDp;
    public final int screenWidthPx;
    public final int screenHeightPx;
    public final ChipTier chipTier;
    public final boolean foldable;
    public final FoldablePosture posture;
    public final AdaptiveSettings adaptive;

    public DeviceProfile(String manufacturer, String model, String socModel, String hardware,
                         String board, int totalRamMb, int smallestWidthDp,
                         int screenWidthPx, int screenHeightPx) {
        this.manufacturer = safe(manufacturer);
        this.model = safe(model);
        this.socModel = safe(socModel);
        this.hardware = safe(hardware);
        this.board = safe(board);
        this.totalRamMb = Math.max(0, totalRamMb);
        this.smallestWidthDp = Math.max(0, smallestWidthDp);
        this.screenWidthPx = Math.max(0, screenWidthPx);
        this.screenHeightPx = Math.max(0, screenHeightPx);
        this.chipTier = classifyChip(this.manufacturer, this.model, this.socModel,
                this.hardware, this.board);
        this.foldable = detectFoldable(this.model, this.board, this.screenWidthPx,
                this.screenHeightPx, this.smallestWidthDp);
        this.posture = detectPosture(this.foldable, this.smallestWidthDp,
                this.screenWidthPx, this.screenHeightPx);
        this.adaptive = buildAdaptive(this.chipTier, this.totalRamMb, this.socModel, this.model);
    }

    public static DeviceProfile detect(Context context) {
        int ramMb = 0;
        ActivityManager am = (ActivityManager) context.getSystemService(Context.ACTIVITY_SERVICE);
        if (am != null) {
            ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
            am.getMemoryInfo(info);
            ramMb = (int) (info.totalMem / 1048576L);
        }
        Configuration cfg = context.getResources().getConfiguration();
        DisplayMetrics dm = context.getResources().getDisplayMetrics();
        String soc = Build.VERSION.SDK_INT >= Build.VERSION_CODES.S ? Build.SOC_MODEL : "";
        return new DeviceProfile(
                Build.MANUFACTURER,
                Build.MODEL,
                soc,
                Build.HARDWARE,
                Build.BOARD,
                ramMb,
                cfg.smallestScreenWidthDp,
                dm.widthPixels,
                dm.heightPixels
        );
    }

    public boolean isFlagshipNpu() {
        return chipTier == ChipTier.FLAGSHIP_SNAPDRAGON_NPU
                || chipTier == ChipTier.FLAGSHIP_EXYNOS_NPU
                || chipTier == ChipTier.FLAGSHIP_TENSOR_NPU
                || chipTier == ChipTier.FLAGSHIP_DIMENSITY_NPU;
    }

    private static String safe(String s) {
        return s == null ? "" : s.trim();
    }

    private static ChipTier classifyChip(String manufacturer, String model, String socModel,
                                         String hardware, String board) {
        String m = model.toUpperCase(Locale.US);
        String soc = socModel.toUpperCase(Locale.US);
        String hw = hardware.toLowerCase(Locale.US);
        String bd = board.toLowerCase(Locale.US);
        String combined = (soc + " " + hw + " " + bd).toUpperCase(Locale.US);

        if (hw.contains("ranchu") || hw.contains("goldfish")
                || m.contains("SDK_GPHONE") || m.contains("EMULATOR")
                || bd.contains("ranchu") || bd.contains("goldfish")
                || manufacturer.toLowerCase(Locale.US).contains("genymotion")
                || m.startsWith("GENERIC")) {
            return ChipTier.EMULATOR_CPU;
        }

        // Check Exynos before Samsung model-code fallback so S26 Exynos is classified accurately.
        if (combined.contains("S5E9965") || combined.contains("S5E9955")
                || combined.contains("S5E9945") || combined.contains("EXYNOS2600")
                || combined.contains("EXYNOS2500") || combined.contains("EXYNOS2400")
                || combined.contains("EXYNOS 2600") || combined.contains("EXYNOS 2500")
                || combined.contains("EXYNOS 2400") || combined.contains("ERD9965")
                || combined.contains("ERD9955") || combined.contains("ERD9945")) {
            return ChipTier.FLAGSHIP_EXYNOS_NPU;
        }

        if (combined.contains("SM8950") || combined.contains("SM8850")
                || combined.contains("SM8750") || combined.contains("SM8650")
                || combined.contains("SNAPDRAGON 8 ELITE")
                || isCodename(hw, "kalama", "pineapple", "sun", "canoe", "pakala")
                || isCodename(bd, "kalama", "pineapple", "sun", "canoe", "pakala")) {
            return ChipTier.FLAGSHIP_SNAPDRAGON_NPU;
        }

        if (combined.contains("TENSOR")
                || isCodename(hw, "zumapro", "laguna", "komodo", "caiman", "tokay", "frankel", "blazer", "mustang")
                || isCodename(bd, "zumapro", "laguna", "komodo", "caiman", "tokay", "frankel", "blazer", "mustang")) {
            return ChipTier.FLAGSHIP_TENSOR_NPU;
        }

        if (combined.contains("MT6993") || combined.contains("MT6991")
                || combined.contains("MT6989") || combined.contains("DIMENSITY 9500")
                || combined.contains("DIMENSITY 9400") || combined.contains("DIMENSITY 9300")) {
            return ChipTier.FLAGSHIP_DIMENSITY_NPU;
        }

        // Samsung flagship model fallbacks when SOC_MODEL is masked.
        if (m.startsWith("SM-S948") || m.startsWith("SM-F976") || m.startsWith("SM-F971")
                || m.startsWith("SM-S938") || m.startsWith("SM-F966")) {
            return ChipTier.FLAGSHIP_SNAPDRAGON_NPU;
        }

        return ChipTier.MIDRANGE_GPU;
    }

    private static boolean isCodename(String value, String... names) {
        for (String name : names) {
            if (value.equals(name)) return true;
        }
        return false;
    }

    private static boolean detectFoldable(String model, String board, int w, int h, int swDp) {
        String m = model.toUpperCase(Locale.US);
        if (m.startsWith("SM-F9") || m.contains("FOLD") || m.contains("FIND N")
                || m.contains("MAGIC V") || m.contains("MIX FOLD")
                || board.toLowerCase(Locale.US).contains("fold")) {
            return true;
        }
        int maxDim = Math.max(w, h);
        int minDim = Math.max(1, Math.min(w, h));
        float aspect = (float) maxDim / (float) minDim;
        return (swDp >= 600 && aspect < 1.35f) || aspect > 2.35f;
    }

    private static FoldablePosture detectPosture(boolean foldable, int swDp, int w, int h) {
        if (!foldable) {
            return FoldablePosture.STANDARD;
        }
        int maxDim = Math.max(w, h);
        int minDim = Math.max(1, Math.min(w, h));
        float aspect = (float) maxDim / (float) minDim;
        if (aspect > 2.15f || (swDp > 0 && swDp < 420)) {
            return FoldablePosture.FOLDED_COVER;
        }
        if (swDp >= 600 && aspect < 1.5f) {
            return FoldablePosture.UNFOLDED_INNER;
        }
        return FoldablePosture.STANDARD;
    }

    private static AdaptiveSettings buildAdaptive(ChipTier tier, int ramMb,
                                                  String socModel, String model) {
        boolean flagship = tier != ChipTier.MIDRANGE_GPU && tier != ChipTier.EMULATOR_CPU;
        int bilateralRadius = flagship ? 2 : 1;
        int maxDepthWidth;
        if (flagship && ramMb >= 10000) {
            maxDepthWidth = 640;
        } else if (ramMb >= 6000) {
            maxDepthWidth = 480;
        } else {
            maxDepthWidth = 360;
        }

        int aiIntervalMs;
        boolean preferNpu;
        switch (tier) {
            case FLAGSHIP_SNAPDRAGON_NPU:
            case FLAGSHIP_EXYNOS_NPU:
            case FLAGSHIP_TENSOR_NPU:
            case FLAGSHIP_DIMENSITY_NPU:
                aiIntervalMs = 120;
                preferNpu = true;
                break;
            case MIDRANGE_GPU:
                aiIntervalMs = 250;
                preferNpu = false;
                break;
            default:
                aiIntervalMs = 600;
                preferNpu = false;
                break;
        }

        String recommendedModel;
        if (flagship && ramMb >= 10000) {
            recommendedModel = AiModelManager.MODEL_DA3;
        } else if (ramMb >= 8000) {
            recommendedModel = AiModelManager.MODEL_DA2;
        } else {
            recommendedModel = AiModelManager.MODEL_MIDAS_FAST;
        }

        String label;
        switch (tier) {
            case FLAGSHIP_SNAPDRAGON_NPU:
                label = chipLabel(socModel, "Snapdragon Flagship") + " (NPU)";
                break;
            case FLAGSHIP_EXYNOS_NPU:
                label = chipLabel(socModel, "Exynos Flagship") + " (NPU/GPU)";
                break;
            case FLAGSHIP_TENSOR_NPU:
                label = chipLabel(socModel, "Google Tensor") + " (NPU)";
                break;
            case FLAGSHIP_DIMENSITY_NPU:
                label = chipLabel(socModel, "Dimensity Flagship") + " (NPU)";
                break;
            case EMULATOR_CPU:
                label = "Emulator (CPU)";
                break;
            default:
                label = chipLabel(socModel.isEmpty() ? model : socModel, "Android GPU") + " (GPU)";
                break;
        }
        return new AdaptiveSettings(bilateralRadius, maxDepthWidth, aiIntervalMs,
                recommendedModel, preferNpu, label);
    }

    private static String chipLabel(String raw, String fallback) {
        String s = safe(raw);
        if (s.isEmpty()) return fallback;
        String u = s.toUpperCase(Locale.US);
        if (u.contains("SM8850")) return "Snapdragon 8 Elite Gen 5";
        if (u.contains("SM8950")) return "Snapdragon 8 Elite Gen 6";
        if (u.contains("SM8750")) return "Snapdragon 8 Elite";
        if (u.contains("SM8650")) return "Snapdragon 8 Gen 3";
        if (u.contains("S5E9965") || u.contains("EXYNOS2600") || u.contains("EXYNOS 2600")) {
            return "Exynos 2600";
        }
        if (u.contains("S5E9955") || u.contains("EXYNOS2500") || u.contains("EXYNOS 2500")) {
            return "Exynos 2500";
        }
        if (u.contains("S5E9945") || u.contains("EXYNOS2400") || u.contains("EXYNOS 2400")) {
            return "Exynos 2400";
        }
        if (u.contains("MT6993")) return "Dimensity 9500";
        if (u.contains("MT6991")) return "Dimensity 9400";
        if (u.contains("MT6989")) return "Dimensity 9300";
        return s;
    }
}
