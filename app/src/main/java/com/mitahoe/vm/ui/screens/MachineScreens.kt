@file:OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)

package com.mitahoe.vm.ui.screens

import android.content.Intent
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.AlertDialog
import androidx.compose.material3.Button
import androidx.compose.material3.FilterChip
import androidx.compose.material3.LinearProgressIndicator
import androidx.compose.material3.OutlinedButton
import androidx.compose.material3.OutlinedTextField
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
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.mitahoe.vm.data.AppSettings
import com.mitahoe.vm.data.DISK_SIZES_GB
import com.mitahoe.vm.data.HostLimits
import com.mitahoe.vm.data.REFRESH_RATES
import com.mitahoe.vm.data.RESOLUTIONS
import com.mitahoe.vm.data.VmConfig
import com.mitahoe.vm.data.VmRepository
import com.mitahoe.vm.display.MacScreenActivity
import com.mitahoe.vm.engine.NativeBridge
import com.mitahoe.vm.service.VmService
import com.mitahoe.vm.ui.Bad
import com.mitahoe.vm.ui.Good
import com.mitahoe.vm.ui.KeyValue
import com.mitahoe.vm.ui.Muted
import com.mitahoe.vm.ui.SectionCard
import com.mitahoe.vm.ui.Snow
import com.mitahoe.vm.ui.StatusPill
import com.mitahoe.vm.ui.Warn
import com.mitahoe.vm.ui.bytesText
import java.io.File

@Composable
fun ScreenTitle(title: String, subtitle: String? = null) {
    Column(Modifier.padding(bottom = 10.dp)) {
        Text(title, fontSize = 28.sp, fontWeight = FontWeight.Bold, color = Snow)
        if (subtitle != null) Text(subtitle, color = Muted, fontSize = 14.sp)
    }
}

@Composable
fun ErrorBanner(text: String?, onClose: () -> Unit) {
    if (text == null) return
    SectionCard("Something went wrong") {
        Text(text, color = Bad)
        TextButton(onClick = onClose) { Text("Dismiss") }
    }
}

