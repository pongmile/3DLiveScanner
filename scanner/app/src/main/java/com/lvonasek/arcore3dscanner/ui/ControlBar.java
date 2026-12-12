package com.lvonasek.arcore3dscanner.ui;

import android.content.Context;
import android.util.AttributeSet;
import android.widget.LinearLayout;

/** Keep related controls together on wide windows, including live fold/unfold. */
public final class ControlBar extends LinearLayout {
    public ControlBar(Context context, AttributeSet attrs) {
        super(context, attrs);
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        int limit = Math.round(520 * getResources().getDisplayMetrics().density);
        if (MeasureSpec.getSize(widthSpec) > limit) {
            widthSpec = MeasureSpec.makeMeasureSpec(limit, MeasureSpec.getMode(widthSpec));
        }
        super.onMeasure(widthSpec, heightSpec);
    }
}
