// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;

/**
 * "Send to iOS" in Android's share sheet, for files: they go to the "From Android" folder of
 * On My iPhone in iOS's Files app (IosFiles). Nothing of its own shows; a toast says what
 * happened. iOS need not be running: the Files app shows the files when it looks.
 * SendToMacActivity extends this for the Mac's Downloads folder instead.
 */
public class SendActivity extends Activity {
    /** Whether shared files go to the Mac's Downloads folder instead of iOS's Files app. */
    protected boolean toMac() {
        return false;
    }

    @Override
    protected void attachBaseContext(android.content.Context base) {
        super.attachBaseContext(AppLanguage.wrap(base));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        // Recreated (the manifest keeps it through rotation and resizing; this is for the rest):
        // the first instance's copy is still running, and the share is not taken twice.
        if (savedInstanceState != null) {
            finish();
            return;
        }
        final boolean mac = toMac();
        File dir = null;
        if (mac) {
            dir = IosFiles.macDownloads(this);
            if (dir == null) {
                Toast.makeText(this, R.string.send_mac_no_mac, Toast.LENGTH_LONG).show();
                finish();
                return;
            }
        } else {
            if (Setup.needed(this)) {
                Toast.makeText(this, R.string.ipa_no_ios, Toast.LENGTH_LONG).show();
                finish();
                return;
            }
        }
        Intent intent = getIntent();
        ArrayList<Uri> files = new ArrayList<>();
        if (Intent.ACTION_SEND.equals(intent.getAction())) {
            Uri u = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            if (u != null) files.add(u);
        } else if (Intent.ACTION_SEND_MULTIPLE.equals(intent.getAction())) {
            ArrayList<Uri> us = intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM);
            if (us != null) files.addAll(us);
        }
        if (files.isEmpty()) {
            finish();
            return;
        }
        if (!mac) {
            File storage = IosFiles.localStorage(this);
            if (storage == null) {
                Toast.makeText(this, R.string.send_no_files_app, Toast.LENGTH_LONG).show();
                finish();
                return;
            }
            dir = new File(storage, getString(R.string.send_folder));
        }
        final File target = dir;
        // Read while this activity lives: the permission to read the files is its.
        Handler main = new Handler(Looper.getMainLooper());
        new Thread(() -> {
            target.mkdirs();
            IosFiles.shared(target);
            int done = 0;
            for (Uri u : files) if (copy(u, target)) done++;
            int n = done;
            int res = mac ? R.plurals.send_mac_files_done : R.plurals.send_files_done;
            main.post(() -> {
                Toast.makeText(this, getResources().getQuantityString(res, n, n, files.size()),
                        Toast.LENGTH_LONG).show();
                finish();
            });
        }, "send").start();
    }

    private boolean copy(Uri u, File dir) {
        String name = Installer.displayName(this, u);
        if (name == null || name.isEmpty()) name = u.getLastPathSegment();
        if (name == null || name.isEmpty()) name = "file";
        name = name.replace('/', '_');
        if (name.startsWith(".")) name = "_" + name;
        File f = new File(dir, name);
        for (int k = 2; f.exists(); k++) {
            int dot = name.lastIndexOf('.');
            f = new File(dir, (dot > 0 ? name.substring(0, dot) : name) + " (" + k + ")" + (dot > 0 ? name.substring(dot) : ""));
        }
        try (InputStream in = getContentResolver().openInputStream(u); OutputStream out = new FileOutputStream(f)) {
            if (in == null) throw new IOException("no stream");
            byte[] buf = new byte[1 << 16];
            for (int r; (r = in.read(buf)) > 0; ) out.write(buf, 0, r);
        } catch (IOException | SecurityException e) {
            f.delete();
            return false;
        }
        IosFiles.shared(f);
        return true;
    }
}
