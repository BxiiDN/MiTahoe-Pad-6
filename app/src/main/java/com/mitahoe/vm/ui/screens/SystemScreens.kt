@file:OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class, androidx.compose.foundation.layout.ExperimentalLayoutApi::class)

package com.mitahoe.vm.ui.screens

import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Button
import androidx.compose.material3.FilterChip
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
import androidx.compose.foundation.layout.width
import androidx.compose.material3.Slider
import androidx.compose.material3.Switch
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.collectAsState
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.repeatOnLifecycle
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.Catalog
import com.mitahoe.vm.data.HostLimits
import com.mitahoe.vm.data.MacOSRelease
import com.mitahoe.vm.data.VmRepository
import com.mitahoe.vm.engine.NativeBridge
import com.mitahoe.vm.service.Downloader
import com.mitahoe.vm.service.VmService
import com.mitahoe.vm.ui.Bad
import com.mitahoe.vm.ui.Good
import com.mitahoe.vm.ui.KeyValue
import com.mitahoe.vm.ui.Mono
import com.mitahoe.vm.ui.Muted
import com.mitahoe.vm.ui.SectionCard
import com.mitahoe.vm.ui.Snow
import com.mitahoe.vm.ui.Warn
import com.mitahoe.vm.ui.bytesText
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

// ---- Download macOS --------------------------------------------------------------

@Composable
fun DownloadScreen() {
    val context = LocalContext.current
    val settings = remember { AppSettings(context) }
    val status by VmService.status.collectAsState()
    val scope = rememberCoroutineScope()
    var live by remember { mutableStateOf<List<MacOSRelease>?>(null) }
    var liveError by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(Unit) {
        try { live = withContext(Dispatchers.IO) { Catalog.fetchApple() } } catch (e: Exception) { liveError = e.message }
    }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Download macOS", "Straight from Apple's servers (updates.cdn-apple.com); MiTahoe hosts no Apple files")
        val all = (live ?: emptyList()) + Catalog.builtin.filter { b -> live?.none { it.build == b.build } != false }
        when {
            live == null && liveError == null -> Text("Asking Apple's catalog for the current Tahoe build…", color = Muted)
            liveError != null -> Text("Apple's catalog could not be read ($liveError); the builds below are Apple CDN links kept in the app.", color = Warn)
        }
        all.forEach { r ->
            val file = VmService.ipswFile(settings, r)
            val part = File(file.path + ".part")
            val mine = status.downloadBuild == r.build
            SectionCard("${r.name} ${r.version} (${r.build})") {
                KeyValue("Size", if (r.bytes > 0) bytesText(r.bytes) else "unknown")
                KeyValue("Source", if (r.source == "apple-catalog") "Apple catalog (mesu.apple.com), signed now" else "Apple CDN link")
                KeyValue("Integrity", if (r.sha1 != null) "SHA-1 from Apple + restore-image check" else "Restore-image check (BuildManifest, virtual Mac support)")
                if (r.note.isNotEmpty()) Text(r.note, color = Muted, fontSize = 13.sp)
                if (mine && status.download.phase != "idle") {
                    val d = status.download
                    val total = if (d.total > 0) d.total else r.bytes
                    LinearProgressIndicator(progress = { if (total > 0) d.received.toFloat() / total else 0f }, modifier = Modifier.fillMaxWidth())
                    Text("${d.phase} · ${bytesText(d.received)} of ${bytesText(total)} · ${bytesText(d.bytesPerSecond)}/s ${d.message}", color = Muted, fontSize = 13.sp)
                }
                Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    when {
                        file.isFile -> Text("Downloaded and verified: ${file.name}", color = Good)
                        mine && status.task == "download" -> OutlinedButton(onClick = { VmService.pauseDownload() }) { Text("Pause") }
                        part.isFile -> Button(onClick = { VmService.startDownload(context, r) }) { Text("Resume (${bytesText(part.length())} done)") }
                        else -> Button(onClick = { VmService.startDownload(context, r) }) { Text("Download") }
                    }
                    if (file.isFile) TextButton(onClick = { scope.launch(Dispatchers.IO) { Downloader.verify(file, r.sha1) } }) { Text("Verify again") }
                    if (part.isFile && !(mine && status.task == "download")) TextButton(onClick = { part.delete() }) { Text("Discard partial", color = Bad) }
                }
            }
        }
        Text("Installing starts from My Virtual Machines › Install macOS. Free space needed: the image plus about 20 GB.", color = Muted, fontSize = 13.sp)
    }
}

