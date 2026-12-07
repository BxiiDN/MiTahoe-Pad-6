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
        // The previous install's log is kept (install-prev.log); this one starts empty. Everything the engine,
        // idevicerestore and usbmuxd print, a crash report included, goes to it synchronously.
        val log = lastLog(this)
        if (log.isFile) log.copyTo(File(filesDir, "install-prev.log"), overwrite = true)
        NativeBridge.setStderrFile(log.path)
        try {
            report(vmId, "starting", 0, 0.0)
            saveLog("[start] MiTahoe ${runCatching { packageManager.getPackageInfo(packageName, 0).versionName }.getOrNull()} · " +
                "${ipsw.name} (${ipsw.length() shr 20} MB) · ${vm.cpus} CPUs · pid ${android.os.Process.myPid()}\n")
            saveLog("[memory] ${ProcessHealth.memoryLine(this)}\n")
            saveLog("[battery] ${if (ProcessHealth.batteryUnrestricted(this)) "unrestricted" else
                "optimised: the system may stop the install in the background (Settings > Apps > MiTahoe > Battery > No restrictions)"}\n")
            // Apple hosts a DNS filter hides: the native HTTPS client (signing requests to gs.apple.com) dials the
            // address found with DNS over HTTPS, still checking Apple's certificate for the host's own name.
            val overrides = com.mitahoe.vm.data.AppleNet.nativeOverrides()
            android.system.Os.setenv("MITAHOE_HOSTS", overrides, true)
            com.mitahoe.vm.data.AppleNet.HOSTS.forEach { saveLog("[dns] ${com.mitahoe.vm.data.AppleNet.resolve(it).describe()}\n") }
            Downloader.validateIpsw(ipsw)?.let { throw IllegalArgumentException(it) }
            val rom = VmService.ensureBootRom(settings)
            VmService.prepareEngine(this, vm)
            repo.workDir(vm).mkdirs()
            val ram = VmService.ramFor(this, vm)
            saveLog("[ram] ${ProcessHealth.configureRamBacking(this, ram)}\n")
            val err = NativeBridge.vmInstall(rom.path, repo.disk(vm).path, repo.aux(vm).path, vm.ecid, ipsw.path,
                repo.workDir(vm).path, ram, vm.cpus)
            if (err != null) throw IllegalStateException(err)
            val started = System.currentTimeMillis()
            var stalled: String? = null
            var lastBeat = 0L
            var lastStep = -1
            while (true) {
                val p = NativeBridge.installProgress()
                val st = NativeBridge.vmState()
                val js = stats()
                report(vmId, "running", p[0].toInt(), p[1], stats = js)
                val now = System.currentTimeMillis()
                if (p[0].toInt() != lastStep) {
                    lastStep = p[0].toInt()
                    saveLog("[step] ${(now - started) / 1000} s: step $lastStep (${stepName(lastStep)})\n")
                }
                if (now - lastBeat >= HEARTBEAT_MS) { // the last of these before a silent end says how it was going
                    lastBeat = now
                    saveLog("[heartbeat] ${(now - started) / 1000} s · step ${p[0].toInt()} ${(p[1] * 100).toInt()}% · " +
                        "blocks ${js?.optLong("blocks")} · CPUs on ${js?.optInt("cpus_on")} · ${ProcessHealth.memoryLine(this)}\n")
                }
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
                    "The install did not finish at step $step (${stepName(step)}): ${lastRestoreError() ?: NativeBridge.vmExitReason()}. " +
                        "Your machine's disk is kept. Diagnostics > Installer > Last install has the full log.", stats())
            }
            saveLog("\n[exit] step $step · ${NativeBridge.vmExitReason()} · stats ${stats()}\n")
        } catch (e: Exception) {
            report(vmId, "failed", 101, 0.0, e.message)
            saveLog("\n[error] ${e.message}\n")
        }
        finish()
    }

    /** The last error idevicerestore or the engine wrote (ASR, restored, TSS ...), for the message. */
    private fun lastRestoreError(): String? = runCatching {
        lastLog(this).readLines().lastOrNull { l ->
            l.startsWith("ERROR") || l.contains("Unable to") || l.contains("Failed to") || l.contains("ASR") && l.contains("rror")
        }?.trim()?.take(240)
    }.getOrNull()

    override fun onTrimMemory(level: Int) {
        super.onTrimMemory(level)
        saveLog("[trim] Android asked for memory back (level $level) · ${ProcessHealth.memoryLine(this)}\n")
    }

    override fun onLowMemory() {
        super.onLowMemory()
        saveLog("[low-memory] ${ProcessHealth.memoryLine(this)}\n")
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
        private const val HEARTBEAT_MS = 30_000L
        /** idevicerestore's RESTORE_STEP_* as Henge reports them (host/install.h). */
        fun stepName(step: Int) = when (step) {
            0 -> "detect: the Mac in DFU mode"; 1 -> "prepare: iBSS, iBEC, signing, restore ramdisk"
            2 -> "system image over ASR"; 3 -> "verifying the system image"; 4 -> "firmware"
            5 -> "baseband"; 6 -> "firmware updates (FUD)"; 7 -> "restore images (personalised, streamed)"
            100 -> "done"; 101 -> "failed"; else -> "step $step"
        }
        fun progressFile(context: Context, vmId: String) = File(context.filesDir, "install-$vmId.json")
        fun lastLog(context: Context) = File(context.filesDir, "install-last.log")
    }
}
