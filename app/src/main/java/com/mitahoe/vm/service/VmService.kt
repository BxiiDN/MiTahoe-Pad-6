package com.mitahoe.vm.service

import android.app.Notification
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.PendingIntent
import android.app.Service
import android.content.Context
import android.content.Intent
import android.content.pm.ServiceInfo
import android.os.Build
import android.os.IBinder
import android.os.PowerManager
import com.mitahoe.vm.MainActivity
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.HostLimits
import com.mitahoe.vm.data.MacOSRelease
import com.mitahoe.vm.data.VmConfig
import com.mitahoe.vm.data.VmRepository
import com.mitahoe.vm.engine.NativeBridge
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File
import java.net.HttpURLConnection
import java.net.URL

/** What the app is doing with the machines right now, observed by the UI. */
data class EngineStatus(
    val runningVmId: String? = null,
    val state: Int = NativeBridge.State.IDLE,
    val task: String = "",            // what the foreground work is
    val download: DownloadProgress = DownloadProgress(),
    val downloadBuild: String? = null,
    val installStep: Int = 0,
    /** Guest CPUs on and blocks translated in the installer's process (its own engine). */
    val installCpus: Int = 0,
    val installBlocks: Long = 0,
    val installProgress: Double = 0.0,
    val error: String? = null,
    val exitReason: String = "",
)

/**
 * Keeps the virtual Mac (and long downloads and installs) alive while the app is in the
 * background: a foreground service with a wake lock, as Android requires for long work.
 */
class VmService : Service() {
    override fun onBind(intent: Intent?): IBinder? = null

