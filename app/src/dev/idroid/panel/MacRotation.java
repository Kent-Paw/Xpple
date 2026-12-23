// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.content.SharedPreferences;
import android.hardware.display.DisplayManager;
import android.view.Display;

/**
 * The macOS guest's desktop rotation while it runs: the phone's display rotation since the
 * guest booted. The guest's panel geometry and framebuffer stay the ones it booted with;
 * macOS turns its desktop inside them (MPDisplay setOrientation:, through the Aqua agent),
 * and PanelView turns the pictures by the same quarter turns.
 */
final class MacRotation {
    /** In the "panel" preferences: the display rotation when the macOS guest booted. */
    private static final String BOOT_PREF = "mac_panel_rotation";
    /** The Aqua agent's request file: degrees (0, 90, 180 or 270) the guest should rotate to. */
    static final String REQUEST = "private/var/tmp/idroid-mac-rotation";

    private MacRotation() { }

    /** The default display's rotation now (0, 1, 2 or 3 quarter turns from natural). */
    static int current(Context c) {
        DisplayManager dm = c.getSystemService(DisplayManager.class);
        Display d = dm != null ? dm.getDisplay(Display.DEFAULT_DISPLAY) : null;
        return d != null ? d.getRotation() & 3 : 0;
    }

    /**
     * Records the display rotation the guest's boot geometry is for, as Kernel.boot starts it.
     * The guest's own display rotation starts at 0; quarterTurns() is relative to this.
     */
    static void saveBoot(Context c) {
        c.getSharedPreferences("panel", Context.MODE_PRIVATE).edit()
                .putInt(BOOT_PREF, current(c)).apply();
    }

    /**
     * The quarter turns from the booted orientation to the display's now. 0 while no macOS
     * guest is running: its boot geometry will be made for the display as it is then.
     */
    static int quarterTurns(Context c) {
        if (Kernel.runningMacPanelSpec() == null) return 0;
        SharedPreferences prefs = c.getSharedPreferences("panel", Context.MODE_PRIVATE);
        int boot = prefs.getInt(BOOT_PREF, -1);
        if (boot < 0) return 0;
        return (current(c) - boot) & 3;
    }

    /**
     * The degrees to give MPDisplay for a quarter turn. MPDisplay's orientation runs opposite
     * to the turn PanelView gives the picture: at q=1 the picture is turned 90 degrees
     * counter-clockwise, so the view's top is the panel's right edge, and the desktop's top
     * has to be there too (CGDisplayRotation 270, as measured on the guest).
     */
    static int guestDegrees(int quarterTurns) {
        return ((4 - (quarterTurns & 3)) & 3) * 90;
    }

    /** Writes the guest's display rotation request (degrees) for the Aqua agent to apply. */
    static void request(Context c, int degrees) {
        java.io.File f = new java.io.File(Device.MAC.home(c), "root/" + REQUEST);
        java.io.File dir = f.getParentFile();
        if (dir != null && !dir.exists()) dir.mkdirs();
        java.io.File tmp = new java.io.File(dir, f.getName() + ".tmp");
        try (java.io.FileOutputStream out = new java.io.FileOutputStream(tmp)) {
            out.write((degrees + "\n").getBytes(java.nio.charset.StandardCharsets.UTF_8));
        } catch (java.io.IOException e) {
            android.util.Log.w("iDroid", "write Mac rotation request", e);
            tmp.delete();
            return;
        }
        if (!tmp.renameTo(f)) tmp.delete();
    }
}
