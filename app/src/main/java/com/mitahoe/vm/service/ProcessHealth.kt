package com.mitahoe.vm.service

import android.app.ActivityManager
import android.app.ApplicationExitInfo
import android.content.Context
import android.os.Build
import android.os.PowerManager
import androidx.annotation.RequiresApi
import android.system.Os
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.HostLimits
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * How MiTahoe's processes live and die, from Android itself (no ADB): why a process ended
 * (ApplicationExitInfo: low memory, crash, signal, killed by the system or the user), how much memory the
 * device and this process have, and whether battery optimisation may stop the app in the background.
 *
 * Also where guest RAM lives. Anonymous guest RAM (the default) can only be given back by killing the process
 * when Android runs short; on the Pad 6 an install with 2 GB of guest RAM ran with about 2.3 GB available and its
 * process ended without a word at "restore image 20%". Guest RAM backed by a file (Henge's HV_RAM_FILE) can be
 * written out and dropped by the kernel instead. It is used when the guest's RAM does not fit comfortably in what
 * is available.
 */
object ProcessHealth {
    private val fmt get() = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ssZ", Locale.US)

    fun reasonName(r: Int): String = when (r) {
        ApplicationExitInfo.REASON_LOW_MEMORY -> "low memory (Android's low-memory killer)"
        ApplicationExitInfo.REASON_CRASH -> "crash (Java)"
        ApplicationExitInfo.REASON_CRASH_NATIVE -> "crash (native)"
        ApplicationExitInfo.REASON_ANR -> "not responding (ANR)"
        ApplicationExitInfo.REASON_SIGNALED -> "ended by a signal"
        ApplicationExitInfo.REASON_EXIT_SELF -> "ended itself"
        ApplicationExitInfo.REASON_USER_REQUESTED -> "stopped by the user"
        ApplicationExitInfo.REASON_USER_STOPPED -> "user stopped the app"
        ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "excessive resource use"
        ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "a dependency died"
        ApplicationExitInfo.REASON_INITIALIZATION_FAILURE -> "initialisation failure"
        ApplicationExitInfo.REASON_PERMISSION_CHANGE -> "permission changed"
        ApplicationExitInfo.REASON_OTHER -> "killed by the system (other: battery saver, freezer or vendor policy)"
        14 -> "frozen and killed (cached-app freezer)" // REASON_FREEZER, API 33
        else -> "unknown ($r)"
    }

    private fun exits(context: Context, pid: Int = 0, max: Int = 8): List<ApplicationExitInfo> =
        if (Build.VERSION.SDK_INT < 30) emptyList() else runCatching {
            (context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager)
                .getHistoricalProcessExitReasons(context.packageName, pid, max)
        }.getOrDefault(emptyList())

    @RequiresApi(30)
    fun describe(e: ApplicationExitInfo): String =
        "${e.processName} pid ${e.pid}: ${reasonName(e.reason)}" +
            (if (e.reason == ApplicationExitInfo.REASON_SIGNALED || e.reason == ApplicationExitInfo.REASON_CRASH_NATIVE) " (signal ${e.status})" else "") +
            " at ${fmt.format(Date(e.timestamp))}, RSS ${e.rss / 1024} MB, PSS ${e.pss / 1024} MB" +
            (e.description?.let { " · $it" } ?: "")

    /** Why process [pid] ended, if Android has recorded it yet. */
    fun exitOf(context: Context, pid: Int): String? =
        if (Build.VERSION.SDK_INT < 30) null else exits(context, pid, 1).firstOrNull()?.let { describe(it) }

    fun exitsJson(context: Context): JSONArray = if (Build.VERSION.SDK_INT < 30) JSONArray() else JSONArray(exits(context).map { e ->
        JSONObject().put("process", e.processName).put("pid", e.pid).put("reason", reasonName(e.reason))
            .put("status", e.status).put("importance", e.importance).put("rss_mb", e.rss / 1024).put("pss_mb", e.pss / 1024)
            .put("time", fmt.format(Date(e.timestamp))).put("description", e.description ?: "")
            .put("trace", if (e.reason == ApplicationExitInfo.REASON_CRASH_NATIVE || e.reason == ApplicationExitInfo.REASON_ANR)
                // A native crash's tombstone or an ANR's stack traces, as Android kept them (the start: the crashing thread).
                runCatching { e.traceInputStream?.use { s -> val b = s.readBytes(); String(b, 0, minOf(b.size, 32 * 1024), Charsets.UTF_8) } }.getOrNull() ?: ""
                else "")
    })

    fun memory(context: Context): JSONObject {
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
        val mi = ActivityManager.MemoryInfo().also { am.getMemoryInfo(it) }
        val status = runCatching { File("/proc/self/status").readLines() }.getOrDefault(emptyList())
        fun field(name: String) = status.firstOrNull { it.startsWith("$name:") }?.split(Regex("\\s+"))?.getOrNull(1)?.toLongOrNull()?.div(1024)
        return JSONObject().put("total_mb", mi.totalMem shr 20).put("available_mb", mi.availMem shr 20)
            .put("low_memory", mi.lowMemory).put("threshold_mb", mi.threshold shr 20)
            .put("process_rss_mb", field("VmRSS") ?: -1).put("process_swap_mb", field("VmSwap") ?: -1)
            .put("process_rss_file_mb", field("RssFile") ?: -1).put("process_rss_shmem_mb", field("RssShmem") ?: -1)
            .put("memory_class_mb", am.memoryClass)
    }

    fun memoryLine(context: Context): String {
        val m = memory(context)
        return "avail ${m.optLong("available_mb")} MB of ${m.optLong("total_mb")} MB${if (m.optBoolean("low_memory")) " (LOW)" else ""}, " +
            "process RSS ${m.optLong("process_rss_mb")} MB (file ${m.optLong("process_rss_file_mb")}, shmem " +
            "${m.optLong("process_rss_shmem_mb")}), swap ${m.optLong("process_swap_mb")} MB"
    }

    fun batteryUnrestricted(context: Context): Boolean =
        (context.getSystemService(Context.POWER_SERVICE) as PowerManager).isIgnoringBatteryOptimizations(context.packageName)

    /**
     * Guest RAM backing for a machine of [ramMb]: a file in app storage when that RAM plus Android's reserve does not
     * fit in what is available now (or the user chose it), anonymous memory otherwise. Sets HV_RAM_FILE for Henge
     * (vmapple.c opens it, unlinks it at once, maps it shared) and returns a line for the log.
     */
    fun configureRamBacking(context: Context, ramMb: Long): String {
        val s = AppSettings(context)
        val availMb = memory(context).optLong("available_mb")
        val reserve = 1536L + s.jitCacheMb
        val wantFile = when (s.ramBacking) {
            "file" -> true
            "memory" -> false
            else -> ramMb + reserve > availMb
        }
        return if (wantFile) {
            val f = File(context.filesDir, "guest-ram.bin")
            Os.setenv("HV_RAM_FILE", f.path, true)
            "guest RAM $ramMb MB backed by a file in app storage (available $availMb MB < $ramMb + $reserve MB reserve, " +
                "setting ${s.ramBacking}): Android can write it out instead of ending the process"
        } else {
            runCatching { Os.unsetenv("HV_RAM_FILE") }
            "guest RAM $ramMb MB in memory (available $availMb MB, setting ${s.ramBacking})"
        }
    }

    /** HostLimits' view, for the report. */
    fun safeGuestRamMb(context: Context): Int = HostLimits.safeGuestRamMb(context, AppSettings(context).jitCacheMb)
}
