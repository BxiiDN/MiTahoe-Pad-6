package com.mitahoe.vm.data

import android.content.Context
import com.mitahoe.vm.engine.NativeBridge
import org.json.JSONObject
import java.io.File
import java.io.FileInputStream
import java.io.FileOutputStream
import java.io.InputStream
import java.io.OutputStream
import java.security.SecureRandom

/** The virtual Macs on this device: one folder each, holding vm.json, disk.img, aux.img and saved state. */
class VmRepository(private val context: Context) {

    private fun root(storageRoot: String): File =
        if (storageRoot.isNotEmpty()) File(storageRoot, "machines") else File(context.filesDir, "machines")

    fun folder(vm: VmConfig): File = File(root(vm.storageRoot), vm.id)
    /** The disk the machine runs on: the top of its snapshot chain (disk.chain), else disk.img, else disk.qcow2. */
    fun disk(vm: VmConfig) = File(folder(vm), chain(vm).last())
    private fun chainFile(vm: VmConfig) = File(folder(vm), "disk.chain")
    private fun snapshotsFile(vm: VmConfig) = File(folder(vm), "snapshots.json")
    private fun baseName(vm: VmConfig) =
        if (!File(folder(vm), "disk.img").isFile && File(folder(vm), "disk.qcow2").isFile) "disk.qcow2" else "disk.img"
    /** Disk files from the bottom (the original disk) to the top (where writes go). */
    fun chain(vm: VmConfig): List<String> =
        chainFile(vm).takeIf { it.isFile }?.readLines()?.map { it.trim() }?.filter { it.isNotEmpty() }?.takeIf { it.isNotEmpty() }
            ?: listOf(baseName(vm))
    private fun writeChain(vm: VmConfig, names: List<String>) {
        val tmp = File(folder(vm), "disk.chain.tmp")
        tmp.writeText(names.joinToString("\n") + "\n")
        tmp.renameTo(chainFile(vm))
    }

    /** A copy-on-write snapshot: [layer] is the disk file frozen when it was taken; [aux] the auxiliary storage then. */
    data class Snapshot(val name: String, val layer: String, val aux: String, val created: Long)

    fun snapshots(vm: VmConfig): List<Snapshot> {
        val f = snapshotsFile(vm)
        if (!f.isFile) return emptyList()
        val a = org.json.JSONArray(f.readText())
        return (0 until a.length()).map { i -> a.getJSONObject(i).let { Snapshot(it.getString("name"), it.getString("layer"), it.getString("aux"), it.getLong("created")) } }
    }
    private fun writeSnapshots(vm: VmConfig, list: List<Snapshot>) {
        val a = org.json.JSONArray()
        list.forEach { a.put(JSONObject().put("name", it.name).put("layer", it.layer).put("aux", it.aux).put("created", it.created)) }
        val tmp = File(folder(vm), "snapshots.json.tmp")
        tmp.writeText(a.toString())
        tmp.renameTo(snapshotsFile(vm))
    }

    /** Freezes the current disk as a snapshot and continues on a new, empty overlay above it. Instant: nothing is copied
     *  except the small auxiliary storage. The machine must be stopped (a suspended state is kept: it matches the disk). */
    fun snapshotCreate(vm: VmConfig, name: String): String? {
        if (savedState(vm).isFile) return "This Mac has a saved (suspended) state: resume it and shut it down first"
        val names = chain(vm)
        val stamp = System.currentTimeMillis()
        val overlay = "layer-$stamp.qcow2"
        val auxCopy = "aux-$stamp.img"
        try { aux(vm).copyTo(File(folder(vm), auxCopy)) } catch (e: Exception) { return "Cannot copy the auxiliary storage: ${e.message}" }
        NativeBridge.diskOverlay(File(folder(vm), overlay).path, names.last())?.let { File(folder(vm), auxCopy).delete(); return it }
        writeChain(vm, names + overlay)
        writeSnapshots(vm, snapshots(vm) + Snapshot(name.ifBlank { java.text.DateFormat.getDateTimeInstance().format(java.util.Date(stamp)) }, names.last(), auxCopy, stamp))
        return null
    }