// ---- Storage Manager ----------------------------------------------------------

@Composable
fun StorageScreen() {
    val context = LocalContext.current
    val repo = remember { VmRepository(context) }
    val settings = remember { AppSettings(context) }
    var vms by remember { mutableStateOf(repo.all()) }
    var message by remember { mutableStateOf<String?>(null) }
    var progress by remember { mutableStateOf(0f) }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Storage Manager", "Every partition of macOS (GPT, APFS container and volumes) lives inside the disk image; Android's partitions are never touched")
        SectionCard("Volumes this app can use") {
            repo.storageRoots().forEach { r ->
                KeyValue(if (r == context.filesDir) "Internal" else r.path, "${bytesText(r.usableSpace)} free of ${bytesText(r.totalSpace)}")
            }
            KeyValue("Restore images", bytesText(settings.ipswDir.listFiles()?.sumOf { it.length() } ?: 0L))
        }
        vms.forEach { vm ->
            var grow by remember(vm.id) { mutableIntStateOf(vm.diskGb) }
            var exact by remember(vm.id) { mutableStateOf("") }
            var second by remember(vm.id) { mutableStateOf("64") }
            SectionCard(vm.name) {
                val chain = repo.chain(vm)
                KeyValue("Disk (virtual size)", "${vm.diskGb} GB, ${if (chain.first().endsWith(".qcow2")) "QCOW2" else "raw, sparse"}" +
                    if (chain.size > 1) " + ${chain.size - 1} copy-on-write layer(s) (snapshots)" else "")
                KeyValue("Space used on device", bytesText(repo.allocatedBytes(vm)))
                if (vm.secondDiskGb > 0) KeyValue("Second disk", "${vm.secondDiskGb} GB")
                KeyValue("Folder", repo.folder(vm).path)
                Text("Grow disk to $grow GB (macOS then extends its APFS container in Disk Utility)", color = Muted, fontSize = 13.sp)
                Slider(value = grow.toFloat(), onValueChange = { grow = it.toInt() }, valueRange = vm.diskGb.toFloat()..maxOf(vm.diskGb + 1f, 512f))
                OutlinedTextField(exact, { v -> exact = v.filter(Char::isDigit).take(4); exact.toIntOrNull()?.let { grow = it.coerceIn(vm.diskGb, 2048) } },
                    label = { Text("Exact size in GB (up to 2048)") }, singleLine = true)
                FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                    Button(enabled = grow > vm.diskGb, onClick = { message = repo.resizeDisk(vm, grow) ?: "Disk is now $grow GB"; vms = repo.all() }) { Text("Resize") }
                    if (vm.secondDiskGb == 0) {
                        OutlinedTextField(second, { v -> second = v.filter(Char::isDigit).take(4) }, label = { Text("Second disk GB") }, singleLine = true, modifier = Modifier.width(140.dp))
                        val gb = (second.toIntOrNull() ?: 0).coerceIn(1, 2048)
                        OutlinedButton(onClick = { message = repo.addSecondDisk(vm, gb) ?: "Added a $gb GB second disk"; vms = repo.all() }) { Text("Add second disk ($gb GB)") }
                    }
                    OutlinedButton(onClick = {
                        Thread {
                            val dest = repo.backup(vm, context.getExternalFilesDir(null) ?: context.filesDir) { d, t -> if (t > 0) progress = d.toFloat() / t }
                            message = "Backup in ${dest.path}"
                        }.start()
                    }) { Text("Backup") }
                }
            }
        }
        if (progress in 0.001f..0.999f) LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth())
        val backups = File(context.getExternalFilesDir(null) ?: context.filesDir, "backups").listFiles()?.filter { it.isDirectory } ?: emptyList()
        if (backups.isNotEmpty()) SectionCard("Backups and snapshots") {
            backups.forEach { b ->
                Row(verticalAlignment = Alignment.CenterVertically) {
                    Text(b.name, modifier = Modifier.weight(1f))
                    TextButton(onClick = { Thread { message = repo.importFolder(b) { d, t -> if (t > 0) progress = d.toFloat() / t }.fold({ "Restored as ${it.name}" }, { it.message }); vms = repo.all() }.start() }) { Text("Restore") }
                    TextButton(onClick = { b.deleteRecursively(); message = "Deleted ${b.name}" }) { Text("Delete", color = Bad) }
                }
            }
        }
        message?.let { Text(it, color = Snow) }
    }
}

