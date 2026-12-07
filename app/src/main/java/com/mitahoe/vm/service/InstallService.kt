package com.mitahoe.vm.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.VmRepository
import com.mitahoe.vm.engine.NativeBridge
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import org.json.JSONObject
import java.io.File

/**
 * The macOS install, in its own process (":installer").
 *
 * Henge's restore runs usbmuxd and idevicerestore on threads that keep process-wide state and cannot be
 * started twice; on iOS the user quits the app afterwards. Here the install gets a process of its own,
 * which ends when the restore does, so the app goes on to boot the new Mac without being closed.
 * Progress reaches the app's process through a small JSON file (progressFile).
 */
class InstallService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null
    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
    private var wake: PowerManager.WakeLock? = null
    @Volatile private var cancelled = false
    @Volatile private var active = false

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        if (intent?.action == ACTION_CANCEL) { // from the app's process: the restore lives here, so stop it here
            cancelled = true
            if (active) NativeBridge.vmStop()
            else { // nothing running in this process (it was started just for the cancel)
                intent.getStringExtra("vm")?.let { report(it, "failed", 101, 0.0, "Install cancelled.") }
                stopSelf()
            }
            return START_NOT_STICKY
        }
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel("install", "macOS install", NotificationManager.IMPORTANCE_LOW))
        val n: Notification = Notification.Builder(this, "install").setContentTitle("MiTahoe")
            .setContentText("Installing macOS").setSmallIcon(android.R.drawable.stat_sys_download).setOngoing(true).build()
        if (Build.VERSION.SDK_INT >= 34) startForeground(2, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE) else startForeground(2, n)
        wake = (getSystemService(Context.POWER_SERVICE) as PowerManager).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MiTahoe:install").apply { acquire() }
        val vmId = intent?.getStringExtra("vm") ?: return START_NOT_STICKY.also { stopSelf() }
        val ipsw = intent.getStringExtra("ipsw") ?: return START_NOT_STICKY.also { stopSelf() }
        scope.launch { run(vmId, File(ipsw)) }
        return START_NOT_STICKY
    }

    private fun report(vmId: String, state: String, step: Int, progress: Double, error: String? = null, stats: JSONObject? = null) {
        val f = progressFile(this, vmId)
        val tmp = File(f.path + ".tmp")
        tmp.writeText(JSONObject().put("state", state).put("step", step).put("progress", progress)
            .put("error", error ?: "").put("pid", android.os.Process.myPid()).put("at", System.currentTimeMillis())
            .put("stats", stats ?: JSONObject()).toString())
        tmp.renameTo(f)
    }

    /** The engine's stderr goes straight into lastLog (setStderrFile); this adds a line to it. */
    private fun saveLog(extra: String = "") {
        if (extra.isNotEmpty()) runCatching { lastLog(this).appendText(extra) }
    }

    private fun stats(): JSONObject? = runCatching { JSONObject(NativeBridge.vmStats()) }.getOrNull()

    private suspend fun run(vmId: String, ipsw: File) {
        val repo = VmRepository(this)
        val settings = AppSettings(this)
        val vm = repo.get(vmId)
        if (vm == null) { report(vmId, "failed", 101, 0.0, "machine not found"); finish(); return }
        active = true
        // Everything the engine prints, a crash report included, goes to this file synchronously.
        NativeBridge.setStderrFile(lastLog(this).path)
        try {
            report(vmId, "starting", 0, 0.0)
            Downloader.validateIpsw(ipsw)?.let { throw IllegalArgumentException(it) }
            val rom = VmService.ensureBootRom(settings)
            VmService.prepareEngine(this, vm)
            repo.workDir(vm).mkdirs()
            val err = NativeBridge.vmInstall(rom.path, repo.disk(vm).path, repo.aux(vm).path, vm.ecid, ipsw.path,
                repo.workDir(vm).path, VmService.ramFor(this, vm), vm.cpus)
            if (err != null) throw IllegalStateException(err)
            val started = System.currentTimeMillis()
            var stalled: String? = null
            while (true) {
                val p = NativeBridge.installProgress()
                val st = NativeBridge.vmState()
                report(vmId, "running", p[0].toInt(), p[1], stats = stats())
                if (st == NativeBridge.State.STOPPED || st == NativeBridge.State.IDLE) break
                // Step 0 is "detect": the boot ROM has to come up in DFU mode and show itself on the virtual USB
                // port. That takes seconds; if it has not happened in DETECT_LIMIT_MS the ROM is not running right.
                if (p[0].toInt() == 0 && p[1] == 0.0 && System.currentTimeMillis() - started > DETECT_LIMIT_MS) {
                    stalled = "The Mac's boot ROM did not reach DFU mode in ${DETECT_LIMIT_MS / 60000} minutes " +
                        "(restore step 0, no USB device). The engine log is in Diagnostics (Last install)."
                    NativeBridge.vmStop()
                    break
                }
                delay(500)
            }
            val step = NativeBridge.installProgress()[0].toInt()
            when {
                step == 100 -> { // HV_INSTALL_DONE
                    repo.save(vm.copy(installed = true))
                    repo.workDir(vm).deleteRecursively()
                    report(vmId, "done", step, 1.0)
                }
                cancelled -> report(vmId, "failed", step, 0.0, "Install cancelled.")
                stalled != null -> report(vmId, "failed", step, 0.0, stalled, stats())
                else -> report(vmId, "failed", step, 0.0,
                    "The install did not finish (step $step, ${NativeBridge.vmExitReason()}). See Diagnostics (Last install).", stats())
            }
            saveLog("\n[exit] step $step · ${NativeBridge.vmExitReason()} · stats ${stats()}\n")
        } catch (e: Exception) {
            report(vmId, "failed", 101, 0.0, e.message)
            saveLog("\n[error] ${e.message}\n")
        }
        finish()
    }

    private fun finish() {
        wake?.let { if (it.isHeld) it.release() }
        stopForeground(STOP_FOREGROUND_REMOVE)
        stopSelf()
        // The restore's threads and state go with the process; the app's process is untouched.
        android.os.Process.killProcess(android.os.Process.myPid())
    }

    companion object {
        const val ACTION_CANCEL = "com.mitahoe.vm.CANCEL_INSTALL"
        private const val DETECT_LIMIT_MS = 5 * 60_000L
        fun progressFile(context: Context, vmId: String) = File(context.filesDir, "install-$vmId.json")
        fun lastLog(context: Context) = File(context.filesDir, "install-last.log")
    }
}