    /** Back to [snap]: everything written since is discarded (layers above it, their snapshots, the saved state). */
    fun snapshotRevert(vm: VmConfig, snap: Snapshot): String? {
        val names = chain(vm)
        val k = names.indexOf(snap.layer)
        if (k < 0) return "The snapshot's disk layer ${snap.layer} is missing"
        val stamp = System.currentTimeMillis()
        val overlay = "layer-$stamp.qcow2"
        NativeBridge.diskOverlay(File(folder(vm), overlay).path, snap.layer)?.let { return it }
        try { File(folder(vm), snap.aux).copyTo(aux(vm), overwrite = true) } catch (e: Exception) { File(folder(vm), overlay).delete(); return "Cannot restore the auxiliary storage: ${e.message}" }
        writeChain(vm, names.take(k + 1) + overlay)
        names.drop(k + 1).forEach { File(folder(vm), it).delete() }
        val keep = snapshots(vm).filter { names.indexOf(it.layer) <= k }
        snapshots(vm).filter { it !in keep }.forEach { File(folder(vm), it.aux).delete() }
        writeSnapshots(vm, keep)
        savedState(vm).delete()
        return null
    }

    /** Deletes the newest snapshot, keeping the current contents: the top overlay is written into the layer it froze. */
    fun snapshotDeleteLatest(vm: VmConfig): String? {
        val names = chain(vm)
        val snaps = snapshots(vm)
        if (names.size < 2 || snaps.isEmpty()) return "No snapshot to delete"
        val top = File(folder(vm), names.last())
        val below = File(folder(vm), names[names.size - 2])
        NativeBridge.diskCommit(top.path, below.path)?.let { return it }
        writeChain(vm, names.dropLast(1))
        top.delete()
        File(folder(vm), snaps.last().aux).delete()
        writeSnapshots(vm, snaps.dropLast(1))
        return null
    }

    /** Writes every snapshot layer into the original disk and removes all snapshots. */
    fun snapshotsMerge(vm: VmConfig): String? {
        val names = chain(vm)
        if (names.size < 2) return null
        NativeBridge.diskCommit(File(folder(vm), names.last()).path, File(folder(vm), names.first()).path)?.let { return it }
        writeChain(vm, names.take(1))
        names.drop(1).forEach { File(folder(vm), it).delete() }
        snapshots(vm).forEach { File(folder(vm), it.aux).delete() }
        snapshotsFile(vm).delete()
        chainFile(vm).delete()
        return null
    }
    fun secondDisk(vm: VmConfig) = File(folder(vm), "disk2.img")
    fun aux(vm: VmConfig) = File(folder(vm), "aux.img")
    fun savedState(vm: VmConfig) = File(folder(vm), "suspend.state")
    fun workDir(vm: VmConfig) = File(folder(vm), "work")

    /** Every place this app may keep machines: internal storage, then each external volume Android gives it. */
    fun storageRoots(): List<File> =
        listOf(context.filesDir) + (context.getExternalFilesDirs(null)?.filterNotNull() ?: emptyList())

    fun all(): List<VmConfig> {
        val result = mutableListOf<VmConfig>()
        for (r in storageRoots()) {
            val dir = File(r, "machines")
            dir.listFiles()?.forEach { f ->
                val j = File(f, "vm.json")
                if (j.isFile) runCatching { result += VmConfig.fromJson(JSONObject(j.readText())) }
            }
        }
        return result.distinctBy { it.id }.sortedBy { it.createdAt }
    }

    fun get(id: String): VmConfig? = all().firstOrNull { it.id == id }

    fun save(vm: VmConfig) {
        val f = folder(vm)
        f.mkdirs()
        val tmp = File(f, "vm.json.tmp")
        tmp.writeText(vm.toJson().toString(2))
        tmp.renameTo(File(f, "vm.json"))
    }

    /** Creates the machine's files: a sparse disk of the chosen size, the auxiliary storage, a new identity. */
    fun create(vm: VmConfig): Result<VmConfig> {
        val rnd = SecureRandom()
        val withId = vm.copy(ecid = rnd.nextLong() and Long.MAX_VALUE, seed = rnd.nextLong())
        val f = folder(withId)
        if (!f.mkdirs() && !f.isDirectory) return Result.failure(IllegalStateException("Cannot create ${f.path}"))
        NativeBridge.diskCreate(disk(withId).path, withId.diskGb.toLong() shl 30)?.let {
            f.deleteRecursively(); return Result.failure(IllegalStateException(it))
        }
        if (withId.secondDiskGb > 0) {
            NativeBridge.diskCreate(secondDisk(withId).path, withId.secondDiskGb.toLong() shl 30)?.let {
                f.deleteRecursively(); return Result.failure(IllegalStateException(it))
            }
        }
        if (NativeBridge.makeAux(aux(withId).path) != 0) {
            f.deleteRecursively(); return Result.failure(IllegalStateException("Cannot create the auxiliary storage"))
        }
        save(withId)
        return Result.success(withId)
    }

