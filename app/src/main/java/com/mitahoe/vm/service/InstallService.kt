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

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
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

    private fun report(vmId: String, state: String, step: Int, progress: Double, error: String? = null) {
        val f = progressFile(this, vmId)
        val tmp = File(f.path + ".tmp")
        tmp.writeText(JSONObject().put("state", state).put("step", step).put("progress", progress)
            .put("error", error ?: "").put("pid", android.os.Process.myPid()).put("at", System.currentTimeMillis()).toString())
        tmp.renameTo(f)
    }

    private suspend fun run(vmId: String, ipsw: File) {
        val repo = VmRepository(this)
        val settings = AppSettings(this)
        val vm = repo.get(vmId)
        if (vm == null) { report(vmId, "failed", 101, 0.0, "machine not found"); finish(); return }
        try {
            report(vmId, "starting", 0, 0.0)
            Downloader.validateIpsw(ipsw)?.let { throw IllegalArgumentException(it) }
            val rom = VmService.ensureBootRom(settings)
            VmService.prepareEngine(this, vm)
            repo.workDir(vm).mkdirs()
            val err = NativeBridge.vmInstall(rom.path, repo.disk(vm).path, repo.aux(vm).path, vm.ecid, ipsw.path,
                repo.workDir(vm).path, VmService.ramFor(this, vm), vm.cpus)
            if (err != null) throw IllegalStateException(err)
            while (true) {
                val p = NativeBridge.installProgress()
                val st = NativeBridge.vmState()
                report(vmId, "running", p[0].toInt(), p[1])
                if (st == NativeBridge.State.STOPPED || st == NativeBridge.State.IDLE) break
                delay(500)
            }
            val step = NativeBridge.installProgress()[0].toInt()
            if (step == 100) { // HV_INSTALL_DONE
                repo.save(vm.copy(installed = true))
                repo.workDir(vm).deleteRecursively()
                report(vmId, "done", step, 1.0)
            } else {
                report(vmId, "failed", step, 0.0, "The install did not finish (step $step, ${NativeBridge.vmExitReason()}). See Diagnostics > Log.")
            }
        } catch (e: Exception) {
            report(vmId, "failed", 101, 0.0, e.message)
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
        fun progressFile(context: Context, vmId: String) = File(context.filesDir, "install-$vmId.json")
    }
}
