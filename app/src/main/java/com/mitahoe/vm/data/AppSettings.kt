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

    /** null: the system's Vulkan (Qualcomm's Adreno driver). */
    fun driverPath(name: String): String? = if (name == "system") null else drivers()[name]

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