private fun stateName(s: Int) = when (s) {
    NativeBridge.State.RUNNING -> "Running"
    NativeBridge.State.STARTING -> "Starting"
    NativeBridge.State.PAUSED -> "Paused"
    NativeBridge.State.STOPPED -> "Stopped"
    else -> "Off"
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun VmListScreen(onCreate: () -> Unit, onDownload: () -> Unit) {
    val context = LocalContext.current
    val repo = remember { VmRepository(context) }
    val settings = remember { AppSettings(context) }
    val status by VmService.status.collectAsState()
    var vms by remember { mutableStateOf(repo.all()) }
    var confirmDelete by remember { mutableStateOf<VmConfig?>(null) }
    var installFor by remember { mutableStateOf<VmConfig?>(null) }
    var snapFor by remember { mutableStateOf<VmConfig?>(null) }
    LaunchedEffect(status.runningVmId, status.task) { vms = repo.all() }

    Column(Modifier.fillMaxSize()) {
        ScreenTitle("My Virtual Machines", "Real macOS, restored from Apple's own image, running in Henge's arm64 JIT")
        ErrorBanner(status.error) { VmService.clearError() }
        if (vms.isEmpty()) {
            SectionCard("No virtual Mac yet") {
                Text("Create a machine, then install macOS Tahoe on it from Apple's restore image.", color = Muted)
                Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                    Button(onClick = onCreate) { Text("Create Virtual Machine") }
                    OutlinedButton(onClick = onDownload) { Text("Download macOS") }
                }
            }
        }
        LazyColumn {
            items(vms, key = { it.id }) { vm ->
                val running = status.runningVmId == vm.id
                val stateText = if (running) (if (status.task == "install") "Installing" else stateName(status.state)) else if (vm.installed) "Off" else "Not installed"
                SectionCard(vm.name) {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        StatusPill(stateText, if (running) Good else if (vm.installed) Snow else Warn)
                        Spacer(Modifier.width(10.dp))
                        Text("${vm.cpus} vCPU · ${vm.ramMb / 1024.0} GB RAM · ${vm.diskGb} GB disk · ${vm.width}×${vm.height} @ ${vm.refreshHz} Hz",
                            color = Muted, fontSize = 13.sp)
                    }
                    if (vm.macosVersion.isNotEmpty()) KeyValue("macOS", vm.macosVersion)
                    KeyValue("Disk used on device", bytesText(repo.allocatedBytes(vm)))
                    if (running && status.task == "install") {
                        Text("Restore step ${status.installStep} (${installStepName(status.installStep)}) · ${(status.installProgress * 100).toInt()}% · " +
                            "guest CPUs on ${status.installCpus} · ${status.installBlocks} blocks translated", color = Muted)
                        LinearProgressIndicator(progress = { status.installProgress.toFloat() }, modifier = Modifier.fillMaxWidth())
                    }
                    if (!running && status.exitReason.isNotEmpty() && vm.installed) KeyValue("Last stop", status.exitReason)
                    FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
                        if (!vm.installed && !running) Button(onClick = { installFor = vm }) { Text("Install macOS") }
                        if (vm.installed && !running) Button(onClick = {
                            VmService.start(context, vm)
                            context.startActivity(Intent(context, MacScreenActivity::class.java).putExtra("vm", vm.id))
                        }) { Text(if (repo.savedState(vm).isFile) "Resume" else "Start") }
                        if (running && status.task == "install") {
                            // The restore has no screen and runs in its own process: only cancelling applies.
                            OutlinedButton(onClick = { VmService.cancelInstall(context) }) { Text("Cancel install") }
                        }
                        if (running && status.task != "install") {
                            Button(onClick = { context.startActivity(Intent(context, MacScreenActivity::class.java).putExtra("vm", vm.id)) }) { Text("Open screen") }
                            OutlinedButton(onClick = { VmService.stop() }) { Text("Stop") }
                            OutlinedButton(onClick = { VmService.restart(context, vm) }) { Text("Restart") }
                            if (status.state == NativeBridge.State.PAUSED) OutlinedButton(onClick = { VmService.resume() }) { Text("Resume") }
                            else OutlinedButton(onClick = { VmService.pause() }) { Text("Pause") }
                            OutlinedButton(onClick = { VmService.suspend(context, vm) }) { Text("Suspend (save state)") }
                        }
                        if (!running) OutlinedButton(onClick = { snapFor = vm }) { Text("Snapshots (${repo.snapshots(vm).size})") }
                        if (!running) TextButton(onClick = { confirmDelete = vm }) { Text("Delete", color = Bad) }
                    }
                }
            }
        }
    }
    snapFor?.let { vm -> SnapshotDialog(vm, repo) { snapFor = null } }
    confirmDelete?.let { vm ->
        AlertDialog(
            onDismissRequest = { confirmDelete = null },
            title = { Text("Delete ${vm.name}?") },
            text = { Text("Its disk, saved state and settings are removed from this device. This cannot be undone.") },
            confirmButton = { TextButton(onClick = { repo.delete(vm); vms = repo.all(); confirmDelete = null }) { Text("Delete", color = Bad) } },
            dismissButton = { TextButton(onClick = { confirmDelete = null }) { Text("Cancel") } },
        )
    }
    installFor?.let { vm ->
        var autoMsg by remember(vm.id) { mutableStateOf<String?>(null) }
        val images = settings.ipswDir.listFiles()?.filter { it.name.endsWith(".ipsw") } ?: emptyList()
        AlertDialog(
            onDismissRequest = { installFor = null },
            title = { Text("Install macOS on ${vm.name}") },
            text = {
                Column {
                    if (images.isEmpty()) Text("No restore image yet. Download one (Download macOS) or import your own (Import macOS).")
                    images.forEach { f ->
                        TextButton(onClick = {
                            val version = Regex("UniversalMac_([0-9.]+)_").find(f.name)?.groupValues?.get(1) ?: ""
                            val withVersion = vm.copy(macosVersion = version)
                            repo.save(withVersion)
                            VmService.install(context, withVersion, f)
                            installFor = null
                        }) { Text("${f.name}  (${bytesText(f.length())})") }
                    }
                    // Automatic: the newest macOS Tahoe Apple publishes for virtual Macs, downloaded (or reused) and installed.
                    Button(enabled = autoMsg == null, onClick = {
                        autoMsg = "Asking Apple for the newest macOS Tahoe…"
                        Thread {
                            val all = try { com.mitahoe.vm.data.Catalog.fetchApple() } catch (_: Exception) { emptyList() } + com.mitahoe.vm.data.Catalog.builtin
                            fun ver(v: String) = v.split('.').map { it.toIntOrNull() ?: 0 }.let { it + List(4 - minOf(it.size, 4)) { 0 } }
                            val newest = all.filter { it.version.startsWith("26") }.ifEmpty { all }
                                .maxWithOrNull { x, y -> ver(x.version).zip(ver(y.version)).map { (p, q) -> p.compareTo(q) }.firstOrNull { it != 0 } ?: 0 }
                            if (newest == null) { autoMsg = "Apple's catalog could not be read; try Download macOS"; return@Thread }
                            val withVersion = vm.copy(macosVersion = newest.version)
                            repo.save(withVersion)
                            val file = VmService.ipswFile(settings, newest)
                            if (file.isFile) {
                                autoMsg = "Installing ${newest.version} (${newest.build})"
                                VmService.install(context, withVersion, file)
                            } else {
                                autoMsg = "Downloading ${newest.version} (${newest.build}); the install starts by itself when it is verified"
                                VmService.startDownload(context, newest) { f -> VmService.install(context, withVersion, f) }
                            }
                        }.start()
                    }) { Text("Download the newest macOS Tahoe and install") }
                    autoMsg?.let { Text(it, color = Snow, fontSize = 13.sp) }
                    Text("Manual: tap a restore image listed above (downloaded or imported).", color = Muted, fontSize = 13.sp)
                    Text("The machine's boot ROM is fetched from Apple's servers the first time (under 1 MB).", color = Muted, fontSize = 12.sp)
                }
            },
            confirmButton = { TextButton(onClick = { installFor = null }) { Text("Close") } },
        )
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun CreateVmScreen(onCreated: () -> Unit) {
    val context = LocalContext.current
    val repo = remember { VmRepository(context) }
    val settings = remember { AppSettings(context) }
    val safeRam = remember { HostLimits.safeGuestRamMb(context, settings.jitCacheMb) }
    val probe = remember { HostLimits.parse(NativeBridge.hostProbe()) }
    val kvmUsable = probe.optJSONObject("kvm")?.optBoolean("usable") == true
    val p6 = VmConfig.pad6Profile()
    var name by remember { mutableStateOf(p6.name) }
    var ram by remember { mutableIntStateOf(minOf(p6.ramMb, safeRam)) }
    var cpus by remember { mutableIntStateOf(p6.cpus) }
    var disk by remember { mutableIntStateOf(p6.diskGb) }
    var customDisk by remember { mutableStateOf("") }
    var res by remember { mutableStateOf(p6.width to p6.height) }
    var hz by remember { mutableIntStateOf(p6.refreshHz) }
    var driver by remember { mutableStateOf(settings.defaultDriver) }
    var backend by remember { mutableStateOf("auto") }
    var perf by remember { mutableStateOf("balanced") }
    var audio by remember { mutableStateOf(true) }
    var mic by remember { mutableStateOf(false) }
    val askMic = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.RequestPermission()) { granted -> mic = granted }
    var net by remember { mutableStateOf(true) }
    var input by remember { mutableStateOf("trackpad") }
    var root by remember { mutableStateOf(settings.defaultStorageRoot) }
    var error by remember { mutableStateOf<String?>(null) }
    var busy by remember { mutableStateOf(false) }

    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Create Virtual Machine", "Starts from the Xiaomi Pad 6 profile; RAM is capped at what Android can spare now ($safeRam MB)")
        SectionCard("Machine") {
            OutlinedTextField(name, { name = it }, label = { Text("Name") }, singleLine = true, modifier = Modifier.fillMaxWidth())
            Text("RAM: $ram MB (safe limit $safeRam MB)")
            Slider(value = ram.toFloat(), onValueChange = { ram = (it.toInt() / 512) * 512 }, valueRange = 2048f..maxOf(2048f, safeRam.toFloat()))
            Text("Virtual CPUs: $cpus")
            Slider(value = cpus.toFloat(), onValueChange = { cpus = it.toInt() }, valueRange = 1f..6f, steps = 4)
            Text("CPU backend", color = Muted)
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                FilterChip(selected = backend == "auto", onClick = { backend = "auto" }, label = { Text("Auto") })
                FilterChip(selected = backend == "jit", onClick = { backend = "jit" }, label = { Text("ARM64 JIT") })
                FilterChip(selected = backend == "kvm", onClick = { if (kvmUsable) backend = "kvm" }, enabled = kvmUsable,
                    label = { Text(if (kvmUsable) "KVM" else "KVM (not available here)") })
            }
            Text("Performance", color = Muted)
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                listOf("performance" to "Performance", "balanced" to "Balanced", "powersave" to "Power saving").forEach { (k, l) ->
                    FilterChip(selected = perf == k, onClick = { perf = k }, label = { Text(l) })
                }
            }
        }
        SectionCard("Storage") {
            Text("Dynamic (sparse) disk: only what macOS writes uses space on the tablet.", color = Muted, fontSize = 13.sp)
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                DISK_SIZES_GB.forEach { g -> FilterChip(selected = disk == g && customDisk.isEmpty(), onClick = { disk = g; customDisk = "" }, label = { Text("$g GB") }) }
            }
            OutlinedTextField(customDisk, { customDisk = it.filter(Char::isDigit) }, label = { Text("Custom size (GB)") }, singleLine = true)
            if (disk == 32 && customDisk.isEmpty()) Text("32 GB fits the install of Tahoe only just; 64 GB leaves room for apps and updates.", color = Warn, fontSize = 13.sp)
            Text("Location", color = Muted)
            repo.storageRoots().forEach { r ->
                val path = if (r == context.filesDir) "" else r.path
                FilterChip(selected = root == path, onClick = { root = path }, label = { Text(if (path.isEmpty()) "Internal (app storage)" else r.path) })
            }
        }
        SectionCard("Display, GPU and devices") {
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                RESOLUTIONS.forEach { r -> FilterChip(selected = res == r, onClick = { res = r }, label = { Text("${r.first}×${r.second}") }) }
            }
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                REFRESH_RATES.forEach { h -> FilterChip(selected = hz == h, onClick = { hz = h }, label = { Text("$h Hz") }) }
            }
            Text("Xiaomi Pad 6's panel goes up to 144 Hz; the guest's frame rate is what the engine reaches, shown in the HUD.", color = Muted, fontSize = 12.sp)
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                if (settings.bundledTurnip.isFile) FilterChip(selected = driver == "turnip", onClick = { driver = "turnip" }, label = { Text("Vulkan: Mesa Turnip (bundled)") })
                FilterChip(selected = driver == "system", onClick = { driver = "system" }, label = { Text("Vulkan: Qualcomm (system)") })
                settings.drivers().keys.forEach { d -> FilterChip(selected = driver == d, onClick = { driver = d }, label = { Text("Vulkan: $d") }) }
            }
            Row(verticalAlignment = Alignment.CenterVertically) { Switch(audio, { audio = it }); Text("  Audio (speaker)") }
            Row(verticalAlignment = Alignment.CenterVertically) {
                Switch(mic && audio, { on ->
                    if (!on) mic = false
                    else if (context.checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) == android.content.pm.PackageManager.PERMISSION_GRANTED) mic = true
                    else askMic.launch(android.Manifest.permission.RECORD_AUDIO)
                }, enabled = audio); Text("  Microphone")
            }
            Row(verticalAlignment = Alignment.CenterVertically) { Switch(net, { net = it }); Text("  Network (virtual NAT)") }
            FlowRow(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                FilterChip(selected = input == "trackpad", onClick = { input = "trackpad" }, label = { Text("Touch as trackpad") })
                FilterChip(selected = input == "mouse", onClick = { input = "mouse" }, label = { Text("Touch as mouse") })
            }
        }
        error?.let { Text(it, color = Bad) }
        Button(enabled = !busy, onClick = {
            busy = true
            val gb = customDisk.toIntOrNull() ?: disk
            val vm = VmConfig(name = name.ifBlank { "macOS" }, ramMb = ram, cpus = cpus, diskGb = gb, width = res.first, height = res.second,
                refreshHz = hz, gpuDriver = driver, cpuBackend = backend, perfMode = perf, audio = audio, microphone = mic && audio, network = net,
                inputMode = input, storageRoot = root)
            repo.create(vm).onSuccess { onCreated() }.onFailure { error = it.message }
            busy = false
        }) { Text("Create") }
    }
}

