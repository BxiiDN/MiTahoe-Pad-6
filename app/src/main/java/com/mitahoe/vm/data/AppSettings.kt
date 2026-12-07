package com.mitahoe.vm.data

import android.app.ActivityManager
import android.content.Context
import org.json.JSONObject
import java.io.File

/** App-wide settings (SharedPreferences) and the GPU drivers the user imported. */
class AppSettings(private val context: Context) {
    private val prefs = context.getSharedPreferences("mitahoe", Context.MODE_PRIVATE)

    var jitCacheMb: Int
        get() = prefs.getInt("jitCacheMb", 512)
        set(v) = prefs.edit().putInt("jitCacheMb", v).apply()
    var keepScreenOn: Boolean
        get() = prefs.getBoolean("keepScreenOn", true)
        set(v) = prefs.edit().putBoolean("keepScreenOn", v).apply()
    var logToFile: Boolean
        get() = prefs.getBoolean("logToFile", true)
        set(v) = prefs.edit().putBoolean("logToFile", v).apply()
    /** Pause the Mac while its screen is not shown (in memory: CPU, GPU and all, resumed when it is shown again). */
    /** Guest RAM: "auto" (a file when it does not fit in available memory), "file" or "memory". */
    var ramBacking: String
        get() = prefs.getString("ramBacking", "auto") ?: "auto"
        set(v) = prefs.edit().putString("ramBacking", v).apply()

    /** Guest RAM follows what is free at each start (2–4 GB) instead of the machine's own figure. */
    var adaptiveRam: Boolean
        get() = prefs.getBoolean("adaptiveRam", false)
        set(v) = prefs.edit().putBoolean("adaptiveRam", v).apply()

    var pauseInBackground: Boolean
        get() = prefs.getBoolean("pauseInBackground", true)
        set(v) = prefs.edit().putBoolean("pauseInBackground", v).apply()
    var showHud: Boolean
        get() = prefs.getBoolean("showHud", true)
        set(v) = prefs.edit().putBoolean("showHud", v).apply()
    var defaultStorageRoot: String
        get() = prefs.getString("storageRoot", "") ?: ""
        set(v) = prefs.edit().putString("storageRoot", v).apply()

    val driversDir: File get() = File(context.filesDir, "drivers").apply { mkdirs() }

    /** Imported Vulkan drivers (Mesa Turnip builds): name to the .so path. */
    fun drivers(): Map<String, String> =
        driversDir.listFiles()?.filter { it.isDirectory }?.mapNotNull { d ->
            d.listFiles()?.firstOrNull { it.name.endsWith(".so") }?.let { d.name to it.path }
        }?.toMap() ?: emptyMap()

    private val nativeDir: String get() = context.applicationInfo.nativeLibraryDir

    /** Mesa Turnip built for Adreno 6xx by CI and shipped in the APK (MIT), if this build has it. */
    val bundledTurnip: java.io.File get() = java.io.File(nativeDir, "libvulkan_freedreno.so")
    /** The AIR bitcode disassembler metal2vulkan runs (LLVM, Apache-2.0 WITH LLVM-exception). */
    val llvmDis: java.io.File get() = java.io.File(nativeDir, "libllvmdis.so")
    val spirvVal: java.io.File get() = java.io.File(nativeDir, "libspirvval.so")
    /** Where metal2vulkan and pvg-vulkan keep temporary files and the Vulkan pipeline cache (kept between runs). */
    val gpuTmp: java.io.File get() = java.io.File(context.cacheDir, "metal2vulkan").apply { mkdirs() }

    /** "turnip" (bundled), "system" (Qualcomm through libvulkan.so) or an imported driver's name. null: system. */
    fun driverPath(name: String): String? = when (name) {
        "system" -> null
        "turnip" -> bundledTurnip.takeIf { it.isFile }?.path
        else -> drivers()[name]
    }

    /** The default: bundled Turnip (Vulkan 1.3 on Adreno 650) when present; Qualcomm's driver reports 1.1, below what the GPU path needs. */
    val defaultDriver: String get() = if (bundledTurnip.isFile) "turnip" else "system"

    /**
     * The driver a machine's GPU engine really uses. A machine set to "system" gets the bundled Turnip when the
     * system driver is below Vulkan 1.2 (the Pad 6's Qualcomm driver reports 1.1.128): the GPU engine cannot run on
     * it, so keeping it would leave the guest without a GPU. Qualcomm stays in use where it is new enough.
     */
    fun effectiveDriver(name: String): String {
        if (name != "system" || !bundledTurnip.isFile) return name
        return if (systemVulkanBelow12()) "turnip" else "system"
    }

    private fun systemVulkanBelow12(): Boolean = synchronized(AppSettings::class.java) {
        cachedSystemBelow12 ?: runCatching {
            val j = org.json.JSONObject(com.mitahoe.vm.engine.NativeBridge.vulkanProbe(null))
            val api = j.optJSONArray("devices")?.optJSONObject(0)?.optString("api") ?: ""
            val (maj, min) = api.split(".").let { (it.getOrNull(0)?.toIntOrNull() ?: 0) to (it.getOrNull(1)?.toIntOrNull() ?: 0) }
            maj < 1 || (maj == 1 && min < 2)
        }.getOrDefault(true).also { cachedSystemBelow12 = it }
    }

    companion object {
        @Volatile private var cachedSystemBelow12: Boolean? = null
    }

    val logFile: File get() = File(context.getExternalFilesDir(null) ?: context.filesDir, "mitahoe.log")
    val reportsDir: File get() = File(context.getExternalFilesDir(null) ?: context.filesDir, "reports").apply { mkdirs() }
    val ipswDir: File get() = File(context.getExternalFilesDir(null) ?: context.filesDir, "ipsw").apply { mkdirs() }
    val bootRom: File get() = File(context.filesDir, "BootROM/AVPBooter.vmapple2.bin")
}

object HostLimits {
    /**
     * The most guest RAM that leaves Android room to live: what is available now minus a reserve
     * for the system, the app, the JIT cache and the GPU (1.5 GB), rounded down to 512 MB, at least 2 GB.
     */
    fun safeGuestRamMb(context: Context, jitCacheMb: Int): Int {
        val am = context.getSystemService(Context.ACTIVITY_SERVICE) as ActivityManager
        val mi = ActivityManager.MemoryInfo()
        am.getMemoryInfo(mi)
        val totalMb = (mi.totalMem shr 20).toInt()
        val availMb = (mi.availMem shr 20).toInt()
        val reserve = 1536 + jitCacheMb
        val byAvail = availMb - reserve
        val byTotal = totalMb / 2 + 512 // never more than about half the device plus a little
        return (minOf(byAvail, byTotal).coerceAtLeast(2048) / 512) * 512
    }

    fun parse(json: String): JSONObject = runCatching { JSONObject(json) }.getOrDefault(JSONObject())
}
