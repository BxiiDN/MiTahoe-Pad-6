package com.mitahoe.vm.diag

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.hardware.input.InputManager
import android.net.ConnectivityManager
import android.net.NetworkCapabilities
import android.os.Build
import android.os.StatFs
import android.view.InputDevice
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.HostLimits
import com.mitahoe.vm.engine.NativeBridge
import com.mitahoe.vm.service.Downloader
import com.mitahoe.vm.service.VmService
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.URL

/**
 * Every test the app can run on the tablet by itself, in one pass: CPU, JIT, MMU, SMP, LSE2, Vulkan (both drivers),
 * Metal shaders on the GPU, installer prerequisites, input devices, audio, network and storage.
 *
 * Each result is PASS (its output was checked), FAIL, SKIP (could not run here, with the reason) or INFO
 * (a fact, not a verdict). Nothing is reported as passing because it did not fail to start.
 */
class DiagnosticsRunner(private val context: Context) {
    enum class Status { PASS, FAIL, SKIP, INFO }
    data class Result(val area: String, val name: String, val status: Status, val detail: String, val seconds: Double, val data: Any? = null)

    private val settings = AppSettings(context)

    /** Runs everything; [onResult] is called as each one finishes, [onStep] before each starts. */
    fun runAll(onStep: (String) -> Unit, onResult: (Result) -> Unit): List<Result> {
        val out = mutableListOf<Result>()
        fun add(r: Result) { out += r; onResult(r) }
        fun timed(area: String, name: String, block: () -> Triple<Status, String, Any?>) {
            onStep("$area: $name")
            val t0 = System.nanoTime()
            val r = try { block() } catch (e: Throwable) { Triple(Status.FAIL, "${e.javaClass.simpleName}: ${e.message}", null) }
            add(Result(area, name, r.first, r.second, (System.nanoTime() - t0) / 1e9, r.third))
        }
        // Only a Mac booted in this process shares the GPU; an install runs in its own process without one.
        val vmRunning = VmService.status.value.runningVmId != null && VmService.status.value.task != "install"

        // ---- Host ----
        timed("Host", "Device and CPU") {
            val h = HostLimits.parse(NativeBridge.hostProbe())
            val emu = h.optJSONArray("apple_features_emulated")
            Triple(Status.INFO, "${h.optString("model")} · ${h.optString("soc")} · Android ${h.optString("android_release")} · " +
                "KVM ${if (h.optJSONObject("kvm")?.optBoolean("usable") == true) "usable" else "not usable (JIT)"} · " +
                "emulated: ${emu?.let { a -> (0 until a.length()).joinToString(", ") { a.getString(it) } } ?: "?"}", h)
        }

        // ---- CPU, JIT, MMU, SMP, LSE2: the engine's own tests, each in a child process ----
        val suites = listOf("classify", "operands", "jit_region", "code_cache", "jit", "mem", "mmu", "exc", "lse2", "smp", "dt_fixup")
        for (s in suites) {
            val area = when (s) { "mmu" -> "MMU"; "smp" -> "SMP"; "jit", "jit_region", "code_cache", "classify", "operands" -> "JIT"; else -> "CPU" }
            timed(area, s) {
                val j = HostLimits.parse(NativeBridge.selfTest(s)).optJSONArray("suites")?.optJSONObject(0)
                    ?: return@timed Triple(Status.FAIL, "no result", null)
                val res = j.optString("result")
                Triple(if (res == "pass") Status.PASS else Status.FAIL,
                    "${j.optString("what")}: $res" + (if (res != "pass") "\n" + j.optString("log").takeLast(1200) else ""), j)
            }
        }

        // ---- Vulkan: both drivers ----
        val drivers = listOf("Qualcomm (system)" to null as String?) +
            (if (settings.bundledTurnip.isFile) listOf("Mesa Turnip (bundled)" to settings.bundledTurnip.path) else emptyList())
        val vulkanApi = HashMap<String, Pair<String, Boolean>>()
        for ((label, icd) in drivers) {
            timed("Vulkan", label) {
                val p = HostLimits.parse(NativeBridge.vulkanProbe(icd))
                val dev = p.optJSONArray("devices")?.optJSONObject(0)
                if (dev == null) Triple(Status.FAIL, p.optString("error").ifEmpty { "no Vulkan device" }, p)
                else {
                    val api = dev.optString("api")
                    val ok12 = api.split('.').let { (it.getOrNull(0)?.toIntOrNull() ?: 0) > 1 || (it.getOrNull(1)?.toIntOrNull() ?: 0) >= 2 }
                    vulkanApi[label] = api to ok12
                    val swapchain = dev.optJSONObject("extensions")?.optBoolean("VK_KHR_swapchain") == true
                    // Below 1.2 a driver cannot run the guest GPU engine; with a swapchain it still shows the screen.
                    val role = when {
                        ok12 && swapchain -> "GPU engine and display"
                        ok12 -> "GPU engine (no swapchain: the screen is shown by the system driver or a CPU copy)"
                        swapchain -> "display only (the GPU engine needs Vulkan 1.2; Turnip runs it)"
                        else -> "not usable"
                    }
                    Triple(if (ok12) Status.PASS else if (swapchain) Status.INFO else Status.FAIL,
                        "${dev.optString("name")} · Vulkan $api · ${dev.optString("driver_name")} · used for: $role", p)
                }
            }
        }

        // ---- Metal -> SPIR-V -> this GPU ----
        // The validator and a writable temporary folder, as the engine has them when a Mac runs.
        NativeBridge.setGpuEnv(null, settings.llvmDis.takeIf { it.isFile }?.path, settings.spirvVal.takeIf { it.isFile }?.path, settings.gpuTmp.path)
        for ((label, icd) in drivers) {
            timed("GPU levels", "1 · Synthetic GPU test: $label") {
                if (vmRunning) return@timed Triple(Status.SKIP, "a Mac is running (its GPU must not be shared with the test)", null)
                // The engine needs Vulkan 1.2; a 1.1 driver is reported as such, not run into a crash.
                val api = vulkanApi[label]
                if (api != null && !api.second) return@timed Triple(Status.SKIP, "this driver offers Vulkan ${api.first}; the GPU engine needs 1.2 or newer", null)
                val r = HostLimits.parse(NativeBridge.gpuSelftest(icd))
                val passed = r.optInt("passed")
                val of = r.optInt("of", 3)
                val parts = listOf("translate", "render", "compute").joinToString(" · ") { k ->
                    val o = r.optJSONObject(k); "$k ${if (o?.optBoolean("ok") == true) "ok" else "FAILED"}" +
                        (o?.optString("detail")?.takeIf { it.isNotEmpty() && o.optBoolean("ok") != true }?.let { " ($it)" } ?: "") +
                        (o?.optString("error")?.takeIf { it.isNotEmpty() }?.let { " ($it)" } ?: "")
                }
                Triple(if (passed == of) Status.PASS else Status.FAIL, "$passed/$of: $parts${r.optString("error").takeIf { it.isNotEmpty() }?.let { " — $it" } ?: ""}", r)
            }
        }

        // ---- The last install's log (InstallService's process writes it as it goes) ----
        timed("Installer", "Last install") {
            val f = com.mitahoe.vm.service.InstallService.lastLog(context)
            if (!f.isFile) Triple(Status.SKIP, "no install has run yet", null)
            else {
                val text = f.readText()
                val lines = text.lines()
                val crash = lines.firstOrNull { it.startsWith("[crash] signal") || it.startsWith("hengevm: signal") }
                val died = lines.lastOrNull { it.startsWith("[died]") }
                val exit = lines.lastOrNull { it.startsWith("[exit]") || it.startsWith("[error]") }
                val lastStep = lines.lastOrNull { it.startsWith("[step]") }
                val lastBeat = lines.lastOrNull { it.startsWith("[heartbeat]") }
                val errors = lines.filter { it.startsWith("ERROR") || it.contains("Unable to") || it.contains("Failed to") }.takeLast(8)
                val st = when {
                    crash != null || died != null -> Status.FAIL
                    exit?.contains("step 100") == true -> Status.PASS
                    exit != null -> Status.FAIL
                    else -> Status.INFO
                }
                val head = crash?.let { "the installer's process crashed: $it" } ?: died?.removePrefix("[died] ")
                    ?: exit ?: "still running, or ended without a word (see the exit reasons below) · last ${lastStep ?: "step unknown"}"
                Triple(st, head, JSONObject().put("last_step", lastStep ?: "").put("last_heartbeat", lastBeat ?: "")
                    .put("errors", JSONArray(errors)).put("log_tail", text.takeLast(8000)).put("bytes", text.length)
                    .put("modified", java.text.SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ssZ", java.util.Locale.US).format(java.util.Date(f.lastModified()))))
            }
        }

        // ---- How MiTahoe's processes ended (Android's own record, no ADB) ----
        timed("System", "Process exits") {
            val ex = com.mitahoe.vm.service.ProcessHealth.exitsJson(context)
            val lowMem = (0 until ex.length()).count { ex.getJSONObject(it).optString("reason").startsWith("low memory") }
            val first = if (ex.length() > 0) ex.getJSONObject(0) else null
            Triple(if (lowMem > 0) Status.FAIL else Status.INFO,
                if (first == null) "no exits recorded" else "latest: ${first.optString("process")} ${first.optString("reason")} at " +
                    "${first.optString("time")} (RSS ${first.optLong("rss_mb")} MB); $lowMem of ${ex.length()} recent exits were low-memory kills",
                JSONObject().put("exits", ex))
        }
        timed("System", "Memory") {
            val m = com.mitahoe.vm.service.ProcessHealth.memory(context)
            val safe = com.mitahoe.vm.service.ProcessHealth.safeGuestRamMb(context)
            Triple(if (m.optBoolean("low_memory")) Status.FAIL else Status.INFO,
                "${m.optLong("available_mb")} MB available of ${m.optLong("total_mb")} MB · guest RAM that fits now $safe MB · " +
                    "guest RAM backing: ${settings.ramBacking} (auto: a file in app storage when it does not fit in memory)",
                m.put("safe_guest_ram_mb", safe).put("ram_backing", settings.ramBacking))
        }
        timed("System", "Battery optimisation") {
            val ok = com.mitahoe.vm.service.ProcessHealth.batteryUnrestricted(context)
            Triple(if (ok) Status.PASS else Status.INFO,
                if (ok) "unrestricted: Android will not stop MiTahoe for battery reasons"
                else "optimised: HyperOS may stop a long install or a running Mac in the background (Settings > Apps > MiTahoe > Battery > No restrictions)",
                null)
        }

        // ---- The GPU, level by level: what each counter proves ----
        val live = vmRunning && NativeBridge.vmState() == NativeBridge.State.RUNNING
        val bootStats = if (live) HostLimits.parse(NativeBridge.vmStats())
            else runCatching { JSONObject(VmService.bootStatsFile(context).readText()) }.getOrNull()
        val src = if (live) "the running Mac" else bootStats?.let { "the last boot (${it.optString("vm_state")})" }
        // A stopped machine's GPU reads as detached: use the counters from while it ran.
        val running = if (live) bootStats else bootStats?.optJSONObject("last_running") ?: bootStats
        val gs = running?.optJSONObject("gpu")
        val ds = running?.optJSONObject("display")
        timed("GPU levels", "2a · macOS's GPU driver at the device") {
            val mm = gs?.optJSONObject("driver_mmio")
            if (mm == null) Triple(Status.SKIP, "no Mac has run since this version was installed", null)
            else {
                val n = mm.optLong("gfx_reads") + mm.optLong("gfx_writes") + mm.optLong("iosfc_reads") + mm.optLong("iosfc_writes")
                Triple(if (n > 0) Status.PASS else Status.INFO,
                    if (n > 0) "$src: AppleParavirtGPU reached the device ${"%.1f".format(mm.optLong("first_access_ms") / 1000.0)} s after it was created: " +
                        "${mm.optLong("gfx_reads")}/${mm.optLong("gfx_writes")} gfx and ${mm.optLong("iosfc_reads")}/${mm.optLong("iosfc_writes")} IOSurface reads/writes"
                    else "$src: macOS's GPU driver never touched the device. Then the boot did not get as far as the GPU kext, " +
                        "or the kext did not match: a boot problem, not a Vulkan one", mm)
            }
        }
        timed("GPU levels", "2 · Guest Metal execution") {
            if (gs == null) Triple(Status.SKIP, "no Mac has run since this version was installed (level 1, the synthetic test, is above)", null)
            else {
                val n = gs.optLong("metal_translated") + gs.optLong("draws") + gs.optLong("dispatches")
                Triple(if (n > 0) Status.PASS else Status.INFO,
                    "$src: ${gs.optLong("metal_translated")} Metal shaders translated, ${gs.optLong("shaders_compiled")} compiled, " +
                        "${gs.optLong("submits")} submits, ${gs.optLong("draws")} draws, ${gs.optLong("dispatches")} dispatches, " +
                        "device lost ${gs.optLong("device_lost")}" + if (n == 0L) " (macOS has not used the GPU yet: it does so from WindowServer on)" else "",
                    gs)
            }
        }
        timed("GPU levels", "3 · WindowServer frames (guest scanouts)") {
            if (gs == null) Triple(Status.SKIP, "no Mac has run since this version was installed", null)
            else Triple(if (gs.optLong("gpu_frames") > 0) Status.PASS else Status.INFO,
                "$src: ${gs.optLong("gpu_frames")} frames the guest GPU drew for the display, ${gs.optLong("scanout_failures")} scanout failures, " +
                    "${gs.optLong("irqs")} GPU interrupts", gs)
        }
        timed("GPU levels", "4 · Frames on the Android Surface") {
            if (ds == null) Triple(Status.SKIP, "no Mac screen has been shown since this version was installed", null)
            else Triple(if (ds.optLong("surface_frames_gpu") > 0) Status.PASS else Status.INFO,
                "$src: ${ds.optLong("surface_frames_gpu")} guest-GPU frames and ${ds.optLong("surface_frames_boot")} boot-framebuffer frames " +
                    "shown through ${ds.optString("path")}; ${ds.optLong("unchanged_skipped")} unchanged frames skipped" +
                    ds.optString("error").let { if (it.isNotEmpty()) " · $it" else "" }, ds)
        }

        timed("Boot", "Milestones") {
            val ms = bootStats?.optJSONArray("milestones")
            if (ms == null || ms.length() == 0) Triple(Status.SKIP, "no boot recorded with milestones yet (from 0.3.7)", null)
            else {
                val names = (0 until ms.length()).map { ms.getJSONObject(it) }
                Triple(Status.INFO, "reached: " + names.joinToString(" → ") { "${it.optString("name")} (${"%.0f".format(it.optDouble("s"))} s)" },
                    JSONObject().put("milestones", ms))
            }
        }
        timed("GPU levels", "pvg-vulkan's own log") {
            val f = File(VmService.gpuLogDir(context), "pvg-vulkan-fail.log")
            if (!f.isFile) Triple(Status.SKIP, "pvg-vulkan has written nothing (it writes when the guest's driver talks to it)", null)
            else {
                val text = f.readText()
                val lines = text.lines().filter { it.isNotBlank() }
                val proto = lines.firstOrNull { it.contains("protocol_version") }
                Triple(Status.INFO, "${lines.size} lines${proto?.let { " · $it" } ?: ""} · last: ${lines.lastOrNull()?.take(200) ?: ""}",
                    JSONObject().put("tail", text.takeLast(12000)))
            }
        }
        timed("System", "Java crashes") {
            val f = com.mitahoe.vm.service.HealthLog.javaCrashFile(context)
            if (!f.isFile) Triple(Status.PASS, "none recorded (from 0.3.7)", null)
            else {
                val text = f.readText()
                val last = text.substringAfterLast("=== ")
                Triple(Status.FAIL, last.lines().take(3).joinToString(" · ").take(400), JSONObject().put("log", text.takeLast(20000)))
            }
        }
        timed("System", "Threads using the CPU") {
            val logs = context.filesDir.listFiles { f -> f.name.startsWith("threads-") }?.toList() ?: emptyList()
            if (logs.isEmpty()) Triple(Status.SKIP, "nothing sampled yet (a line is written each minute something runs)", null)
            else {
                val all = JSONObject()
                logs.forEach { all.put(it.name.removeSuffix(".log"), it.readText().takeLast(6000)) }
                val newest = logs.maxBy { it.lastModified() }.readLines().lastOrNull() ?: ""
                Triple(Status.INFO, "latest (${logs.maxBy { it.lastModified() }.name}): ${newest.take(300)}", all)
            }
        }

        // ---- The last boot's log ----
        timed("Boot", "Last boot") {
            val f = VmService.bootLog(context)
            if (!f.isFile) Triple(Status.SKIP, "no Mac has been started since this version was installed", null)
            else {
                val text = f.readText()
                val lines = text.lines()
                val crash = lines.firstOrNull { it.startsWith("[crash] signal") || it.startsWith("hengevm: signal") }
                val panic = lines.firstOrNull { it.contains("panic(", ignoreCase = true) || it.contains("Kernel panic", ignoreCase = true) }
                Triple(if (crash != null || panic != null) Status.FAIL else Status.INFO,
                    crash ?: panic ?: "${lines.size} lines · last: ${lines.lastOrNull { it.isNotBlank() }?.take(200) ?: ""}",
                    JSONObject().put("log_tail", text.takeLast(8000)).put("bytes", text.length)
                        .put("stats", bootStats ?: JSONObject.NULL))
            }
        }

        // ---- Installer prerequisites ----
        timed("Installer", "Restore images (IPSW)") {
            val ipsws = settings.ipswDir.listFiles()?.filter { it.name.endsWith(".ipsw") } ?: emptyList()
            if (ipsws.isEmpty()) Triple(Status.SKIP, "no IPSW downloaded or imported yet", null)
            else {
                val bad = ipsws.mapNotNull { f -> Downloader.validateIpsw(f)?.let { "${f.name}: $it" } }
                Triple(if (bad.isEmpty()) Status.PASS else Status.FAIL,
                    if (bad.isEmpty()) "${ipsws.size} valid: ${ipsws.joinToString { it.name }}" else bad.joinToString("; "), null)
            }
        }
        timed("Installer", "Apple hosts in DNS") {
            val rs = com.mitahoe.vm.data.AppleNet.HOSTS.map { com.mitahoe.vm.data.AppleNet.resolve(it, fresh = true) }
            val blocked = rs.filter { it.blocked }
            val dead = blocked.filter { it.doh.isEmpty() }
            val st = when { blocked.isEmpty() -> Status.PASS; dead.isEmpty() -> Status.INFO; else -> Status.FAIL }
            val head = when {
                blocked.isEmpty() -> "all Apple hosts resolve normally"
                dead.isEmpty() -> "the network's DNS blocks ${blocked.joinToString { it.host }} (answers 0.0.0.0, e.g. Private DNS or an " +
                    "ad blocker); MiTahoe reaches them through DNS over HTTPS, with Apple's TLS certificate still checked"
                else -> "the network's DNS blocks ${dead.joinToString { it.host }} and DNS over HTTPS failed too"
            }
            Triple(st, head, JSONObject().put("hosts", org.json.JSONArray(rs.map { it.describe() })))
        }
        timed("Installer", "Apple's catalog") {
            val list = com.mitahoe.vm.data.Catalog.fetchApple()
            val via = com.mitahoe.vm.data.AppleNet.resolve("mesu.apple.com").let { if (it.blocked) " (through DNS over HTTPS)" else "" }
            val tahoe = com.mitahoe.vm.data.Catalog.builtin.first { it.version.startsWith("26") }
            Triple(if (list.isNotEmpty()) Status.PASS else Status.FAIL,
                if (list.isNotEmpty()) "mesu.apple.com$via lists ${list.joinToString { "${it.name} ${it.version} (${it.build})" }}; " +
                    "macOS Tahoe ${tahoe.version} (${tahoe.build}) is offered from Apple's CDN (updates.cdn-apple.com)"
                else "mesu.apple.com$via answered with no Mac restore image",
                null)
        }
        timed("Installer", "Free space for an install") {
            val st = StatFs(context.filesDir.path)
            val gb = st.availableBytes / (1L shl 30)
            Triple(if (gb >= 40) Status.PASS else Status.FAIL, "$gb GB free in app storage (an install needs about 40 GB: IPSW, restore and disk)", null)
        }

        // ---- Input ----
        timed("Input", "Input devices") {
            val im = context.getSystemService(Context.INPUT_SERVICE) as InputManager
            val devs = ArrayList<InputDevice>()
            for (id in im.inputDeviceIds) {
                val d: InputDevice = im.getInputDevice(id) ?: continue
                if (!d.isVirtual) devs.add(d)
            }
            val touch = devs.any { d: InputDevice -> (d.sources and InputDevice.SOURCE_TOUCHSCREEN) == InputDevice.SOURCE_TOUCHSCREEN }
            val kb = devs.any { d: InputDevice -> d.keyboardType == InputDevice.KEYBOARD_TYPE_ALPHABETIC }
            val mouse = devs.any { d: InputDevice -> (d.sources and InputDevice.SOURCE_MOUSE) == InputDevice.SOURCE_MOUSE }
            Triple(if (touch) Status.PASS else Status.FAIL,
                "touchscreen ${if (touch) "yes" else "no"} · keyboard ${if (kb) "yes" else "no"} · mouse/trackpad ${if (mouse) "yes" else "no"} " +
                    "(delivery to macOS is checked while a Mac runs: Performance Monitor counts input events)", null)
        }

        // ---- Audio ----
        timed("Audio", "Speaker (AAudio, 0.5 s tone)") {
            val r = HostLimits.parse(NativeBridge.audioProbe(false, 500))
            Triple(if (r.optBoolean("ok")) Status.PASS else Status.FAIL, "rate ${r.optInt("rate")} Hz, ${r.optLong("frames")} frames played ${r.optString("error")}", r)
        }
        timed("Audio", "Microphone (AAudio, 0.5 s)") {
            if (context.checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
                return@timed Triple(Status.SKIP, "microphone permission not granted (turn the microphone on for a machine to grant it)", null)
            val r = HostLimits.parse(NativeBridge.audioProbe(true, 500))
            Triple(if (r.optBoolean("ok")) Status.PASS else Status.FAIL, "rate ${r.optInt("rate")} Hz, ${r.optLong("frames")} frames, peak ${r.optDouble("peak")} ${r.optString("error")}", r)
        }

        // ---- Network ----
        val stats = HostLimits.parse(NativeBridge.vmStats())
        timed("Network", "Virtual NAT built in") {
            val built = stats.optJSONObject("net")?.optBoolean("built") == true
            Triple(if (built) Status.PASS else Status.FAIL, if (built) "libslirp is in this build" else "this build has no libslirp: the Mac has no network", null)
        }
        timed("Network", "Tablet online") {
            val cm = context.getSystemService(Context.CONNECTIVITY_SERVICE) as ConnectivityManager
            val caps = cm.getNetworkCapabilities(cm.activeNetwork)
            val ok = caps?.hasCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET) == true
            Triple(if (ok) Status.PASS else Status.SKIP, if (ok) "active network has internet" else "no internet on the tablet now", null)
        }
        timed("Network", "Guest DNS path (Android's resolver)") {
            val r = HostLimits.parse(NativeBridge.dnsSelftest())
            Triple(if (r.optBoolean("ok")) Status.PASS else Status.FAIL,
                if (r.optBoolean("ok")) "apple.com: ${r.optInt("answers")} answers in ${r.optLong("ms")} ms" else r.optString("error"), r)
        }
        timed("Network", "Host resolver") {
            val a = InetAddress.getAllByName("apple.com")
            Triple(if (a.isNotEmpty()) Status.PASS else Status.FAIL, a.joinToString { it.hostAddress ?: "?" }, null)
        }

        // ---- Storage ----
        val storageDirs = listOf("App storage" to context.filesDir) +
            (context.getExternalFilesDirs(null).filterNotNull().drop(1).map { "External: ${it.path}" to it })
        for ((label, dir) in storageDirs) {
            timed("Storage", label) {
                val scratch = File(dir, "diag-scratch").apply { mkdirs() }
                val r = HostLimits.parse(NativeBridge.storageSelftest(scratch.path))
                scratch.deleteRecursively()
                val seq = r.optJSONObject("sequential")
                Triple(if (r.optBoolean("ok")) Status.PASS else Status.FAIL,
                    "write ${seq?.optInt("write_mb_s")} MB/s, read ${seq?.optInt("read_mb_s")} MB/s · sparse ${r.optJSONObject("sparse")?.optBoolean("ok")} · " +
                        "copy-on-write ${r.optJSONObject("copy_on_write")?.optBoolean("ok")} ${r.optJSONObject("copy_on_write")?.optString("error") ?: ""}", r)
            }
        }
        onStep("")
        return out
    }

    /** The report to send: every result, the host, Vulkan, engine statistics and the engine log's tail. */
    fun report(results: List<Result>): JSONObject {
        val arr = JSONArray()
        results.forEach { r ->
            arr.put(JSONObject().put("area", r.area).put("name", r.name).put("status", r.status.name)
                .put("detail", r.detail).put("seconds", r.seconds).put("data", r.data ?: JSONObject.NULL))
        }
        val count = Status.values().associateWith { s -> results.count { it.status == s } }
        return JSONObject()
            .put("app", JSONObject().put("version", appVersion()).put("android", Build.VERSION.RELEASE).put("sdk", Build.VERSION.SDK_INT)
                .put("device", "${Build.MANUFACTURER} ${Build.MODEL} (${Build.DEVICE})"))
            .put("created", java.text.SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ssZ", java.util.Locale.US).format(java.util.Date()))
            .put("summary", JSONObject().apply { count.forEach { (k, v) -> put(k.name.lowercase(), v) } })
            .put("results", arr)
            .put("stats", HostLimits.parse(NativeBridge.vmStats()))
            .put("memory", com.mitahoe.vm.service.ProcessHealth.memory(context))
            .put("process_exits", com.mitahoe.vm.service.ProcessHealth.exitsJson(context))
            .put("boot_stats", runCatching { JSONObject(VmService.bootStatsFile(context).readText()) }.getOrDefault(JSONObject()))
            // The whole story without ADB: the last install's and boot's logs (their ends, as they can be long).
            .put("logs", JSONObject()
                .put("install_last", tailOf(com.mitahoe.vm.service.InstallService.lastLog(context), 400_000))
                .put("install_prev", tailOf(File(context.filesDir, "install-prev.log"), 100_000))
                .put("boot_last", tailOf(VmService.bootLog(context), 400_000))
                .put("boot_prev", tailOf(File(context.filesDir, "boot-prev.log"), 100_000))
                .put("pvg_vulkan", tailOf(File(VmService.gpuLogDir(context), "pvg-vulkan-fail.log"), 200_000))
                .put("pvg_vulkan_prev", tailOf(File(VmService.gpuLogDir(context), "pvg-vulkan-fail.prev.log"), 50_000))
                .put("java_crashes", tailOf(com.mitahoe.vm.service.HealthLog.javaCrashFile(context), 50_000))
                .put("threads_main", tailOf(File(context.filesDir, "threads-main.log"), 20_000))
                .put("threads_installer", tailOf(File(context.filesDir, "threads-installer.log"), 20_000)))
            .put("log", NativeBridge.logTail(200000))
    }

    private fun tailOf(f: File, max: Int): String = runCatching {
        if (!f.isFile) "" else java.io.RandomAccessFile(f, "r").use { r ->
            val start = maxOf(0L, r.length() - max)
            r.seek(start)
            val b = ByteArray((r.length() - start).toInt())
            r.readFully(b)
            String(b, Charsets.UTF_8)
        }
    }.getOrDefault("")

    private fun appVersion(): String = try {
        context.packageManager.getPackageInfo(context.packageName, 0).versionName ?: "?"
    } catch (_: Exception) { "?" }

    companion object {
        /** Writes the report to the app's reports folder and returns the file. */
        fun save(context: Context, report: JSONObject): File {
            val f = File(AppSettings(context).reportsDir, "mitahoe-diagnostics-${System.currentTimeMillis()}.json")
            f.writeText(report.toString(2))
            return f
        }
    }
}