// ---- GPU Manager -------------------------------------------------------------------

@Composable
fun GpuScreen() {
    val context = LocalContext.current
    val settings = remember { AppSettings(context) }
    val scope = rememberCoroutineScope()
    var drivers by remember { mutableStateOf(settings.drivers()) }
    var selected by remember { mutableStateOf(settings.defaultDriver) }
    var probe by remember { mutableStateOf<JSONObject?>(null) }
    var bench by remember { mutableStateOf<JSONObject?>(null) }
    var stats by remember { mutableStateOf(JSONObject()) }
    var message by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(selected) {
        probe = withContext(Dispatchers.IO) { HostLimits.parse(NativeBridge.vulkanProbe(settings.driverPath(selected))) }
    }
    val lifecycle = androidx.compose.ui.platform.LocalLifecycleOwner.current.lifecycle
    // Only while this screen is visible: a loop left running in the background is what Android counts against an
    // app it then ends for "excessive CPU".
    LaunchedEffect(lifecycle) {
        lifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) {
            while (true) { stats = HostLimits.parse(NativeBridge.vmStats()); delay(1000) }
        }
    }
    val pick = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        try {
            val name = "turnip-${System.currentTimeMillis() / 1000}"
            val dir = File(settings.driversDir, name).apply { mkdirs() }
            val out = File(dir, "libvulkan_freedreno.so")
            context.contentResolver.openInputStream(uri)!!.use { i -> out.outputStream().use { i.copyTo(it) } }
            // A driver zip (Mesa release for Android): take the .so out of it.
            if (out.readBytes().let { it.size > 4 && it[0] == 'P'.code.toByte() && it[1] == 'K'.code.toByte() }) {
                java.util.zip.ZipFile(out).use { z ->
                    val e = z.entries().toList().firstOrNull { it.name.endsWith(".so") } ?: throw IllegalArgumentException("No .so in the zip")
                    val so = File(dir, File(e.name).name + ".tmp")
                    z.getInputStream(e).use { i -> so.outputStream().use { i.copyTo(it) } }
                    out.delete(); so.renameTo(File(dir, File(e.name).name))
                }
            }
            drivers = settings.drivers(); selected = name
            message = "Imported as $name"
        } catch (e: Exception) { message = e.message }
    }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("GPU Manager", "macOS Metal → Apple paravirtual GPU → Metal-to-Vulkan → Vulkan → Adreno 650")
        SectionCard("Hardware acceleration in the guest (measured)") {
            val g = stats.optJSONObject("gpu") ?: JSONObject()
            val translated = g.optLong("metal_translated")
            val frames = g.optLong("gpu_frames")
            val verdict = when {
                !g.optBoolean("backend_built") -> "This build has no Vulkan GPU engine." to Bad
                !g.optBoolean("attached") -> "No machine is running." to Muted
                g.optLong("device_lost") > 0 -> "The Vulkan device was lost ${g.optLong("device_lost")} time(s); see the log." to Bad
                translated > 0 -> "Metal work from macOS is running on the GPU: $translated draws and dispatches executed." to Good
                else -> "The virtual GPU is attached; macOS has not sent Metal work that ran yet." to Warn
            }
            Text(verdict.first, color = verdict.second, fontSize = 14.sp)
            Text("Counted by the Vulkan engine itself (queue submits, draws, dispatches) and by the scanouts it produced. A working host Vulkan driver alone proves nothing about the guest.", color = Muted, fontSize = 12.sp)
            KeyValue("Draws executed", g.optLong("draws").toString(), if (g.optLong("draws") > 0) Good else Snow)
            KeyValue("Compute dispatches executed", g.optLong("dispatches").toString())
            KeyValue("Vulkan queue submits", g.optLong("submits").toString())
            KeyValue("Shaders translated (AIR → SPIR-V) and built", g.optLong("shaders_compiled").toString())
            KeyValue("GPU completions observed", g.optLong("gpu_stamps").toString())
            KeyValue("Frames scanned out to this screen", frames.toString(), if (frames > 0) Good else Snow)
            KeyValue("Interrupts to the guest driver", g.optLong("irqs").toString())
            if (g.optLong("scanout_failures") > 0) KeyValue("Scanout failures", g.optLong("scanout_failures").toString(), Bad)
        }
        SectionCard("Vulkan driver") {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                if (settings.bundledTurnip.isFile) FilterChip(selected = selected == "turnip", onClick = { selected = "turnip" }, label = { Text("Mesa Turnip (bundled)") })
                FilterChip(selected = selected == "system", onClick = { selected = "system" }, label = { Text("Qualcomm (system)") })
                drivers.keys.forEach { d -> FilterChip(selected = selected == d, onClick = { selected = d }, label = { Text(d) }) }
            }
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = { pick.launch(arrayOf("*/*")) }) { Text("Import Mesa Turnip (.so or .zip)") }
                if (selected != "system") TextButton(onClick = { File(settings.driversDir, selected).deleteRecursively(); drivers = settings.drivers(); selected = "system" }) { Text("Remove", color = Bad) }
            }
            Text("Each machine picks its driver in its settings. Turnip uses /dev/kgsl-3d0 directly, the same device Qualcomm's driver uses.", color = Muted, fontSize = 12.sp)
        }
        val p = probe
        if (p != null) SectionCard("What the driver reports") {
            if (!p.optBoolean("ok")) Text(p.optString("error"), color = Bad)
            val devs = p.optJSONArray("devices") ?: JSONArray()
            for (i in 0 until devs.length()) {
                val d = devs.getJSONObject(i)
                KeyValue("Device", d.optString("name"))
                KeyValue("Driver", "${d.optString("driver_name")} ${d.optString("driver_info")}")
                val api = d.optString("api")
                val ok12 = api.split(".").let { (it.getOrNull(0)?.toIntOrNull() ?: 0) * 100 + (it.getOrNull(1)?.toIntOrNull() ?: 0) >= 102 }
                KeyValue("Vulkan API", if (ok12) api else "$api — below 1.2: the guest GPU path declines this driver", if (ok12) Good else Bad)
                val f = d.optJSONObject("features") ?: JSONObject()
                val e = d.optJSONObject("extensions") ?: JSONObject()
                KeyValue("Zero-copy import of guest RAM", if (e.optBoolean("VK_EXT_external_memory_host")) "VK_EXT_external_memory_host: yes" else "no (frames are copied)")
                KeyValue("Float16 / Int8 in shaders", "${f.optInt("shaderFloat16") == 1} / ${f.optInt("shaderInt8") == 1}")
                KeyValue("Descriptor indexing, BDA", "${f.optInt("descriptorIndexing") == 1}, ${f.optInt("bufferDeviceAddress") == 1}")
                KeyValue("BC textures (macOS uses them)", if (f.optInt("textureCompressionBC") == 1) "yes" else "no: must be decoded", if (f.optInt("textureCompressionBC") == 1) Good else Warn)
            }
            Button(onClick = { scope.launch { bench = withContext(Dispatchers.IO) { HostLimits.parse(NativeBridge.vulkanBench(settings.driverPath(selected))) } } }) { Text("Run GPU workload (64 MB fill + copy, GPU timestamps)") }
            bench?.let { b ->
                if (b.optBoolean("ok")) Text("Fill %.2f GB/s · copy %.2f GB/s (%.2f ms, %.2f ms) on %s".format(b.optDouble("fill_gbps"), b.optDouble("copy_gbps"), b.optDouble("fill_ms"), b.optDouble("copy_ms"), b.optString("device")), color = Good)
                else Text(b.optString("error", "failed"), color = Bad)
            }
        }
        message?.let { Text(it) }
    }
}