@Composable
fun ImportScreen(onDone: () -> Unit) {
    val context = LocalContext.current
    val repo = remember { VmRepository(context) }
    val settings = remember { AppSettings(context) }
    var message by remember { mutableStateOf<String?>(null) }
    var progress by remember { mutableStateOf(0f) }
    val pickIpsw = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.OpenDocument()) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        Thread {
            try {
                val name = "imported-${System.currentTimeMillis()}.ipsw"
                val tmp = File(settings.ipswDir, "$name.part")
                val total = context.contentResolver.openFileDescriptor(uri, "r")?.use { it.statSize } ?: 0L
                context.contentResolver.openInputStream(uri)!!.use { input ->
                    tmp.outputStream().use { out ->
                        val buf = ByteArray(1 shl 20); var done = 0L
                        while (true) { val n = input.read(buf); if (n < 0) break; out.write(buf, 0, n); done += n; if (total > 0) progress = done.toFloat() / total }
                    }
                }
                val err = com.mitahoe.vm.service.Downloader.validateIpsw(tmp)
                if (err != null) { tmp.delete(); message = err } else {
                    val manifestName = java.util.zip.ZipFile(tmp).use { z ->
                        z.getInputStream(z.getEntry("BuildManifest.plist")).use { it.readBytes() }.toString(Charsets.UTF_8)
                    }.let { m -> Regex("<key>ProductVersion</key>\\s*<string>([^<]+)</string>").find(m)?.groupValues?.get(1) to
                                 Regex("<key>ProductBuildVersion</key>\\s*<string>([^<]+)</string>").find(m)?.groupValues?.get(1) }
                    val final = File(settings.ipswDir, "UniversalMac_${manifestName.first ?: "x"}_${manifestName.second ?: "imported"}_Restore.ipsw")
                    tmp.renameTo(final)
                    message = "Imported ${final.name}. Install it from My Virtual Machines."
                }
            } catch (e: Exception) { message = e.message }
        }.start()
    }
    val pickVm = androidx.activity.compose.rememberLauncherForActivityResult(
        androidx.activity.result.contract.ActivityResultContracts.OpenDocumentTree()) { uri ->
        if (uri == null) return@rememberLauncherForActivityResult
        Thread {
            try {
                val tree = androidx.documentfile.provider.DocumentFile.fromTreeUri(context, uri)!!
                val staging = File(context.cacheDir, "import-${System.currentTimeMillis()}").apply { mkdirs() }
                val files = tree.listFiles().filter { it.isFile && (it.name ?: "").let { n -> n == "vm.json" || n.endsWith(".img") || n.endsWith(".qcow2") } }
                val total = files.sumOf { it.length() }
                var done = 0L
                for (f in files) {
                    if (f.name!!.endsWith(".qcow2")) {
                        // A QCOW2 v3 disk runs as it is (copied); v2 or one with internal snapshots is converted to raw.
                        val kept = File(staging, f.name!!)
                        context.contentResolver.openInputStream(f.uri)!!.use { input -> kept.outputStream().use { input.copyTo(it, 1 shl 20) } }
                        val info = org.json.JSONObject(NativeBridge.diskInfo(kept.path))
                        if (info.optString("format") == "qcow2" && info.optBoolean("writable") && info.optString("backing").isEmpty()) {
                            done += f.length(); progress = if (total > 0) done.toFloat() / total else 0f
                            continue
                        }
                        kept.delete()
                        val out = File(staging, f.name!!.removeSuffix(".qcow2") + ".img")
                        if (out.exists()) continue
                        val watch = Thread {
                            try { while (true) { val p = NativeBridge.diskQcow2Progress(); if (p[1] > 0) progress = p[0].toFloat() / p[1]; Thread.sleep(250) } }
                            catch (_: InterruptedException) {}
                        }.apply { start() }
                        val err = try {
                            context.contentResolver.openFileDescriptor(f.uri, "r")!!.use { NativeBridge.diskQcow2ToRaw(it.fd, out.path) }
                        } finally { watch.interrupt() }
                        if (err != null) throw java.io.IOException("${f.name}: $err")
                        done += f.length()
                        continue
                    }
                    context.contentResolver.openInputStream(f.uri)!!.use { input ->
                        File(staging, f.name!!).outputStream().use { out ->
                            done = VmRepository.sparseCopy(input, out, f.length(), done, total) { d, t -> if (t > 0) progress = d.toFloat() / t }
                        }
                    }
                }
                val r = repo.importFolder(staging) { _, _ -> }
                staging.deleteRecursively()
                message = r.fold({ "Imported ${it.name}." }, { it.message })
            } catch (e: Exception) { message = e.message }
        }.start()
    }
    Column(Modifier.fillMaxSize().verticalScroll(rememberScrollState())) {
        ScreenTitle("Import macOS", "Use files you already have: nothing is downloaded again")
        SectionCard("A restore image (IPSW) you have") {
            Text("Pick a UniversalMac_…_Restore.ipsw from internal storage, an SD card or a USB drive. It is checked (BuildManifest, virtual Mac support) before it is offered for install.", color = Muted)
            Button(onClick = { pickIpsw.launch(arrayOf("*/*")) }) { Text("Choose IPSW") }
        }
        SectionCard("A virtual machine (disk with macOS on it)") {
            Text("Pick a folder holding disk.img (raw) or disk.qcow2 (QEMU: v3 runs as it is, v2 is converted), aux.img and optionally vm.json — a MiTahoe backup, or a Henge / Virtualization.framework machine's files. Disks are copied sparse.", color = Muted)
            Button(onClick = { pickVm.launch(null) }) { Text("Choose machine folder") }
        }
        if (progress in 0.001f..0.999f) LinearProgressIndicator(progress = { progress }, modifier = Modifier.fillMaxWidth())
        message?.let { Text(it, color = Snow) }
        TextButton(onClick = onDone) { Text("Back to My Virtual Machines") }
    }
}


