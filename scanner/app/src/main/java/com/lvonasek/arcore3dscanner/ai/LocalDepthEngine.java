package com.lvonasek.arcore3dscanner.ai;

import android.content.Context;
import android.util.Log;

import com.google.ai.edge.litert.Accelerator;
import com.google.ai.edge.litert.CompiledModel;
import com.google.ai.edge.litert.Environment;
import com.google.ai.edge.litert.TensorBuffer;
import com.google.ai.edge.litert.TensorBufferRequirements;
import com.lvonasek.arcore3dscanner.main.JNI;

import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.Set;

/**
 * Runs monocular depth estimation locally on-device via Google AI Edge LiteRT 2.5.0.
 * Selects the fastest available hardware backend (NPU -> GPU -> CPU) with safe fallback
 * and feeds disparity maps asynchronously to the native hybrid fusion pipeline.
 */
public final class LocalDepthEngine {
    private static final String TAG = "LocalDepthEngine";

    public static final int BACKEND_NONE = 0;
    public static final int BACKEND_NPU = 5;
    public static final int BACKEND_GPU = 6;
    public static final int BACKEND_CPU = 7;

    private volatile boolean running;
    private volatile boolean paused;
    private volatile int dynamicIntervalMs = 150;
    private volatile int activeBackend = BACKEND_NONE;
    private Thread worker;

    public int getActiveBackend() {
        return activeBackend;
    }

    public boolean isRunning() {
        return running;
    }

    public void setIntervalMs(int intervalMs) {
        this.dynamicIntervalMs = Math.max(50, Math.min(2000, intervalMs));
    }

    public void setPaused(boolean paused) {
        this.paused = paused;
    }

    public synchronized void start(Context context, DeviceProfile profile,
                                   AiModelManager.ModelSpec spec, File modelFile) {
        stop();
        if (context == null || profile == null || spec == null || modelFile == null
                || !modelFile.isFile()) {
            return;
        }
        final Context appCtx = context.getApplicationContext();
        dynamicIntervalMs = Math.max(50, profile.adaptive.aiIntervalMs);
        paused = false;
        running = true;
        worker = new Thread(() -> runLoop(appCtx, profile, spec, modelFile), "LocalDepthAI");
        worker.setDaemon(true);
        worker.start();
    }

