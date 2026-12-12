package com.lvonasek.arcore3dscanner.ui;

import android.content.Context;
import android.util.AttributeSet;
import android.widget.GridView;

public final class ModelGrid extends GridView {
    private int preferredColumns = 3;

    public ModelGrid(Context context, AttributeSet attrs) {
        super(context, attrs);
    }

    @Override
    public void setNumColumns(int count) {
        // Preserve pinch zoom as a density preference for a 360dp phone.
        preferredColumns = Math.max(2, Math.min(5, count));
        requestLayout();
    }

    @Override
    protected void onMeasure(int widthSpec, int heightSpec) {
        float density = getResources().getDisplayMetrics().density;
        int count = Math.max(1, Math.round(MeasureSpec.getSize(widthSpec) * preferredColumns / (360f * density)));
        super.setNumColumns(count);
        super.onMeasure(widthSpec, heightSpec);
    }
}
