package com.mitahoe.vm.service

import android.content.Context
import android.os.Handler
import android.os.HandlerThread
import android.os.Process
import java.io.File
import java.io.PrintWriter
import java.io.StringWriter
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * What a process leaves behind before Android ends it.
 *
 * - A Java crash's stack trace (Android's exit record says only "crash"): written synchronously by the default
 *   uncaught-exception handler, then the crash goes on as before.
 * - Which threads use the CPU. On the Pad 6 Android ended MiTahoe for "EXCESSIVE CPU USAGE" (10.6 s of CPU in
 *   5 minutes) while it sat in the background with no Mac running, and its exit record cannot say which thread.
 *   Every 60 s the per-thread CPU time (/proc/self/task/<tid>/stat) since the previous sample is appended for the
 *   busiest threads, so the record before such a kill names them. Reading ~100 small files once a minute costs
 *   a few milliseconds.
 */
object HealthLog {
    private val fmt get() = SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ssZ", Locale.US)

    fun javaCrashFile(context: Context) = File(context.filesDir, "crash-java.log")
    fun threadsFile(context: Context) = File(context.filesDir, "threads-${processSuffix()}.log")

    private fun processSuffix(): String =
        runCatching { File("/proc/self/cmdline").readText().trimEnd('\u0000').substringAfter(':', "main") }.getOrDefault("main")

    fun install(context: Context) {
        val app = context.applicationContext
        val prior = Thread.getDefaultUncaughtExceptionHandler()
        Thread.setDefaultUncaughtExceptionHandler { t, e ->
            runCatching {
                val sw = StringWriter()
                e.printStackTrace(PrintWriter(sw))
                val f = javaCrashFile(app)
                if (f.length() > 256 * 1024) f.delete()
                f.appendText("=== ${fmt.format(Date())} · process ${processSuffix()} pid ${Process.myPid()} · thread ${t.name}\n" +
                    "memory: ${ProcessHealth.memoryLine(app)}\n$sw\n")
            }
            prior?.uncaughtException(t, e)
        }
        startSampler(app)
    }

    // ---- per-thread CPU ----------------------------------------------------------------------------

    data class Sample(val name: String, val ticks: Long)

    /** utime + stime of every thread of this process, in clock ticks, by tid. */
    fun sample(): Map<Int, Sample> {
        val out = HashMap<Int, Sample>()
        File("/proc/self/task").listFiles()?.forEach { d ->
            val tid = d.name.toIntOrNull() ?: return@forEach
            runCatching {
                val stat = File(d, "stat").readText()
                val close = stat.lastIndexOf(')')
                val name = stat.substring(stat.indexOf('(') + 1, close)
                val f = stat.substring(close + 2).split(' ')
                // fields after ")": state(0) ppid(1) ... utime is field 14 of stat, index 11 here; stime index 12
                out[tid] = Sample(name, f[11].toLong() + f[12].toLong())
            }
        }
        return out
    }

    /** Per-thread CPU since the previous call; one per caller so their windows do not mix. */
    class ThreadCpu {
        private var last: Map<Int, Sample> = emptyMap()
        private var lastAt = 0L

        /** The busiest threads since the previous call: "name(tid) 1.23 s", at most [n], and the total. */
        @Synchronized
        fun busiest(n: Int = 5): Pair<String, Double> {
        val now = HealthLog.sample()
        val t = android.os.SystemClock.elapsedRealtime()
        val hz = 100.0 // USER_HZ on Android
        val deltas = now.mapNotNull { (tid, s) ->
            val before = last[tid]?.ticks ?: if (lastAt == 0L) s.ticks else 0L
            val d = s.ticks - before
            if (d > 0) Triple(tid, s.name, d / hz) else null
        }.sortedByDescending { it.third }
        val total = deltas.sumOf { it.third }
        val window = if (lastAt == 0L) 0.0 else (t - lastAt) / 1000.0
        last = now
        lastAt = t
        val line = deltas.take(n).joinToString(", ") { "${it.second}(${it.first}) %.2f s".format(Locale.US, it.third) }
        return "CPU %.2f s in %.0f s: %s".format(Locale.US, total, window, line.ifEmpty { "idle" }) to total
        }
    }

    private fun startSampler(app: Context) {
        val th = HandlerThread("mitahoe-health", Process.THREAD_PRIORITY_BACKGROUND).apply { start() }
        val h = Handler(th.looper)
        val cpu = ThreadCpu()
        cpu.busiest() // baseline
        h.postDelayed(object : Runnable {
            override fun run() {
                runCatching {
                    val (line, total) = cpu.busiest()
                    val f = threadsFile(app)
                    if (f.length() > 64 * 1024) { // keep the newest half
                        val keep = f.readText().takeLast(32 * 1024)
                        f.writeText(keep.substringAfter('\n'))
                    }
                    // Quiet minutes are not worth a line unless something ran.
                    if (total >= 0.2) f.appendText("${fmt.format(Date())} $line\n")
                }
                h.postDelayed(this, 60_000)
            }
        }, 60_000)
    }
}