/** Copy-on-write snapshots: taking one is instant (the disk is frozen and a thin overlay takes the writes). */
@Composable
fun SnapshotDialog(vm: VmConfig, repo: VmRepository, onClose: () -> Unit) {
    var list by remember { mutableStateOf(repo.snapshots(vm)) }
    var name by remember { mutableStateOf("") }
    var busy by remember { mutableStateOf(false) }
    var message by remember { mutableStateOf<String?>(null) }
    var confirmRevert by remember { mutableStateOf<VmRepository.Snapshot?>(null) }
    fun run(what: () -> String?, done: String) {
        busy = true
        Thread {
            val err = what()
            message = err ?: done
            list = repo.snapshots(vm)
            busy = false
        }.start()
    }
    AlertDialog(
        onDismissRequest = { if (!busy) onClose() },
        title = { Text("Snapshots of ${vm.name}") },
        text = {
            Column(Modifier.verticalScroll(rememberScrollState())) {
                Text("Taking a snapshot is instant: the disk is frozen and new writes go to a thin overlay (copy-on-write).", color = Muted, fontSize = 13.sp)
                OutlinedTextField(name, { name = it }, label = { Text("New snapshot name") }, singleLine = true, modifier = Modifier.fillMaxWidth())
                Button(enabled = !busy, onClick = { run({ repo.snapshotCreate(vm, name) }, "Snapshot taken"); name = "" }) { Text("Take snapshot") }
                if (list.isEmpty()) Text("No snapshots yet.", color = Muted)
                list.asReversed().forEach { sn ->
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Column(Modifier.weight(1f)) {
                            Text(sn.name)
                            Text(java.text.DateFormat.getDateTimeInstance().format(java.util.Date(sn.created)), color = Muted, fontSize = 12.sp)
                        }
                        TextButton(enabled = !busy, onClick = { confirmRevert = sn }) { Text("Revert") }
                    }
                }
                if (list.isNotEmpty()) {
                    OutlinedButton(enabled = !busy, onClick = { run({ repo.snapshotDeleteLatest(vm) }, "Newest snapshot deleted (current contents kept)") }) { Text("Delete newest snapshot") }
                    OutlinedButton(enabled = !busy, onClick = { run({ repo.snapshotsMerge(vm) }, "All snapshots merged into the disk") }) { Text("Merge all into the disk") }
                }
                if (busy) LinearProgressIndicator(modifier = Modifier.fillMaxWidth())
                message?.let { Text(it, color = Snow) }
            }
        },
        confirmButton = { TextButton(enabled = !busy, onClick = onClose) { Text("Close") } },
    )
    confirmRevert?.let { sn ->
        AlertDialog(
            onDismissRequest = { confirmRevert = null },
            title = { Text("Revert to \"${sn.name}\"?") },
            text = { Text("Everything written since this snapshot, newer snapshots and any saved state are discarded.") },
            confirmButton = { TextButton(onClick = { confirmRevert = null; run({ repo.snapshotRevert(vm, sn) }, "Reverted to ${sn.name}") }) { Text("Revert", color = Bad) } },
            dismissButton = { TextButton(onClick = { confirmRevert = null }) { Text("Cancel") } },
        )
    }
}

/** idevicerestore's RESTORE_STEP_* and host/install.h. */
private fun installStepName(step: Int) = when (step) {
    0 -> "waiting for the Mac in DFU mode"; 1 -> "preparing"; 2 -> "copying the system"; 3 -> "verifying"
    4 -> "firmware"; 100 -> "done"; 101 -> "failed"; else -> "step $step"
}