    override fun onCreate() {
        super.onCreate()
        val nm = getSystemService(NotificationManager::class.java)
        nm.createNotificationChannel(NotificationChannel(CHANNEL, "Virtual machine", NotificationManager.IMPORTANCE_LOW))
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int {
        val text = intent?.getStringExtra("text") ?: "MiTahoe is working"
        val pi = PendingIntent.getActivity(this, 0, Intent(this, MainActivity::class.java), PendingIntent.FLAG_IMMUTABLE)
        val n: Notification = Notification.Builder(this, CHANNEL)
            .setContentTitle("MiTahoe")
            .setContentText(text)
            .setSmallIcon(android.R.drawable.stat_sys_download)
            .setContentIntent(pi)
            .setOngoing(true)
            .build()
        if (Build.VERSION.SDK_INT >= 34) startForeground(1, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
        else startForeground(1, n)
        if (wake == null) {
            wake = (getSystemService(Context.POWER_SERVICE) as PowerManager)
                .newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "MiTahoe:vm").apply { acquire() }
        }
        return START_STICKY
    }

    override fun onDestroy() {
        wake?.let { if (it.isHeld) it.release() }
        wake = null
        super.onDestroy()
    }

    private var wake: PowerManager.WakeLock? = null

    companion object {
        private const val CHANNEL = "vm"
        private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Default)
        private val _status = MutableStateFlow(EngineStatus())
        val status: StateFlow<EngineStatus> = _status
        private var downloadJob: Job? = null
        private var monitorJob: Job? = null

        private fun update(f: (EngineStatus) -> EngineStatus) { _status.value = f(_status.value) }

        fun foreground(context: Context, text: String) {
            val i = Intent(context, VmService::class.java).putExtra("text", text)
            context.startForegroundService(i)
        }

        fun background(context: Context) {
            if (_status.value.runningVmId == null && downloadJob?.isActive != true) context.stopService(Intent(context, VmService::class.java))
        }

        // ---- Downloads ------------------------------------------------------------

        fun ipswFile(settings: AppSettings, r: MacOSRelease) = File(settings.ipswDir, "UniversalMac_${r.version}_${r.build}_Restore.ipsw")

        fun startDownload(context: Context, r: MacOSRelease, then: ((File) -> Unit)? = null) {
            if (downloadJob?.isActive == true) return
            val settings = AppSettings(context)
            foreground(context, "Downloading ${r.name} ${r.version}")
            update { it.copy(downloadBuild = r.build, task = "download", error = null) }
            downloadJob = scope.launch {
                try {
                    val f = Downloader.download(r.url, ipswFile(settings, r), r.sha1) { p -> update { it.copy(download = p) } }
                    then?.invoke(f)
                } catch (e: kotlinx.coroutines.CancellationException) {
                    // paused
                } catch (e: Exception) {
                    update { it.copy(error = e.message) }
                } finally {
                    update { it.copy(task = "") }
                    background(context)
                }
            }
        }

        fun pauseDownload() { downloadJob?.cancel() }

        // ---- Boot ROM ---------------------------------------------------------------

        /** Fetches AVPBooter from Apple's macOS 14.6.1 restore image (one range request) the first time. */
        suspend fun ensureBootRom(settings: AppSettings): File = withContext(Dispatchers.IO) {
            val f = settings.bootRom
            if (f.isFile && NativeBridge.bootromGenuine(f.readBytes())) return@withContext f
            f.parentFile?.mkdirs()
            val off = NativeBridge.bootromBlockOffset()
            val len = NativeBridge.bootromBlockLength()
            var last = "no answer"
            repeat(3) { attempt ->
                try {
                    val c = com.mitahoe.vm.data.AppleNet.openFollowing(NativeBridge.bootromUrl()) {
                        it.setRequestProperty("Range", "bytes=$off-${off + len - 1}")
                        it.connectTimeout = 20000
                        it.readTimeout = 60000
                    }
                    if (c.responseCode != 206) { last = "HTTP ${c.responseCode}"; return@repeat }
                    val block = c.inputStream.use { it.readBytes() }
                    if (block.size != len) { last = "${block.size} bytes"; return@repeat }
                    val rom = NativeBridge.bootromUnpack(block) ?: throw IllegalStateException("The boot ROM from Apple was not what MiTahoe expected; not used.")
                    f.writeBytes(rom)
                    return@withContext f
                } catch (e: IllegalStateException) {
                    throw e
                } catch (e: Exception) {
                    last = e.message ?: e.toString()
                }
                delay(1000L * (attempt + 1))
            }
            throw java.io.IOException("Could not get the boot ROM from Apple ($last)")
        }

        // ---- Install and run ---------------------------------------------------------

        fun prepareEngine(context: Context, vm: VmConfig) {
            val s = AppSettings(context)
            if (s.logToFile) NativeBridge.setLogFile(s.logFile.path)
            NativeBridge.setJitCacheMb(s.jitCacheMb)
            NativeBridge.setDisplay(vm.width, vm.height, 0, 0)
            NativeBridge.setPerfMode(perfModeCode(vm.perfMode))
            // A microphone only with sound on and the permission granted; without it the guest gets none.
            NativeBridge.setAudioInput(vm.audio && vm.microphone &&
                context.checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED)
            NativeBridge.setGpuEnv(s.driverPath(s.effectiveDriver(vm.gpuDriver)), s.llvmDis.takeIf { it.isFile }?.path,
                s.spirvVal.takeIf { it.isFile }?.path, s.gpuTmp.path)
        }

        fun perfModeCode(mode: String) = when (mode) { "powersave" -> 0; "performance" -> 2; else -> 1 }

        /**
         * Guest RAM for this start. In memory it is held to what fits now (safeGuestRamMb). When it may live in a file
         * (Settings: guest RAM "auto" or "file"), Android can write it out instead of ending the process, so up to
         * 4 GB (and about half the device) is allowed. With "adaptive RAM" on, the size follows what is free now,
         * 2 to 4 GB, instead of the machine's own figure.
         */
        fun ramFor(context: Context, vm: VmConfig): Long {
            val s = AppSettings(context)
            val am = context.getSystemService(Context.ACTIVITY_SERVICE) as android.app.ActivityManager
            val mi = android.app.ActivityManager.MemoryInfo().also { am.getMemoryInfo(it) }
            val totalMb = (mi.totalMem shr 20).toInt()
            val availMb = (mi.availMem shr 20).toInt()
            val ceiling = minOf(4096, (totalMb / 2 + 512) / 512 * 512)
            val fileOk = s.ramBacking != "memory"
            val want = if (s.adaptiveRam) ((availMb - 1536 - s.jitCacheMb + if (fileOk) 1024 else 0) / 512 * 512).coerceIn(2048, ceiling)
                else vm.ramMb
            val safe = HostLimits.safeGuestRamMb(context, s.jitCacheMb)
            return (if (fileOk) minOf(want, ceiling) else minOf(want, safe)).coerceAtLeast(1024).toLong()
        }

        /** Starts the install in InstallService's own process and follows its progress file. */
        fun install(context: Context, vm: VmConfig, ipsw: File) {
            val progress = InstallService.progressFile(context, vm.id)
            progress.delete()
            update { it.copy(task = "install", runningVmId = vm.id, error = null, installStep = 0, installProgress = 0.0) }
            context.startForegroundService(Intent(context, InstallService::class.java).putExtra("vm", vm.id).putExtra("ipsw", ipsw.path))
            monitorJob?.cancel()
            monitorJob = scope.launch {
                var last = System.currentTimeMillis()
                while (true) {
                    delay(500)
                    val j = runCatching { org.json.JSONObject(progress.readText()) }.getOrNull()
                    if (j != null) {
                        last = maxOf(last, j.optLong("at"))
                        val js = j.optJSONObject("stats")
                        update { it.copy(installStep = j.optInt("step"), installProgress = j.optDouble("progress"),
                            installCpus = js?.optInt("cpus_on") ?: 0, installBlocks = js?.optLong("blocks") ?: 0L,
                            state = if (j.optString("state") == "running") NativeBridge.State.RUNNING else it.state) }
                        when (j.optString("state")) {
                            "done" -> { update { it.copy(task = "", runningVmId = null, exitReason = "macOS installed") }; break }
                            "failed" -> { update { it.copy(task = "", runningVmId = null, error = j.optString("error")) }; break }
                        }
                        val pid = j.optInt("pid")
                        if (pid > 0 && j.optString("state") in setOf("starting", "running") && !File("/proc/$pid").exists()) {
                            // Android records why (low memory, a signal, battery policy) a moment after the process goes.
                            var why: String? = null
                            repeat(10) { if (why == null) { delay(300); why = ProcessHealth.exitOf(context, pid) } }
                            val step = j.optInt("step")
                            val line = "\n[died] the installer's process ended at step $step (${InstallService.stepName(step)}, " +
                                "${(j.optDouble("progress") * 100).toInt()}%): ${why ?: "Android recorded no reason"} · " +
                                "now ${ProcessHealth.memoryLine(context)}\n"
                            runCatching { InstallService.lastLog(context).appendText(line) }
                            update { it.copy(task = "", runningVmId = null,
                                error = "The installer's process ended at restore step $step (${InstallService.stepName(step)}): " +
                                    "${why ?: "no reason recorded"}. Your machine's disk is kept; Install again starts over. " +
                                    "Diagnostics › Installer › Last install has the full log.") }
                            break
                        }
                    }
                    if (System.currentTimeMillis() - last > 120_000) { // the installer process vanished (killed by Android)
                        update { it.copy(task = "", runningVmId = null, error = "The installer stopped responding; it may have been closed by Android. Start the install again.") }
                        break
                    }
                }
                progress.delete()
            }
        }

        fun start(context: Context, vm: VmConfig) {
            val repo = VmRepository(context)
            val settings = AppSettings(context)
            foreground(context, "${vm.name} is running")
            update { it.copy(task = "boot", runningVmId = vm.id, error = null) }
            scope.launch {
                try {
                    val rom = ensureBootRom(settings)
                    prepareEngine(context, vm)
                    // This boot's log (the previous one kept as boot-prev.log): the kernel's and Henge's output, and a
                    // fatal signal's report, written as they come, for Diagnostics' export.
                    val log = bootLog(context)
                    if (log.isFile) log.copyTo(File(context.filesDir, "boot-prev.log"), overwrite = true)
                    log.writeText("[start] ${vm.name} · macOS ${vm.macosVersion} · ${vm.cpus} CPUs · GPU driver ${vm.gpuDriver}\n" +
                        "[memory] ${ProcessHealth.memoryLine(context)}\n")
                    NativeBridge.setLogFile(log.path)
                    // pvg-vulkan's own always-on log (protocol handshake, failed draws, black presents): a fresh one
                    // per boot, in app storage (its upstream default, /tmp, does not exist on Android).
                    val gpuLog = gpuLogDir(context)
                    File(gpuLog, "pvg-vulkan-fail.log").let { f -> if (f.isFile) f.copyTo(File(gpuLog, "pvg-vulkan-fail.prev.log"), true); f.delete() }
                    android.system.Os.setenv("PVG_VULKAN_LOG_DIR", gpuLog.path, true)
                    val ram = ramFor(context, vm)
                    log.appendText("[ram] ${ProcessHealth.configureRamBacking(context, ram)}\n")
                    val saved = repo.savedState(vm)
                    val err = if (saved.isFile) {
                        NativeBridge.vmResume(rom.path, repo.disk(vm).path, repo.aux(vm).path, vm.ecid, vm.seed,
                            ram, vm.cpus, saved.path, vm.id).also { if (it == null) saved.delete() }
                    } else {
                        NativeBridge.vmBoot(rom.path, repo.disk(vm).path, repo.aux(vm).path, vm.ecid, vm.seed, ram, vm.cpus)
                    }
                    if (err != null) throw IllegalStateException(err)
                    watch(context, vm, installing = false)
                } catch (e: Exception) {
                    update { it.copy(task = "", runningVmId = null, error = e.message) }
                    background(context)
                }
            }
        }

        private fun watch(context: Context, vm: VmConfig, installing: Boolean) {
            monitorJob?.cancel()
            monitorJob = scope.launch {
                var tick = 0
                val mon = BootMonitor(context, bootLog(context))
                bootMonitor = mon
                while (true) {
                    val st = NativeBridge.vmState()
                    val p = NativeBridge.installProgress()
                    update { it.copy(state = st, installStep = p[0].toInt(), installProgress = p[1]) }
                    if (st == NativeBridge.State.STOPPED || st == NativeBridge.State.IDLE) break
                    runCatching { mon.tick(paused = st == NativeBridge.State.PAUSED) }
                    if (++tick % 10 == 0) saveBootStats(context, "running") // every 5 s: what the last moments looked like
                    delay(500)
                }
                val reason = NativeBridge.vmExitReason()
                runCatching { bootLog(context).appendText("[stopped] $reason\n") }
                saveBootStats(context, "stopped: $reason")
                if (installing) {
                    // host/install.h: step 100 is HV_INSTALL_DONE, 101 HV_INSTALL_FAILED.
                    val step = NativeBridge.installProgress()[0].toInt()
                    if (step == 100) VmRepository(context).save(vm.copy(installed = true, macosVersion = vm.macosVersion))
                    else update { it.copy(error = "The install did not finish (step $step, $reason). See Diagnostics > Log.") }
                }
                update { it.copy(task = "", runningVmId = null, exitReason = reason) }
                background(context)
            }
        }

        fun bootLog(context: Context) = File(context.filesDir, "boot-last.log")
        fun bootStatsFile(context: Context) = File(context.filesDir, "boot-last-stats.json")

        /** The running machine's counters (CPU, GPU pipeline, display, memory), kept for Diagnostics after it stops. */
        @Volatile private var bootMonitor: BootMonitor? = null
        fun gpuLogDir(context: Context) = File(context.filesDir, "gpu-logs").apply { mkdirs() }

        fun saveBootStats(context: Context, state: String) {
            runCatching {
                val j = org.json.JSONObject(NativeBridge.vmStats())
                j.put("vm_state", state).put("at", System.currentTimeMillis()).put("memory", ProcessHealth.memory(context))
                // The counters while the Mac was still running (a stopped machine's GPU reads as detached), and
                // the milestones the boot reached.
                bootMonitor?.let { m -> j.put("last_running", m.lastRunning ?: org.json.JSONObject.NULL).put("milestones", m.milestones()) }
                val tmp = File(bootStatsFile(context).path + ".tmp")
                tmp.writeText(j.toString())
                tmp.renameTo(bootStatsFile(context))
            }
        }

        fun stop() { scope.launch { NativeBridge.vmStop() } }

        /** The restore runs in InstallService's process; the cancel has to reach that process. */
        fun cancelInstall(context: Context) {
            val id = status.value.runningVmId
            context.startService(Intent(context, InstallService::class.java).setAction(InstallService.ACTION_CANCEL).putExtra("vm", id))
        }

        fun suspend(context: Context, vm: VmConfig) {
            scope.launch {
                val err = NativeBridge.vmSuspend(VmRepository(context).savedState(vm).path, vm.id)
                if (err != null) update { it.copy(error = err) }
            }
        }

        fun pause() { scope.launch { NativeBridge.vmPause()?.let { e -> update { it.copy(error = e) } } } }
        fun resume() { scope.launch { NativeBridge.vmContinue() } }

        fun restart(context: Context, vm: VmConfig) {
            scope.launch {
                NativeBridge.vmStop()
                while (NativeBridge.vmState() == NativeBridge.State.RUNNING) delay(200)
                start(context, vm)
            }
        }

        fun clearError() = update { it.copy(error = null) }
    }
}
