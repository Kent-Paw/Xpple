// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.system.StructStat;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.List;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * A snapshot of the memory that matters to the panel: Android's own /proc/meminfo, the
 * macOS guest (one libikernel.so process per guest process), libgpuhost.so, this app, and
 * the latest GPU cache peaks from gpu-host.log.
 *
 * Everything here is read-only and safe to call off the main thread. Processes owned by
 * other apps are skipped with Os.stat() so the scan does not trigger a stream of SELinux
 * denials; smaps_rollup is only opened for processes running under our own UID.
 */
final class MemoryStats {
    static final class ProcessMemory {
        final int pid;
        final String name;
        final long pssKb;
        final long swapPssKb;

        ProcessMemory(int pid, String name, long pssKb, long swapPssKb) {
            this.pid = pid;
            this.name = name;
            this.pssKb = pssKb;
            this.swapPssKb = swapPssKb;
        }
    }

    private static final int TOP_COUNT = 10;
    private static final int MAX_CMDLINE_BYTES = 4096;
    private static final int MAX_SMAPS_BYTES = 8192;
    private static final int GPU_LOG_TAIL_BYTES = 256 * 1024;

    private static final Pattern FRAME_HINT = Pattern.compile(
            "the frame hint:\\s*(\\d+) frames in ([0-9.]+) s took ([0-9.]+) ms.*?longest ([0-9.]+)");
    private static final Pattern DISPLAY_FRAMES = Pattern.compile(
            "the display:\\s*(\\d+) frames to the app in ([0-9.]+) s \\((\\d+) presents asked, \\d+ released, (\\d+) dropped");

    long memTotalKb = -1;
    long memAvailableKb = -1;
    long swapTotalKb = -1;
    long swapFreeKb = -1;
    long zramComprKb = -1;
    long ionUsedKb = -1;
    long ionCacheKb = -1;
    long gpuTotalUsedKb = -1;

    int guestCount;
    long guestPssKb;
    long guestSwapKb;
    long gpuHostPssKb;
    long gpuHostSwapKb;
    long appPssKb;
    long appSwapKb;
    final List<ProcessMemory> top = new ArrayList<>();

    boolean gpuLogFound;
    boolean gpuFrameFound;
    int gpuFrames;
    double gpuSeconds;
    double gpuMedianMs;
    double gpuLongestMs;
    boolean gpuDisplayFound;
    int gpuDisplayFrames;
    double gpuDisplaySeconds;
    int gpuPresents;
    int gpuDropped;
    long rtPoolMaxBytes = -1;
    long textureHeldMaxBytes = -1;

    static MemoryStats collect(File filesDir) {
        MemoryStats s = new MemoryStats();
        s.readMemInfo();
        s.scanProcesses();
        s.readGpuLog(filesDir);
        return s;
    }

    // ---- /proc/meminfo ----

    private void readMemInfo() {
        String text = readText("/proc/meminfo");
        if (text == null) return;
        for (String line : text.split("\n")) {
            int colon = line.indexOf(':');
            if (colon <= 0) continue;
            String key = line.substring(0, colon);
            long value = firstLong(line, colon + 1);
            switch (key) {
                case "MemTotal": memTotalKb = value; break;
                case "MemAvailable": memAvailableKb = value; break;
                case "SwapTotal": swapTotalKb = value; break;
                case "SwapFree": swapFreeKb = value; break;
                case "ZramCompr": zramComprKb = value; break;
                case "IonTotalUsed": ionUsedKb = value; break;
                case "IonTotalCache": ionCacheKb = value; break;
                case "GPUTotalUsed": gpuTotalUsedKb = value; break;
                default: break;
            }
        }
    }

    // ---- processes owned by this UID ----

    private void scanProcesses() {
        int self = Process.myPid();
        int uid = Process.myUid();
        long[] own = readPss(self);
        if (own != null) {
            appPssKb = own[0];
            appSwapKb = own[1];
        }

        File[] entries;
        try {
            entries = new File("/proc").listFiles();
        } catch (SecurityException e) {
            return;
        }
        if (entries == null) return;

        for (File entry : entries) {
            String name = entry.getName();
            int pid = parsePid(name);
            if (pid <= 0 || pid == self) continue;
            try {
                StructStat st = Os.stat(entry.getPath());
                if (st.st_uid != uid) continue;
            } catch (ErrnoException e) {
                continue;  // the process went away
            }

            String cmdline = readCmdline(pid);
            if (cmdline.isEmpty()) continue;
            boolean gpuHost = cmdline.contains("libgpuhost.so");
            boolean ikernel = cmdline.contains("libikernel.so");
            if (!gpuHost && !ikernel) continue;

            long[] pss = readPss(pid);
            if (gpuHost) {
                if (pss != null) {
                    gpuHostPssKb += pss[0];
                    gpuHostSwapKb += pss[1];
                }
            }
            if (ikernel && cmdline.contains("files/mac/root")) {
                guestCount++;
                if (pss == null) continue;
                guestPssKb += pss[0];
                guestSwapKb += pss[1];
                String comm = readComm(pid);
                top.add(new ProcessMemory(pid, comm.isEmpty() ? ("pid " + pid) : comm,
                        pss[0], pss[1]));
            }
        }

        Collections.sort(top, new Comparator<ProcessMemory>() {
            @Override
            public int compare(ProcessMemory a, ProcessMemory b) {
                return Long.compare(b.pssKb, a.pssKb);
            }
        });
        if (top.size() > TOP_COUNT) top.subList(TOP_COUNT, top.size()).clear();
    }