// ---- Performance Monitor ---------------------------------------------------------

private fun readProcStat(): Pair<Long, Long> {
    val self = File("/proc/self/stat").readText().substringAfterLast(')').trim().split(' ')
    val proc = (self.getOrNull(11)?.toLongOrNull() ?: 0) + (self.getOrNull(12)?.toLongOrNull() ?: 0)
    return proc to System.nanoTime()
}

@Composable
fun PerformanceScreen() {
    val context = LocalContext.current
    var cpu by remember { mutableStateOf(0.0) }
    var fps by remember { mutableStateOf(0.0) }
    var stats by remember { mutableStateOf(JSONObject()) }
    var host by remember { mutableStateOf(JSONObject()) }
    var mips by remember { mutableStateOf(0.0) }
    val perfLifecycle = androidx.compose.ui.platform.LocalLifecycleOwner.current.lifecycle
    LaunchedEffect(perfLifecycle) { perfLifecycle.repeatOnLifecycle(androidx.lifecycle.Lifecycle.State.STARTED) {
        var last = readProcStat()
        var lastFrames = NativeBridge.framesPresented()
        var lastBlocks = 0L
        val cores = Runtime.getRuntime().availableProcessors()
        while (true) {
            delay(1000)
            val now = readProcStat()
            val ticks = now.first - last.first
            val secs = (now.second - last.second) / 1e9
            cpu = 100.0 * ticks / 100.0 / secs / cores
            last = now
            val frames = NativeBridge.framesPresented()
            fps = (frames - lastFrames) / secs
            lastFrames = frames
            stats = HostLimits.parse(NativeBridge.vmStats())
            val blocks = stats.optLong("blocks")
            mips = (blocks - lastBlocks).coerceAtLeast(0) / secs
            lastBlocks = blocks
            host = withContext(Dispatchers.IO) { HostLimits.parse(NativeBridge.hostProbe()) }
        }
    } }
    val rt = Runtime.getRuntime()
    val am = context.getSystemService(android.app.ActivityManager::class.java)
    val mi = android.app.ActivityManager.MemoryInfo().also { am.getMemoryInfo(it) }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Performance Monitor", "Measured live on this device")
        SectionCard("Now") {
            KeyValue("FPS (frames shown)", "%.1f".format(fps))
            KeyValue("CPU (MiTahoe, all cores)", "%.1f %%".format(cpu))
            KeyValue("Guest CPUs running", stats.optInt("cpus_on").toString())
            KeyValue("Translated blocks / s", "%.0f".format(mips))
            val g = stats.optJSONObject("gpu") ?: JSONObject()
            KeyValue("GPU (guest Metal on Adreno)", if (g.optLong("metal_translated") > 0) "${g.optLong("metal_translated")} command buffers" else "not accelerated yet")
            KeyValue("RAM available to Android", "${mi.availMem shr 20} MB of ${mi.totalMem shr 20} MB${if (mi.lowMemory) " (LOW)" else ""}")
            KeyValue("App heap", "${(rt.totalMemory() - rt.freeMemory()) shr 20} MB")
        }
        SectionCard("Temperature") {
            val t = host.optJSONArray("thermal") ?: JSONArray()
            if (t.length() == 0) Text("This device does not let apps read its thermal zones.", color = Muted)
            for (i in 0 until t.length()) {
                val z = t.getJSONObject(i)
                val c = z.optLong("milli_c") / 1000.0
                if (c > 0 && c < 150) KeyValue(z.optString("zone"), "%.1f °C".format(c), if (c > 70) Bad else if (c > 55) Warn else Snow)
            }
        }
        SectionCard("Instructions emulated for Snapdragon 870") {
            val h = stats.optJSONObject("hostemu") ?: JSONObject()
            h.keys().forEach { k -> KeyValue(k, h.optLong(k).toString()) }
        }
    }
}

