package com.lvonasek.arcore3dscanner.ui;

import android.app.Dialog;
import android.graphics.Color;
import android.os.Bundle;
import android.preference.CheckBoxPreference;
import android.preference.ListPreference;
import android.preference.Preference;
import android.preference.PreferenceActivity;
import android.preference.PreferenceScreen;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.TextView;

import androidx.core.view.WindowCompat;
import androidx.core.view.WindowInsetsControllerCompat;

import com.lvonasek.arcore3dscanner.BuildConfig;
import com.lvonasek.arcore3dscanner.R;
import com.lvonasek.arcore3dscanner.ai.AiModelManager;
import com.lvonasek.arcore3dscanner.ai.DeviceProfile;

public class Settings extends PreferenceActivity {
  private UpdateDialog updateDialog;

  @Override
  public void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);
    overridePendingTransition(android.R.anim.slide_in_left, android.R.anim.fade_out);
    setContentView(R.layout.activity_settings);
    addPreferencesFromResource(R.xml.settings);

    View back = findViewById(R.id.settings_back);
    if (back != null) {
      back.setOnClickListener(v -> finish());
    }
    setStyle(getWindow());

    Preference update = findPreference(getString(R.string.pref_update));
    update.setSummary(getString(R.string.update_installed, BuildConfig.VERSION_NAME));
    update.setOnPreferenceClickListener(preference -> {
      if (updateDialog == null || !updateDialog.isShowing()) updateDialog = new UpdateDialog(this);
      return true;
    });

    Preference aiModel = findPreference(getString(R.string.pref_ai_model));
    if (aiModel != null) {
      updateAiModelSummary(aiModel);
      aiModel.setOnPreferenceClickListener(preference -> {
        AiModelDialog.show(this, () -> updateAiModelSummary(aiModel));
        return true;
      });
    }
  }

  private void updateAiModelSummary(Preference aiModel) {
    DeviceProfile profile = DeviceProfile.detect(this);
    int installed = 0;
    for (AiModelManager.ModelSpec spec : AiModelManager.getCatalog()) {
      if (AiModelManager.isModelInstalled(this, spec.id)) {
        installed++;
      }
    }
    aiModel.setSummary(getString(R.string.ai_model_summary_chip,
        profile.adaptive.hardwareSummary, installed));
  }

  @Override
  protected void onDestroy() {
    if (updateDialog != null) updateDialog.dismiss();
    super.onDestroy();
  }

  @Override
  protected void onPause() {
    super.onPause();
    overridePendingTransition(android.R.anim.fade_in, R.anim.slide_out_left);
  }

  @Override
  protected void onResume() {
    super.onResume();
    setStyle(getWindow());

    //set depth sensor settings
    Preference depthPref = findPreference(getString(R.string.pref_depth));
    if (depthPref instanceof CheckBoxPreference) {
      ((CheckBoxPreference) depthPref).setChecked(AbstractActivity.isTofOn(this));
      depthPref.setEnabled(AbstractActivity.isTofSupported(this));
    }

    //update items
    Preference resolutionPref = findPreference(getString(R.string.pref_resolution));
    if (resolutionPref instanceof ListPreference) {
      keepUpdated((ListPreference) resolutionPref);
    }
    Preference aiDepthPref = findPreference(getString(R.string.pref_ai_depth));
    if (aiDepthPref instanceof ListPreference) {
      keepUpdated((ListPreference) aiDepthPref);
    }
    Preference powerPref = findPreference(getString(R.string.pref_power_mode));
    if (powerPref instanceof ListPreference) {
      keepUpdated((ListPreference) powerPref);
    }
    Preference aiModel = findPreference(getString(R.string.pref_ai_model));
    if (aiModel != null) {
      updateAiModelSummary(aiModel);
    }

    //visual updates
    bindSubScreen("src_hardware");
    bindSubScreen("src_realtime");
    bindSubScreen("src_parameters");
    bindSubScreen("src_postprocess");
    bindSubScreen("src_visualisations");
  }

  private void bindSubScreen(String key) {
    Preference pref = findPreference(key);
    if (pref != null) {
      pref.setOnPreferenceClickListener(fixBackground);
    }
  }

  private void keepUpdated(ListPreference pref) {
    if (pref.isEnabled()) {
      CharSequence[] texts = pref.getEntries();
      CharSequence[] values = pref.getEntryValues();
      pref.setOnPreferenceChangeListener((preference, newValue) -> {
        String selected = newValue == null ? "" : newValue.toString();
        for (int i = 0; i < values.length; i++) {
          if (values[i].toString().compareTo(selected) == 0) {
            pref.setSummary(texts[i]);
            return true;
          }
        }
        pref.setSummary(selected);
        return true;
      });

      String currentValue = pref.getValue();
      if (currentValue != null) {
        for (int i = 0; i < values.length; i++) {
          if (values[i].toString().compareTo(currentValue) == 0) {
            pref.setSummary(texts[i]);
            return;
          }
        }
        pref.setSummary(currentValue);
      }
    } else {
      pref.setSummary("");
    }
  }

  private int getNavigationBarColor() {
    return getColor(R.color.canvas);
  }

  private int getStatusBarColor() {
    return getColor(R.color.canvas);
  }

  protected void setStyle(Window window) {
    if (window == null) {
      return;
    }
    window.clearFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN);
    window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    window.setBackgroundDrawable(getDrawable(com.lvonasek.arcore3dscanner.R.drawable.background_settings));
    int statusBarColor = getStatusBarColor();
    int navigationBarColor = getNavigationBarColor();
    window.setStatusBarColor(statusBarColor);
    window.setNavigationBarColor(navigationBarColor);
    WindowInsetsControllerCompat controller = WindowCompat.getInsetsController(window, window.getDecorView());
    controller.setAppearanceLightStatusBars(Color.red(statusBarColor) > 128);
    controller.setAppearanceLightNavigationBars(Color.red(navigationBarColor) > 128);
    AbstractActivity.applyInsets(window);
  }

  private void attachDialogHeader(Dialog dialog, CharSequence title) {
    View contentView = dialog.findViewById(android.R.id.content);
    if (!(contentView instanceof ViewGroup)) {
      return;
    }
    ViewGroup content = (ViewGroup) contentView;
    if (content.findViewById(R.id.settings_back) != null || content.getChildCount() != 1) {
      return;
    }
    View existing = content.getChildAt(0);
    content.removeViewAt(0);

    View wrapper = getLayoutInflater().inflate(R.layout.activity_settings, content, false);
    if (wrapper instanceof ViewGroup) {
      ViewGroup container = (ViewGroup) wrapper;
      View placeholderList = container.findViewById(android.R.id.list);
      if (placeholderList != null) {
        container.removeView(placeholderList);
      }
      LinearLayout.LayoutParams params = new LinearLayout.LayoutParams(
          ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
      container.addView(existing, params);
      content.addView(container);

      View back = container.findViewById(R.id.settings_back);
      if (back != null) {
        back.setOnClickListener(v -> dialog.dismiss());
      }
      TextView heading = container.findViewById(R.id.settings_title);
      if (heading != null && title != null) {
        heading.setText(title);
      }
    } else {
      content.addView(existing);
    }
  }

  protected Preference.OnPreferenceClickListener fixBackground = preference -> {
    if (!(preference instanceof PreferenceScreen)) {
      return false;
    }
    Dialog dialog = ((PreferenceScreen) preference).getDialog();
    if (dialog == null) {
      return false;
    }
    Window window = dialog.getWindow();
    if (window != null) {
      attachDialogHeader(dialog, preference.getTitle());
      setStyle(window);
    }
    return false;
  };
}
