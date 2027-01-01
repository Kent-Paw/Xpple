// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel

import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import dev.idroid.panel.ui.NoteItem
import dev.idroid.panel.ui.RowItem
import dev.idroid.panel.ui.Section
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/** Xpple: live memory status for Android, the macOS guest and the GPU host. */
internal class MemoryPage(a: SettingsActivity) : SettingsPage(a) {
    override val title = R.string.settings_memory

    private var stats by mutableStateOf<MemoryStats?>(null)
    private var stamp by mutableStateOf<String?>(null)
    private var turn by mutableStateOf(0)

    override fun shown() {
        if (stats == null) a.changed()
    }

    @Composable
    override fun Header() {
        LaunchedEffect(Unit) {
            while (true) {
                val fresh = withContext(Dispatchers.IO) { MemoryStats.collect(a.filesDir) }
                stats = fresh
                stamp = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())
                delay(2000)
            }
        }
    }

    override fun sections(): List<Section> {
        val s = stats
        val na = text(R.string.memory_value_na)
        val reading = text(R.string.memory_reading)
        val refresh = if (s == null) reading
        else "${stamp ?: ""} · ${text(R.string.memory_refresh_detail)}"
        val system = if (s == null) listOf(
            row(R.string.memory_total, reading), row(R.string.memory_available, reading),
            row(R.string.memory_used, reading), row(R.string.memory_swap, reading), row(R.string.memory_ion, reading),
        ) else {
            val total = size(s.memTotalKb)
            val avail = if (s.memTotalKb > 0 && s.memAvailableKb >= 0) {
                val a = minOf(s.memTotalKb, s.memAvailableKb)
                val used = (s.memTotalKb - a).coerceAtLeast(0)
                Pair(
                    text(R.string.memory_percent_value, size(a), 100.0 * a / s.memTotalKb),
                    text(R.string.memory_percent_value, size(used), 100.0 * used / s.memTotalKb),
                )
            } else Pair(na, na)
            val swap = if (s.swapTotalKb > 0) {
                val used = (s.swapTotalKb - s.swapFreeKb.coerceAtLeast(0)).coerceAtLeast(0)
                text(
                    R.string.memory_swap_value, size(used), size(s.swapTotalKb),
                    if (s.zramComprKb >= 0) size(s.zramComprKb) else na,
                )
            } else na
            val ion = if (s.ionUsedKb >= 0 || s.ionCacheKb >= 0 || s.gpuTotalUsedKb >= 0) {
                text(
                    R.string.memory_ion_value,
                    if (s.ionUsedKb >= 0) size(s.ionUsedKb) else na,
                    if (s.ionCacheKb >= 0) size(s.ionCacheKb) else na,
                    if (s.gpuTotalUsedKb >= 0) size(s.gpuTotalUsedKb) else na,
                )
            } else na
            listOf(
                row(R.string.memory_total, if (s.memTotalKb > 0) total else na),
                row(R.string.memory_available, avail.first),
                row(R.string.memory_used, avail.second),
                row(R.string.memory_swap, swap),
                row(R.string.memory_ion, ion),
            )
        }

        val mac = if (s == null) listOf(
            row(R.string.memory_mac_guest, reading), row(R.string.memory_mac_gpu, reading),
            row(R.string.memory_mac_app, reading), row(R.string.memory_mac_total, reading),
        ) else {
            val guest = if (s.guestCount > 0)
                text(R.string.memory_guest_value, s.guestCount, size(s.guestPssKb), size(s.guestSwapKb))
            else text(R.string.memory_mac_none)
            val gpuHost = if (s.gpuHostPssKb > 0 || s.gpuHostSwapKb > 0)
                text(R.string.memory_pss_swap_value, size(s.gpuHostPssKb), size(s.gpuHostSwapKb)) else na
            val app = text(R.string.memory_pss_swap_value, size(s.appPssKb), size(s.appSwapKb))
            val totalPss = s.guestPssKb + s.gpuHostPssKb + s.appPssKb
            val totalSwap = s.guestSwapKb + s.gpuHostSwapKb + s.appSwapKb
            val total = text(
                R.string.memory_mac_total_value, size(totalPss), size(totalPss + totalSwap),
                if (s.memTotalKb > 0) 100.0 * totalPss / s.memTotalKb else 0.0,
            )
            listOf(
                row(R.string.memory_mac_guest, guest), row(R.string.memory_mac_gpu, gpuHost),
                row(R.string.memory_mac_app, app), row(R.string.memory_mac_total, total),
            )
        }

        val gpu = if (s == null) listOf(
            row(R.string.memory_gpu_frame, reading), row(R.string.memory_gpu_display, reading),
            row(R.string.memory_gpu_cache, reading),
        ) else if (!s.gpuLogFound) listOf(
            row(R.string.memory_gpu_frame, text(R.string.memory_gpu_log_missing)),
            row(R.string.memory_gpu_display, na), row(R.string.memory_gpu_cache, na),
        ) else listOf(
            row(
                R.string.memory_gpu_frame,
                if (s.gpuFrameFound) text(
                    R.string.memory_gpu_frame_value, s.gpuFrames, s.gpuSeconds, s.gpuMedianMs, s.gpuLongestMs,
                ) else na,
            ),
            row(
                R.string.memory_gpu_display,
                if (s.gpuDisplayFound) text(
                    R.string.memory_gpu_display_value, s.gpuDisplayFrames, s.gpuDisplaySeconds,
                    s.gpuPresents, s.gpuDropped,
                ) else na,
            ),
            row(
                R.string.memory_gpu_cache,
                if (s.rtPoolMaxBytes >= 0 || s.textureHeldMaxBytes >= 0)
                    text(
                        R.string.memory_gpu_cache_value,
                        if (s.rtPoolMaxBytes >= 0) size(s.rtPoolMaxBytes / 1024) else na,
                        if (s.textureHeldMaxBytes >= 0) size(s.textureHeldMaxBytes / 1024) else na,
                    ) else na,
            ),
        )

        val top = when {
            s == null -> listOf(row(R.string.memory_section_top, reading))
            s.top.isEmpty() -> listOf(row(R.string.memory_section_top, text(R.string.memory_mac_none)))
            else -> s.top.map { p ->
                RowItem(
                    p.name,
                    value = text(R.string.memory_top_detail, size(p.pssKb), size(p.swapPssKb), p.pid),
                    keywords = "process pid ${p.pid}",
                )
            }
        }

        return listOf(
            Section(
                listOf(
                    NoteItem(text(R.string.settings_memory_note)),
                    RowItem(
                        text(R.string.memory_refresh), value = refresh, action = true,
                        keywords = "refresh update 刷新",
                    ) { turn++; a.changed(); refreshAsync() },
                ),
            ),
            Section(system, header = text(R.string.memory_section_system)),
            Section(mac, header = text(R.string.memory_section_macos)),
            Section(top, header = text(R.string.memory_section_top)),
            Section(gpu, header = text(R.string.memory_section_gpu)),
        )
    }

    private fun refreshAsync() {
        Thread {
            val fresh = MemoryStats.collect(a.filesDir)
            a.runOnUiThread {
                stats = fresh
                stamp = SimpleDateFormat("HH:mm:ss", Locale.US).format(Date())
            }
        }.apply { name = "xpple-memory"; start() }
    }

    private fun row(title: Int, value: String) = RowItem(text(title), value = value)

    private fun size(kb: Long): String {
        if (kb < 0) return text(R.string.memory_value_na)
        if (kb >= 1024L * 1024L) return String.format(Locale.US, "%.2f GB", kb / (1024.0 * 1024.0))
        return String.format(Locale.US, "%.0f MB", kb / 1024.0)
    }
}