// ---- Settings ------------------------------------------------------------------------

@Composable
fun SettingsScreen() {
    val context = LocalContext.current
    val s = remember { AppSettings(context) }
    var jit by remember { mutableIntStateOf(s.jitCacheMb) }
    var screenOn by remember { mutableStateOf(s.keepScreenOn) }
    var log by remember { mutableStateOf(s.logToFile) }
    var hud by remember { mutableStateOf(s.showHud) }
    var bgPause by remember { mutableStateOf(s.pauseInBackground) }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Settings")
        SectionCard("Engine") {
            Text("JIT code cache: $jit MB (bigger: fewer retranslations; costs RAM)")
            Slider(jit.toFloat(), { jit = (it.toInt() / 64) * 64; s.jitCacheMb = jit }, valueRange = 128f..1024f)
        }
        SectionCard("Memory and background") {
            var backing by remember { mutableStateOf(s.ramBacking) }
            val ctx = androidx.compose.ui.platform.LocalContext.current
            Text("Guest RAM", fontWeight = androidx.compose.ui.text.font.FontWeight.SemiBold)
            Text("Android ends a process that holds more memory than it can spare. Guest RAM kept in a file in app storage " +
                "can be written out by the system instead. Auto uses the file when the guest's RAM does not fit in what is free.", color = Muted)
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf("auto" to "Auto", "file" to "Always a file", "memory" to "Always memory").forEach { (k, label) ->
                    FilterChip(selected = backing == k, onClick = { backing = k; s.ramBacking = k }, label = { Text(label) })
                }
            }
            var adaptive by remember { mutableStateOf(s.adaptiveRam) }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Switch(adaptive, { adaptive = it; s.adaptiveRam = it })
                Text("  Adaptive guest RAM: 2–4 GB, by what is free when the Mac starts (more RAM: a faster macOS)")
            }
            val unrestricted = remember { mutableStateOf(com.mitahoe.vm.service.ProcessHealth.batteryUnrestricted(ctx)) }
            Text(if (unrestricted.value) "Battery: unrestricted. Android will not stop MiTahoe for battery reasons."
                else "Battery: optimised. HyperOS may stop a long install or a running Mac in the background.", color = Muted)
            if (!unrestricted.value) OutlinedButton(onClick = {
                runCatching {
                    ctx.startActivity(android.content.Intent(android.provider.Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS,
                        android.net.Uri.parse("package:${ctx.packageName}")))
                }.onFailure {
                    ctx.startActivity(android.content.Intent(android.provider.Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                        android.net.Uri.parse("package:${ctx.packageName}")))
                }
            }) { Text("Allow running in the background") }
        }
        SectionCard("Display and input") {
            Row(verticalAlignment = Alignment.CenterVertically) { Switch(screenOn, { screenOn = it; s.keepScreenOn = it }); Text("  Keep the screen on while a Mac runs") }
            Row(verticalAlignment = Alignment.CenterVertically) { Switch(hud, { hud = it; s.showHud = it }); Text("  Show FPS / CPU / GPU overlay") }
            Row(verticalAlignment = Alignment.CenterVertically) { Switch(bgPause, { bgPause = it; s.pauseInBackground = it }); Text("  Pause the Mac when its screen is hidden (saves power; GPU state kept in memory)") }
        }
        SectionCard("Logs") {
            Row(verticalAlignment = Alignment.CenterVertically) { Switch(log, { log = it; s.logToFile = it }); Text("  Keep the engine log in ${s.logFile.path}") }
        }
        SectionCard("Free and open") {
            Text("No ads, accounts, subscriptions or premium features. GPL-2.0-or-later.", color = Muted)
        }
    }
}

