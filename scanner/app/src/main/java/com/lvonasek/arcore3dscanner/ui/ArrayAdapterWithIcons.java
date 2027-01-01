package com.lvonasek.arcore3dscanner.ui;

import android.content.Context;
import android.graphics.drawable.Drawable;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.widget.BaseAdapter;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import com.lvonasek.arcore3dscanner.R;

import java.util.List;

public class ArrayAdapterWithIcons extends BaseAdapter {

    public interface OnItemSelectedListener {
        void onItemSelected(int index);
    }

    public static void populate(LinearLayout container, List<String> strings,
                                List<Drawable> icons, OnItemSelectedListener listener) {
        populate(container, strings, null, icons, listener);
    }

    public static void populate(LinearLayout container, List<String> strings,
                                List<String> subtitles, List<Drawable> icons,
                                OnItemSelectedListener listener) {
        container.removeAllViews();
        LayoutInflater inflater = LayoutInflater.from(container.getContext());
        int gap = Math.round(8f * container.getResources().getDisplayMetrics().density);
        for (int i = 0; i < strings.size(); i++) {
            final int idx = i;
            View item = inflater.inflate(R.layout.view_texticon, container, false);
            TextView text = item.findViewById(R.id.name);
            text.setText(strings.get(i));
            TextView sub = item.findViewById(R.id.subtitle);
            if (sub != null) {
                String subText = (subtitles != null && i < subtitles.size()) ? subtitles.get(i) : null;
                if (subText != null && !subText.isEmpty()) {
                    sub.setText(subText);
                    sub.setVisibility(View.VISIBLE);
                } else {
                    sub.setVisibility(View.GONE);
                }
            }
            ImageView icon = item.findViewById(R.id.icon);
            icon.setImageDrawable(icons.get(i));
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            if (i < strings.size() - 1) {
                lp.bottomMargin = gap;
            }
            item.setClickable(true);
            item.setFocusable(true);
            item.setOnClickListener(v -> {
                if (listener != null) {
                    listener.onItemSelected(idx);
                }
            });
            container.addView(item, lp);
        }
    }

    private Context context;
    private List<Drawable> icons;
    private List<String> strings;

    public ArrayAdapterWithIcons(Context context, List<String> strings, List<Drawable> icons) {
        this.context = context;
        this.icons = icons;
        this.strings = strings;
    }

    @Override
    public int getCount() {
        return strings.size();
    }

    @Override
    public Object getItem(int i) {
        return strings.get(i);
    }

    @Override
    public long getItemId(int i) {
        return i;
    }

    @Override
    public View getView(int i, View view, ViewGroup viewGroup) {
        if (view == null) {
            view = LayoutInflater.from(context).inflate(R.layout.view_texticon, viewGroup, false);
        }

        TextView text = view.findViewById(R.id.name);
        text.setText(strings.get(i));

        ImageView icon = view.findViewById(R.id.icon);
        icon.setImageDrawable(icons.get(i));
        return view;
    }
}