    fun delete(vm: VmConfig): Boolean = folder(vm).deleteRecursively()

    fun resizeDisk(vm: VmConfig, newGb: Int): String? {
        if (chain(vm).size > 1) return "Merge or delete the snapshots before resizing the disk"
        if (disk(vm).name.endsWith(".qcow2")) return "A QCOW2 disk cannot be resized here; resize it with qemu-img"
        if (newGb.toLong() shl 30 < disk(vm).length()) return "The disk can only grow (macOS does not shrink its container)"
        val err = NativeBridge.diskResize(disk(vm).path, newGb.toLong() shl 30)
        if (err == null) save(vm.copy(diskGb = newGb))
        return err
    }

    fun addSecondDisk(vm: VmConfig, gb: Int): String? {
        if (secondDisk(vm).exists()) return "This machine already has a second disk"
        val err = NativeBridge.diskCreate(secondDisk(vm).path, gb.toLong() shl 30)
        if (err == null) save(vm.copy(secondDiskGb = gb))
        return err
    }

    fun allocatedBytes(vm: VmConfig): Long =
        folder(vm).listFiles()?.sumOf { if (it.isFile) maxOf(0L, NativeBridge.diskAllocated(it.path)) else 0L } ?: 0L

    /** Copies a machine's files, keeping disks sparse: runs of zeros become holes instead of written blocks. */
    fun copyMachine(from: File, to: File, progress: (Long, Long) -> Unit = { _, _ -> }) {
        to.mkdirs()
        val files = from.listFiles()?.filter { it.isFile && !it.name.endsWith(".tmp") } ?: return
        val total = files.sumOf { it.length() }
        var done = 0L
        for (f in files) {
            FileInputStream(f).use { input ->
                FileOutputStream(File(to, f.name)).use { out ->
                    done = sparseCopy(input, out, f.length(), done, total, progress)
                }
            }
        }
    }

    fun backup(vm: VmConfig, destRoot: File, progress: (Long, Long) -> Unit): File {
        val dest = File(destRoot, "backups/${vm.name.replace('/', '_')}-${System.currentTimeMillis()}")
        copyMachine(folder(vm), dest, progress)
        return dest
    }

    /** Imports a machine folder (vm.json, disk.img, aux.img) under a new id. */
    fun importFolder(src: File, progress: (Long, Long) -> Unit): Result<VmConfig> {
        val json = File(src, "vm.json")
        val base = if (json.isFile) VmConfig.fromJson(JSONObject(json.readText())) else VmConfig(name = src.name, installed = true)
        val vm = base.copy(id = java.util.UUID.randomUUID().toString(), storageRoot = "", createdAt = System.currentTimeMillis())
        if (!File(src, "disk.img").isFile && !File(src, "disk.qcow2").isFile)
            return Result.failure(IllegalArgumentException("No disk.img or disk.qcow2 in ${src.path}"))
        copyMachine(src, folder(vm), progress)
        if (!aux(vm).isFile) NativeBridge.makeAux(aux(vm).path)
        save(vm)
        return Result.success(vm)
    }

    companion object {
        private const val BLOCK = 1 shl 20

        fun sparseCopy(input: InputStream, out: OutputStream, length: Long, base: Long, total: Long,
                       progress: (Long, Long) -> Unit): Long {
            val buf = ByteArray(BLOCK)
            val channel = (out as? FileOutputStream)?.channel
            var copied = 0L
            while (true) {
                var n = 0
                while (n < BLOCK) { // fill the block (readNBytes needs API 33)
                    val k = input.read(buf, n, BLOCK - n)
                    if (k <= 0) break
                    n += k
                }
                if (n <= 0) break
                var zero = channel != null
                if (zero) for (i in 0 until n) if (buf[i].toInt() != 0) { zero = false; break }
                if (zero) channel!!.position(channel.position() + n) else out.write(buf, 0, n)
                copied += n
                progress(base + copied, total)
            }
            // A file ending in a hole: set its length.
            if (channel != null && channel.size() < length) {
                channel.position(length - 1); out.write(0)
            }
            return base + copied
        }
    }
}
