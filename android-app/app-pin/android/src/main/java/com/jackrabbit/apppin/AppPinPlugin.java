package com.jackrabbit.apppin;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Context;
import com.getcapacitor.JSObject;
import com.getcapacitor.Plugin;
import com.getcapacitor.PluginCall;
import com.getcapacitor.PluginMethod;
import com.getcapacitor.annotation.CapacitorPlugin;
import java.util.ArrayList;
import java.util.List;

/* Pins the app to the screen and unpins it, so getting out doesn't depend on Android's button combination.
   Also finds the Dragon Lair on the home Wi-Fi. */
@CapacitorPlugin(name = "AppPin")
public class AppPinPlugin extends Plugin {

    private boolean pinned() {
        ActivityManager am = (ActivityManager) getContext().getSystemService(Context.ACTIVITY_SERVICE);
        return am != null && am.getLockTaskModeState() != ActivityManager.LOCK_TASK_MODE_NONE;
    }

    @PluginMethod
    public void status(PluginCall call) {
        JSObject r = new JSObject();
        r.put("pinned", pinned());
        call.resolve(r);
    }

    @PluginMethod
    public void pin(PluginCall call) {
        Activity a = getActivity();
        a.runOnUiThread(() -> {
            try {
                if (!pinned()) a.startLockTask();   // Android asks the person to confirm
                call.resolve();
            } catch (RuntimeException e) {
                call.reject("Could not pin: " + e.getMessage());
            }
        });
    }

    /* { address: what was used last } -> { ip: the lair's address, or "" ; wifi: is the phone on a home network at all } */
    @PluginMethod
    public void findLair(PluginCall call) {
        String last = call.getString("address", "");
        new Thread(() -> {
            try {
                List<String> first = new ArrayList<>();
                if (last != null && !last.isEmpty()) first.add(last);
                if (!"dragonlair.local".equals(last)) first.add("dragonlair.local");
                List<String> nets = LairFinder.networks();
                String ip = LairFinder.find(first, nets, 80);
                JSObject r = new JSObject();
                r.put("ip", ip == null ? "" : ip);
                r.put("wifi", !nets.isEmpty());
                call.resolve(r);
            } catch (InterruptedException | RuntimeException e) {
                call.reject("Could not look for the lair: " + e.getMessage());
            }
        }).start();
    }

    @PluginMethod
    public void unpin(PluginCall call) {
        Activity a = getActivity();
        a.runOnUiThread(() -> {
            try {
                if (pinned()) {
                    try {
                        a.stopLockTask();
                    } catch (SecurityException e) {
                        // Pinned from Android's Recents screen: Android only lets the app that asked for a pin end it, so ask, then end it
                        a.startLockTask();
                        a.stopLockTask();
                    }
                }
                call.resolve();
            } catch (RuntimeException e) {
                call.reject("Could not unpin: " + e.getMessage());
            }
        });
    }
}