// ---- Diagnostics ----------------------------------------------------------------------

@Composable
fun DiagnosticsScreen() {
    val context = LocalContext.current
    val s = remember { AppSettings(context) }
    val scope = rememberCoroutineScope()
    var host by remember { mutableStateOf<JSONObject?>(null) }
    var tests by remember { mutableStateOf<JSONArray?>(null) }
    var running by remember { mutableStateOf<String?>(null) }
    var log by remember { mutableStateOf("") }
    var saved by remember { mutableStateOf<String?>(null) }
    LaunchedEffect(Unit) { host = withContext(Dispatchers.IO) { HostLimits.parse(NativeBridge.hostProbe()) } }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Diagnostics", "Tests that run on this tablet. Nothing here is assumed from the model name")
        host?.let { h ->
            SectionCard("Host") {
                KeyValue("Device", "${h.optString("model")} (${h.optString("device")}), SoC ${h.optString("soc")}")
                KeyValue("Android / kernel", "${h.optString("android_release")} (SDK ${h.optString("android_sdk")}) / ${h.optString("kernel")}")
                KeyValue("Cores (CPU part)", h.optJSONArray("cores")?.let { a -> (0 until a.length()).joinToString(" ") { a.getString(it) } } ?: "")
                KeyValue("Page size", h.optInt("page_size").toString())
                KeyValue("Counter", "${h.optLong("cntfrq_hz")} Hz host → 24 MHz guest")
                KeyValue("I/D cache coherence", "IDC=${h.optInt("ctr_el0_idc")} DIC=${h.optInt("ctr_el0_dic")}${if (h.optInt("ctr_el0_idc") == 0) " (JIT cleans D-cache)" else ""}")
                val k = h.optJSONObject("kvm") ?: JSONObject()
                KeyValue("KVM", if (k.optBoolean("usable")) "usable (API ${k.optInt("api_version")})" else if (k.optBoolean("exists")) "present, not usable: ${k.optString("error")}" else "absent: the JIT runs the Mac", if (k.optBoolean("usable")) Good else Warn)
                KeyValue("Apple features emulated", h.optJSONArray("apple_features_emulated")?.let { a -> (0 until a.length()).joinToString(", ") { a.getString(it) } }?.ifEmpty { "none" } ?: "")
                KeyValue("GPU device node", if (h.optBoolean("kgsl")) "/dev/kgsl-3d0 open to apps" else "/dev/kgsl-3d0 not accessible")
            }
        }
        AllDiagnosticsCard()
        SectionCard("Henge's instruction-level tests (native vs JIT, register by register)") {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf("all", "classify", "operands", "jit_region", "jit", "mem", "mmu", "exc", "lse2", "smp", "dt_fixup").forEach { t ->
                    OutlinedButton(enabled = running == null, onClick = {
                        running = t
                        scope.launch {
                            tests = withContext(Dispatchers.IO) { HostLimits.parse(NativeBridge.selfTest(t)).optJSONArray("suites") }
                            running = null
                        }
                    }) { Text(t) }
                }
            }
            running?.let { Text("Running $it… (the CPU suites take a few minutes)", color = Muted) }
            tests?.let { a ->
                for (i in 0 until a.length()) {
                    val r = a.getJSONObject(i)
                    val res = r.optString("result")
                    KeyValue("${r.optString("name")} — ${r.optString("what")}",
                        "$res${if (r.optInt("signal") != 0) " (signal ${r.optInt("signal")})" else ""} in %.1f s".format(r.optDouble("seconds")),
                        if (res == "pass") Good else Bad)
                    if (res != "pass") Mono(r.optString("log").takeLast(1500), Modifier.horizontalScroll(rememberScrollState()))
                }
            }
        }
        SectionCard("Engine log") {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                OutlinedButton(onClick = { log = NativeBridge.logTail(24000) }) { Text("Show latest") }
                OutlinedButton(onClick = {
                    val f = File(s.reportsDir, "diagnostics-${System.currentTimeMillis()}.json")
                    f.writeText(JSONObject().put("host", host ?: JSONObject()).put("tests", tests ?: JSONArray())
                        .put("vulkan", HostLimits.parse(NativeBridge.vulkanProbe(null))).put("stats", HostLimits.parse(NativeBridge.vmStats()))
                        .put("log", NativeBridge.logTail(200000)).toString(2))
                    saved = f.path
                }) { Text("Save report") }
            }
            saved?.let { Text("Saved: $it", color = Good, fontSize = 12.sp) }
            if (log.isNotEmpty()) Mono(log, Modifier.horizontalScroll(rememberScrollState()))
        }
    }
}

