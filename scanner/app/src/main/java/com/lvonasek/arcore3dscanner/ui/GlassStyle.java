package com.lvonasek.arcore3dscanner.ui;

import android.app.Dialog;
import android.content.Context;
import android.os.Build;
import android.view.Window;
import android.view.WindowManager;

import com.lvonasek.arcore3dscanner.R;

/**
 * Applies a consistent frosted Liquid Glass treatment (layered drawable rim +
 * sheen and hardware window blur on Android 12+) to dialogs and floating sheets.
 */
public final class GlassStyle {
    private GlassStyle() {}

    public static void applyDialogGlass(Dialog dialog, Context context) {
        if (dialog == null || context == null) return;
        Window window = dialog.getWindow();
        if (window == null) return;
        window.setBackgroundDrawable(context.getDrawable(R.drawable.background_dialog));
        window.setDimAmount(0.42f);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            try {
                window.addFlags(WindowManager.LayoutParams.FLAG_BLUR_BEHIND);
                WindowManager.LayoutParams lp = window.getAttributes();
                lp.setBlurBehindRadius(36);
                window.setAttributes(lp);
                window.setBackgroundBlurRadius(44);
            } catch (Throwable ignored) {
                // Some OEMs/emulators disable window blur dynamically; drawable fallback still looks crisp.
            }
        }
    }
}