    private static int parsePid(String name) {
        if (name.isEmpty()) return -1;
        int value = 0;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c < '0' || c > '9') return -1;
            value = value * 10 + (c - '0');
            if (value > 4194304) return -1;
        }
        return value;
    }

    private static String readCmdline(int pid) {
        try (FileInputStream in = new FileInputStream("/proc/" + pid + "/cmdline")) {
            byte[] buf = new byte[MAX_CMDLINE_BYTES];
            int len = 0, n;
            while (len < buf.length && (n = in.read(buf, len, buf.length - len)) > 0) len += n;
            if (len <= 0) return "";
            StringBuilder sb = new StringBuilder(len);
            for (int i = 0; i < len; i++) {
                int b = buf[i] & 0xFF;
                sb.append(b == 0 ? ' ' : (char) b);
            }
            return sb.toString();
        } catch (IOException | SecurityException e) {
            return "";
        }
    }

    private static String readComm(int pid) {
        String text = readText("/proc/" + pid + "/comm");
        return text == null ? "" : text.trim();
    }

    /** @return {Pss, SwapPss} in kB, or null when the process is gone or unreadable. */
    private static long[] readPss(int pid) {
        String text = readText("/proc/" + pid + "/smaps_rollup");
        if (text == null) return null;
        long pss = -1;
        long swap = 0;
        for (String line : text.split("\n")) {
            if (line.startsWith("Pss:")) {
                pss = firstLong(line, 4);
            } else if (line.startsWith("SwapPss:")) {
                swap = firstLong(line, 8);
            }
        }
        return pss < 0 ? null : new long[] {pss, swap};
    }

    // ---- gpu-host.log ----

    private void readGpuLog(File filesDir) {
        File log = new File(new File(filesDir, "mac"), "gpu-host.log");
        if (!log.isFile()) return;
        gpuLogFound = true;

        String tail;
        try (RandomAccessFile raf = new RandomAccessFile(log, "r")) {
            long length = raf.length();
            if (length <= 0) return;
            long start = Math.max(0, length - GPU_LOG_TAIL_BYTES);
            raf.seek(start);
            byte[] buf = new byte[(int) (length - start)];
            raf.readFully(buf);
            tail = new String(buf, StandardCharsets.UTF_8);
            if (start > 0) {
                int nl = tail.indexOf('\n');
                if (nl >= 0) tail = tail.substring(nl + 1);
            }
        } catch (IOException | SecurityException e) {
            return;
        }

        boolean cacheFound = false;
        int end = tail.length();
        int scanned = 0;
        while (end > 0 && scanned < 400) {
            int startLine = tail.lastIndexOf('\n', end - 1) + 1;
            String line = tail.substring(startLine, end);
            end = startLine - 1;
            if (line.isEmpty()) continue;
            scanned++;

            if (!gpuFrameFound && line.contains("the frame hint:")) {
                Matcher m = FRAME_HINT.matcher(line);
                if (m.find()) {
                    try {
                        gpuFrames = Integer.parseInt(m.group(1));
                        gpuSeconds = Double.parseDouble(m.group(2));
                        gpuMedianMs = Double.parseDouble(m.group(3));
                        gpuLongestMs = Double.parseDouble(m.group(4));
                        gpuFrameFound = true;
                    } catch (NumberFormatException ignored) {
                    }
                }
            }
            if (!gpuDisplayFound && line.contains("the display:")) {
                Matcher m = DISPLAY_FRAMES.matcher(line);
                if (m.find()) {
                    try {
                        gpuDisplayFrames = Integer.parseInt(m.group(1));
                        gpuDisplaySeconds = Double.parseDouble(m.group(2));
                        gpuPresents = Integer.parseInt(m.group(3));
                        gpuDropped = Integer.parseInt(m.group(4));
                        gpuDisplayFound = true;
                    } catch (NumberFormatException ignored) {
                    }
                }
            }
            if (!cacheFound && line.contains("degradation counts")) {
                long pool = numberAfter(line, "rt-private-pool-bytes-most-at-take ");
                long held = numberAfter(line, "rt-texture-block-held-bytes-most ");
                if (pool >= 0) rtPoolMaxBytes = pool;
                if (held >= 0) textureHeldMaxBytes = held;
                cacheFound = pool >= 0 || held >= 0;
            }
            if (gpuFrameFound && gpuDisplayFound && cacheFound) break;
        }
    }

    private static long numberAfter(String text, String key) {
        int at = text.indexOf(key);
        if (at < 0) return -1;
        int i = at + key.length();
        while (i < text.length() && text.charAt(i) == ' ') i++;
        int start = i;
        while (i < text.length() && Character.isDigit(text.charAt(i))) i++;
        if (i == start) return -1;
        try {
            return Long.parseLong(text.substring(start, i));
        } catch (NumberFormatException e) {
            return -1;
        }
    }

    // ---- small helpers ----

    private static String readText(String path) {
        try (FileInputStream in = new FileInputStream(path)) {
            byte[] buf = new byte[MAX_SMAPS_BYTES];
            int len = 0, n;
            while (len < buf.length && (n = in.read(buf, len, buf.length - len)) > 0) len += n;
            return len <= 0 ? "" : new String(buf, 0, len, StandardCharsets.UTF_8);
        } catch (IOException | SecurityException e) {
            return null;
        }
    }

    private static long firstLong(String line, int from) {
        int i = from;
        while (i < line.length()) {
            char c = line.charAt(i);
            if (c >= '0' && c <= '9') break;
            i++;
        }
        int start = i;
        while (i < line.length() && line.charAt(i) >= '0' && line.charAt(i) <= '9') i++;
        if (i == start) return -1;
        try {
            return Long.parseLong(line.substring(start, i));
        } catch (NumberFormatException e) {
            return -1;
        }
    }
}