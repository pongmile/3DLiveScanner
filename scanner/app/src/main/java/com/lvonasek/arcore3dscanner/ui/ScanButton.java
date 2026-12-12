package com.lvonasek.arcore3dscanner.ui;

import android.content.Context;
import android.util.AttributeSet;
import android.widget.ImageButton;

import com.lvonasek.arcore3dscanner.R;

/** Keep the spoken action and icon in sync as capture mode changes. */
public final class ScanButton extends ImageButton {
    public ScanButton(Context context, AttributeSet attrs) {
        super(context, attrs);
    }

    @Override
    public void setImageResource(int id) {
        if (id == R.drawable.ic_record) {
            setAction(R.drawable.scan_record, R.string.record_model);
        } else if (id == R.drawable.ic_capture) {
            setAction(R.drawable.scan_capture, R.string.take_photo);
        } else if (id == R.drawable.ic_pause) {
            setAction(R.drawable.scan_pause, R.string.pause_scan);
        } else if (id == R.drawable.ic_arrow_up || id == R.drawable.ic_arrow_down) {
            boolean expanded = id == R.drawable.ic_arrow_down;
            setSelected(expanded);
            super.setImageResource(expanded ? R.drawable.scan_down : R.drawable.scan_up);
        } else {
            super.setImageResource(id);
        }
    }

    private void setAction(int drawable, int label) {
        super.setImageResource(drawable);
        setContentDescription(getResources().getString(label));
    }
}
