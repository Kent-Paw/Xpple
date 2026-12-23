// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

/**
 * "Send to macOS" in Android's share sheet, for files: they go to the Mac's Downloads folder
 * (Mac Downloads, the same folder as Finder's Downloads). Nothing of its own shows; a toast
 * says what happened. macOS need not be running: Finder shows the files when it looks.
 */
public final class SendToMacActivity extends SendActivity {
    @Override
    protected boolean toMac() {
        return true;
    }
}
