package com.lvonasek.utils;

import android.Manifest;
import android.content.Context;
import android.content.pm.PackageManager;
import android.os.Looper;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.os.Bundle;

public class GPS implements LocationListener {

  private int count;

  private Location lastLocation;

  private LocationManager locationManager;

  public void start(Context context, int stopAfter) {

    count = stopAfter;
    locationManager = (LocationManager) context.getSystemService(Context.LOCATION_SERVICE);

    if (context.checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED)
      listen(LocationManager.GPS_PROVIDER);
    if (context.checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED)
      listen(LocationManager.NETWORK_PROVIDER);
  }

  private void listen(String provider) {
    try {
      locationManager.requestLocationUpdates(provider, 250, 20, this, Looper.getMainLooper());
      Location fix = locationManager.getLastKnownLocation(provider);
      if (fix != null && (lastLocation == null || fix.getTime() > lastLocation.getTime()))
        lastLocation = fix;
    } catch (SecurityException | IllegalArgumentException e) {
      android.util.Log.w("GPS", "Location provider unavailable", e);
    }
  }

  public Location getLastLocation() {
    return lastLocation;
  }

  public void stop() {
    try {
      locationManager.removeUpdates(this);
    } catch (Exception e) {
      e.printStackTrace();
    }
  }

  @Override
  public void onLocationChanged(Location location) {
    lastLocation = location;

    if (count > 0) {
      count--;
      if (count == 0)
        stop();
    }
  }

  @Override
  public void onStatusChanged(String provider, int status, Bundle extras) {

  }

  @Override
  public void onProviderEnabled(String provider) {

  }

  @Override
  public void onProviderDisabled(String provider) {

  }
}