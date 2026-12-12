package com.lvonasek.arcore3dscanner.ui;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;

public class Initializator extends Activity {
  @Override
  protected void onCreate(Bundle state) {
    super.onCreate(state);
    Intent incoming = getIntent();
    Uri uri = incoming.getData();
    Intent files = new Intent(this, FileManager.class);
    if (Intent.ACTION_VIEW.equals(incoming.getAction()) && uri != null && "content".equals(uri.getScheme())
        && !getPackageName().concat(".provider").equals(uri.getAuthority())) {
      files.setData(uri).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
      startActivity(files);
    } else if (isTaskRoot()) {
      startActivity(files);
    }
    finish();
  }
}