    public synchronized void stop() {
        running = false;
        Thread t = worker;
        worker = null;
        if (t != null) {
            t.interrupt();
            try {
                t.join(500);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
        }
        activeBackend = BACKEND_NONE;
    }

    private void runLoop(Context context, DeviceProfile profile,
                         AiModelManager.ModelSpec spec, File modelFile) {
        Environment env = null;
        CompiledModel model = null;
        List<TensorBuffer> inputBuffers = null;
        List<TensorBuffer> outputBuffers = null;
        try {
            env = Environment.create(context);
            Set<Accelerator> available = env.getAvailableAccelerators();
            List<Accelerator[]> candidates = buildCandidates(available, profile.adaptive.preferNpu);

            for (Accelerator[] chain : candidates) {
                try {
                    CompiledModel.Options opts = new CompiledModel.Options(chain);
                    CompiledModel attempt = CompiledModel.create(
                            modelFile.getAbsolutePath(), opts, env);
                    model = attempt;
                    activeBackend = detectBackendCode(chain[0], attempt);
                    Log.i(TAG, "Loaded " + spec.id + " on backend=" + activeBackend
                            + " (nonCpu=" + safeIsNonCpu(attempt) + ")");
                    break;
                } catch (Throwable t) {
                    Log.w(TAG, "Backend " + chain[0] + " failed for " + spec.id + ": " + t.getMessage());
                }
            }
            if (model == null) {
                Log.w(TAG, "No LiteRT backend could load " + spec.id);
                return;
            }

            inputBuffers = model.createInputBuffers();
            outputBuffers = model.createOutputBuffers();
            if (inputBuffers.isEmpty() || outputBuffers.isEmpty()) {
                return;
            }

            TensorBuffer inBuf = inputBuffers.get(0);
            TensorBuffer outBuf = outputBuffers.get(0);
            final int inW = spec.inputWidth;
            final int inH = spec.inputHeight;
            final int rgbCount = inW * inH * 3;
            final int outPixels = inW * inH;

            TensorBufferRequirements inReq = null;
            try {
                inReq = model.getInputBufferRequirements("serving_default", "image");
            } catch (Throwable ignored) {
                // Signature/input names vary across exported models; probe float first.
            }
            boolean inIsFloat = inReq == null || inReq.getBufferSize() >= rgbCount * 4;
            TensorBufferRequirements outReq = null;
            try {
                outReq = model.getOutputBufferRequirements("serving_default", "depth");
            } catch (Throwable ignored) {
                // Signature/output names vary across exported models; probe float first.
            }
            boolean outIsFloat = outReq == null || outReq.getBufferSize() >= outPixels * 4;

            final byte[] rgb = new byte[rgbCount];
            final float[] inFloat = inIsFloat ? new float[rgbCount] : null;
            final float[] outFloat = new float[outPixels];
            final byte[] outBytes = outIsFloat ? null : new byte[outPixels];
            final ByteBuffer outByteBuf = outIsFloat ? null : ByteBuffer.allocateDirect(outPixels).order(ByteOrder.nativeOrder());
            final float[] gammaLut = new float[256];
            float lastGamma = -1.0f;

            while (running && !Thread.currentThread().isInterrupted()) {
                if (paused) {
                    try {
                        Thread.sleep(200L);
                    } catch (InterruptedException e) {
                        break;
                    }
                    continue;
                }
                long startNs = System.nanoTime();
                boolean hasFrame = JNI.grabAiRgbFrame(inW, inH, rgb);
                if (hasFrame) {
                    if (inIsFloat) {
                        float gamma = 1.0f;
                        try {
                            gamma = JNI.getAiGamma();
                        } catch (UnsatisfiedLinkError ignored) {
                            gamma = 1.0f;
                        }
                        if (Float.isNaN(gamma) || gamma < 0.4f || gamma > 1.8f) gamma = 1.0f;
                        if (Math.abs(gamma - lastGamma) > 0.02f) {
                            lastGamma = gamma;
                            for (int k = 0; k < 256; ++k) {
                                gammaLut[k] = (float) Math.pow(k / 255.0, gamma);
                            }
                        }
                        for (int i = 0; i < rgbCount; ++i) {
                            inFloat[i] = gammaLut[rgb[i] & 0xFF];
                        }
                        inBuf.writeFloat(inFloat);
                    } else {
                        inBuf.writeInt8(rgb);
                    }

                    model.run(inputBuffers, outputBuffers);

                    float[] depthResult = outFloat;
                    if (outIsFloat) {
                        float[] read = outBuf.readFloat();
                        if (read != null && read.length >= outPixels) {
                            depthResult = read;
                        } else if (read != null) {
                            int copyLen = Math.min(read.length, outPixels);
                            System.arraycopy(read, 0, outFloat, 0, copyLen);
                        }
                    } else {
                        outByteBuf.clear();
                        outBuf.read(outByteBuf);
                        outByteBuf.flip();
                        int n = Math.min(outByteBuf.remaining(), outPixels);
                        outByteBuf.get(outBytes, 0, n);
                        for (int i = 0; i < n; ++i) {
                            outFloat[i] = (outBytes[i] & 0xFF) * (1.0f / 255.0f);
                        }
                    }
                    float inferMs = (System.nanoTime() - startNs) / 1_000_000.0f;
                    JNI.submitAiDepth(depthResult, inW, inH, spec.isInverseDepth,
                            activeBackend, inferMs);
                }

                long elapsedMs = (System.nanoTime() - startNs) / 1_000_000L;
                long sleepMs = Math.max(16L, dynamicIntervalMs - elapsedMs);
                try {
                    Thread.sleep(sleepMs);
                } catch (InterruptedException e) {
                    break;
                }
            }
        } catch (Throwable t) {
            Log.w(TAG, "Local depth AI stopped: " + t.getMessage());
        } finally {
            closeBuffers(inputBuffers);
            closeBuffers(outputBuffers);
            if (model != null) {
                try { model.close(); } catch (Throwable ignored) {}
            }
            if (env != null) {
                try { env.close(); } catch (Throwable ignored) {}
            }
            activeBackend = BACKEND_NONE;
        }
    }

    private static List<Accelerator[]> buildCandidates(Set<Accelerator> available, boolean preferNpu) {
        List<Accelerator[]> list = new ArrayList<>();
        if (preferNpu && available != null && available.contains(Accelerator.NPU)) {
            list.add(new Accelerator[]{Accelerator.NPU, Accelerator.GPU, Accelerator.CPU});
        }
        if (available != null && available.contains(Accelerator.GPU)) {
            list.add(new Accelerator[]{Accelerator.GPU, Accelerator.CPU});
        }
        list.add(new Accelerator[]{Accelerator.CPU});
        return list;
    }

    private static int detectBackendCode(Accelerator primary, CompiledModel model) {
        boolean nonCpu = safeIsNonCpu(model);
        if (primary == Accelerator.NPU && nonCpu) return BACKEND_NPU;
        if (primary == Accelerator.GPU && nonCpu) return BACKEND_GPU;
        return BACKEND_CPU;
    }

    private static boolean safeIsNonCpu(CompiledModel model) {
        try {
            return model.isNonCpuFullyAccelerated();
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static void closeBuffers(List<TensorBuffer> buffers) {
        if (buffers == null) return;
        for (TensorBuffer b : buffers) {
            if (b != null) {
                try { b.close(); } catch (Throwable ignored) {}
            }
        }
    }
}
