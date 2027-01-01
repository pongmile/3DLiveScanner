package com.lvonasek.arcore3dscanner.ai;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

import org.junit.Test;

public class DeviceProfileTest {

    @Test
    public void detectsGalaxyS26UltraSnapdragon() {
        DeviceProfile p = new DeviceProfile("samsung", "SM-S948B", "SM8850",
                "qcom", "canoe", 12288, 412, 1440, 3120);
        assertEquals(DeviceProfile.ChipTier.FLAGSHIP_SNAPDRAGON_NPU, p.chipTier);
        assertTrue(p.isFlagshipNpu());
        assertFalse(p.foldable);
        assertEquals(2, p.adaptive.bilateralRadius);
        assertEquals(640, p.adaptive.maxDepthWidth);
        assertEquals(120, p.adaptive.aiIntervalMs);
        assertEquals(AiModelManager.MODEL_DA3, p.adaptive.recommendedModelId);
        assertTrue(p.adaptive.preferNpu);
        assertTrue(p.adaptive.hardwareSummary.contains("Snapdragon 8 Elite Gen 5"));
    }

    @Test
    public void detectsGalaxyS26Exynos2600() {
        DeviceProfile p = new DeviceProfile("samsung", "SM-S941B", "S5E9965",
                "s5e9965", "erd9965", 12288, 412, 1080, 2340);
        assertEquals(DeviceProfile.ChipTier.FLAGSHIP_EXYNOS_NPU, p.chipTier);
        assertTrue(p.isFlagshipNpu());
        assertEquals(2, p.adaptive.bilateralRadius);
        assertEquals(640, p.adaptive.maxDepthWidth);
        assertEquals(AiModelManager.MODEL_DA3, p.adaptive.recommendedModelId);
        assertTrue(p.adaptive.hardwareSummary.contains("Exynos 2600"));
    }

    @Test
    public void detectsGalaxyZFold8FoldedAndUnfolded() {
        DeviceProfile folded = new DeviceProfile("samsung", "SM-F976B", "SM8850",
                "qcom", "canoe", 12288, 370, 968, 2376);
        assertEquals(DeviceProfile.ChipTier.FLAGSHIP_SNAPDRAGON_NPU, folded.chipTier);
        assertTrue(folded.foldable);
        assertEquals(DeviceProfile.FoldablePosture.FOLDED_COVER, folded.posture);

        DeviceProfile unfolded = new DeviceProfile("samsung", "SM-F976B", "SM8850",
                "qcom", "canoe", 12288, 760, 2160, 1856);
        assertEquals(DeviceProfile.ChipTier.FLAGSHIP_SNAPDRAGON_NPU, unfolded.chipTier);
        assertTrue(unfolded.foldable);
        assertEquals(DeviceProfile.FoldablePosture.UNFOLDED_INNER, unfolded.posture);
    }

    @Test
    public void detectsTensorDimensityMidrangeAndEmulator() {
        DeviceProfile pixel = new DeviceProfile("Google", "Pixel 10 Pro", "Tensor G5",
                "laguna", "frankel", 16384, 412, 1280, 2856);
        assertEquals(DeviceProfile.ChipTier.FLAGSHIP_TENSOR_NPU, pixel.chipTier);
        assertTrue(pixel.adaptive.preferNpu);

        DeviceProfile dimensity = new DeviceProfile("vivo", "V2500", "MT6993",
                "mt6993", "mt6993", 12288, 412, 1260, 2800);
        assertEquals(DeviceProfile.ChipTier.FLAGSHIP_DIMENSITY_NPU, dimensity.chipTier);
        assertTrue(dimensity.adaptive.hardwareSummary.contains("Dimensity 9500"));

        DeviceProfile midrange = new DeviceProfile("Xiaomi", "Redmi Note", "SM7675",
                "qcom", "pineapple_lite", 6144, 392, 1080, 2400);
        assertEquals(DeviceProfile.ChipTier.MIDRANGE_GPU, midrange.chipTier);
        assertFalse(midrange.adaptive.preferNpu);
        assertEquals(1, midrange.adaptive.bilateralRadius);
        assertEquals(480, midrange.adaptive.maxDepthWidth);
        assertEquals(AiModelManager.MODEL_MIDAS_FAST, midrange.adaptive.recommendedModelId);

        DeviceProfile emu = new DeviceProfile("Google", "sdk_gphone64_x86_64", "ranchu",
                "ranchu", "goldfish", 4096, 412, 1080, 2400);
        assertEquals(DeviceProfile.ChipTier.EMULATOR_CPU, emu.chipTier);
        assertFalse(emu.adaptive.preferNpu);
        assertEquals(600, emu.adaptive.aiIntervalMs);
    }
}