// ---- About ---------------------------------------------------------------------------

@Composable
fun AboutScreen() {
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("About MiTahoe", "Version 0.1.0-alpha · com.mitahoe.vm · GPL-2.0-or-later")
        SectionCard("What it is") {
            Text("A virtual machine for genuine macOS on Android tablets, aimed at Xiaomi Pad 6. It runs Apple's own macOS, installed from Apple's restore image; it is not a launcher, a skin or a simulation.", color = Snow)
        }
        SectionCard("Honest status (alpha)") {
            Text("• CPU: Henge's arm64→arm64 JIT, ported to Android, with emulation of the Apple CPU features Snapdragon 870 lacks.\n" +
                "• Install: Apple's restore protocol (idevicerestore) ported; not yet proven on this device.\n" +
                "• Display: iBoot/kernel boot framebuffer via Vulkan; the macOS desktop needs the GPU path below.\n" +
                "• GPU: Metal command translation to Vulkan is NOT implemented yet: no hardware-accelerated desktop.\n" +
                "• KVM: not available on stock Xiaomi Pad 6 (Qualcomm's hypervisor owns EL2).\n" +
                "• Network and audio backends: not ported yet.\n" +
                "See COMPATIBILITY.md and KNOWN_ISSUES.md in the repository.", color = Muted, fontSize = 13.sp)
        }
        SectionCard("Built on") {
            Text("Henge (Leviidev, GPL-2.0-or-later) — engine, devices, installer · QEMU (GPL-2.0) — instruction semantics reference · " +
                "reims-vgpu (steelbrain) and apple-silicon-anyos-project (medfa12) — Metal→Vulkan designs · Mesa Turnip (MIT) — optional driver · " +
                "libimobiledevice, libplist, usbmuxd, libirecovery, libtatsu, idevicerestore (LGPL/GPL) · mbedtls (Apache-2.0) · libzip (BSD) · " +
                "lzfse (BSD-3) · BlocksRuntime (MIT).", color = Muted, fontSize = 13.sp)
        }
        SectionCard("Apple software") {
            Text("MiTahoe contains no Apple software. macOS and the virtual Mac's boot ROM are downloaded by you from Apple's servers. Apple's licence for macOS limits where it may run; that decision is yours.", color = Muted, fontSize = 13.sp)
        }
    }
}


