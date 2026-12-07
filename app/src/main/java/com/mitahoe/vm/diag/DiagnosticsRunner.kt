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
                    Triple(if (ok12) Status.PASS else Status.FAIL,
                        "${dev.optString("name")} · Vulkan $api · ${dev.optString("driver_name")} ${dev.optString("driver_info")}" +
                            if (!ok12) " — the guest GPU engine needs Vulkan 1.2" else "", p)
                }
            }
        }

        // ---- Metal -> SPIR-V -> this GPU ----
        // The validator and a writable temporary folder, as the engine has them when a Mac runs.
        NativeBridge.setGpuEnv(null, settings.llvmDis.takeIf { it.isFile }?.path, settings.spirvVal.takeIf { it.isFile }?.path, settings.gpuTmp.path)
        for ((label, icd) in drivers) {
            timed("Metal / GPU rendering", label) {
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

        // ---- The last install's engine log (written by InstallService's process) ----
        timed("Installer", "Last install") {
            val f = com.mitahoe.vm.service.InstallService.lastLog(context)
            if (!f.isFile) Triple(Status.SKIP, "no install has run yet", null)
            else {
                val text = f.readText()
                val tail = text.takeLast(6000)
                val lines = text.lines()
                val crash = lines.firstOrNull { it.startsWith("[crash] signal") || it.startsWith("hengevm: signal") }
                val exit = lines.lastOrNull { it.startsWith("[exit]") || it.startsWith("[error]") }
                val st = if (crash != null) Status.FAIL else Status.INFO
                Triple(st, crash?.let { "the installer's process died: $it" } ?: exit ?: "(still running, or the process ended without an exit line)", JSONObject().put("log_tail", tail).put("bytes", text.length)
                    .put("modified", java.text.SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ssZ", java.util.Locale.US).format(java.util.Date(f.lastModified()))))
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
        timed("Installer", "Apple's servers reachable") {
            val c = URL("https://mesu.apple.com/assets/macos/com_apple_macOSIPSW/com_apple_macOSIPSW.xml").openConnection() as HttpURLConnection
            c.requestMethod = "HEAD"; c.connectTimeout = 8000; c.readTimeout = 8000
            val code = try { c.responseCode } finally { c.disconnect() }
            Triple(if (code in 200..399) Status.PASS else Status.FAIL, "mesu.apple.com: HTTP $code", null)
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
            .put("log", NativeBridge.logTail(200000))
    }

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
