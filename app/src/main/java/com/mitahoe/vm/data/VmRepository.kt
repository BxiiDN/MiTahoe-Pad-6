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
    fun disk(vm: VmConfig) = File(folder(vm), "disk.img")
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
        if (!File(src, "disk.img").isFile) return Result.failure(IllegalArgumentException("No disk.img in ${src.path}"))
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
