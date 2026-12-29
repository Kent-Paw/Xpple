// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.os.Build;
import android.util.Log;

import org.lsposed.hiddenapibypass.HiddenApiBypass;

/**
 * Enables hidden-API access before any class that references hidden framework methods is
 * initialized. HostPrivilege links against {@code android.net.wifi.IWifiManager} and related
 * hidden services; on Android 11+ ART denies those links unless the exemption is installed
 * before the referencing class is loaded.
 */
final class HiddenApis {
    private static final String TAG = "iDroidHiddenApis";
    private static boolean unlocked;

    private HiddenApis() {
    }

    static synchronized void unlock() {
        if (unlocked || Build.VERSION.SDK_INT < 28) return;
        unlocked = true;
        try {
            HiddenApiBypass.addHiddenApiExemptions("L");
        } catch (Throwable t) {
            Log.w(TAG, "HiddenApiBypass failed", t);
        }
    }
}