// ---- Run All Diagnostics / Export Report ----------------------------------------------------

@Composable
fun AllDiagnosticsCard() {
    val context = LocalContext.current
    val scope = rememberCoroutineScope()
    var step by remember { mutableStateOf<String?>(null) }
    var results by remember { mutableStateOf(listOf<com.mitahoe.vm.diag.DiagnosticsRunner.Result>()) }
    var report by remember { mutableStateOf<File?>(null) }
    var exported by remember { mutableStateOf<String?>(null) }
    SectionCard("All diagnostics") {
        Text("CPU, JIT, MMU, SMP, LSE2, Vulkan (both drivers), Metal shaders on this GPU, installer, input, audio, network and storage. " +
            "Takes a few minutes. Then Export Report and send the file.", color = Muted, fontSize = 13.sp)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            Button(enabled = step == null, onClick = {
                results = emptyList(); report = null; exported = null; step = "starting"
                scope.launch {
                    val runner = com.mitahoe.vm.diag.DiagnosticsRunner(context)
                    val all = withContext(Dispatchers.IO) {
                        runner.runAll({ s -> step = s.ifEmpty { null } }) { r -> results = results + r }
                    }
                    report = withContext(Dispatchers.IO) { com.mitahoe.vm.diag.DiagnosticsRunner.save(context, runner.report(all)) }
                    step = null
                }
            }) { Text("Run All Diagnostics") }
            OutlinedButton(enabled = report != null && step == null, onClick = {
                val f = report ?: return@OutlinedButton
                exported = exportReport(context, f)
            }) { Text("Export Report") }
        }
        step?.let { Text("Running: $it", color = Muted); LinearProgressIndicator(modifier = Modifier.fillMaxWidth()) }
        if (results.isNotEmpty()) {
            val c = results.groupingBy { it.status }.eachCount()
            Text("PASS ${c[com.mitahoe.vm.diag.DiagnosticsRunner.Status.PASS] ?: 0} · FAIL ${c[com.mitahoe.vm.diag.DiagnosticsRunner.Status.FAIL] ?: 0} · " +
                "SKIP ${c[com.mitahoe.vm.diag.DiagnosticsRunner.Status.SKIP] ?: 0}", color = Snow)
        }
        results.groupBy { it.area }.forEach { (area, rs) ->
            Text(area, color = Muted, fontSize = 13.sp)
            rs.forEach { r ->
                val col = when (r.status) {
                    com.mitahoe.vm.diag.DiagnosticsRunner.Status.PASS -> Good
                    com.mitahoe.vm.diag.DiagnosticsRunner.Status.FAIL -> Bad
                    com.mitahoe.vm.diag.DiagnosticsRunner.Status.SKIP -> Warn
                    else -> Muted
                }
                KeyValue("${r.name} (%.1f s)".format(r.seconds), "${r.status}: ${r.detail.take(400)}", col)
            }
        }
        exported?.let { Text(it, color = Snow, fontSize = 13.sp) }
    }
}

/** Copies the report to Downloads/MiTahoe (where a file manager finds it) and opens the share sheet. */
fun exportReport(context: android.content.Context, f: File): String {
    var where = f.path
    try {
        val values = android.content.ContentValues().apply {
            put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, f.name)
            put(android.provider.MediaStore.MediaColumns.MIME_TYPE, "application/json")
            put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH, android.os.Environment.DIRECTORY_DOWNLOADS + "/MiTahoe")
        }
        val uri = context.contentResolver.insert(android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI, values)
        if (uri != null) {
            context.contentResolver.openOutputStream(uri)?.use { out -> f.inputStream().use { it.copyTo(out) } }
            where = "Download/MiTahoe/${f.name}"
        }
    } catch (_: Exception) {}
    try {
        val shared = androidx.core.content.FileProvider.getUriForFile(context, context.packageName + ".reports", f)
        val send = android.content.Intent(android.content.Intent.ACTION_SEND).apply {
            type = "application/json"
            putExtra(android.content.Intent.EXTRA_STREAM, shared)
            putExtra(android.content.Intent.EXTRA_SUBJECT, "MiTahoe diagnostics report")
            addFlags(android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        context.startActivity(android.content.Intent.createChooser(send, "Send the report").addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK))
    } catch (_: Exception) {}
    return "Report saved: $where"
}
