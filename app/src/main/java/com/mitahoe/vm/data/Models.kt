package com.mitahoe.vm.data

import org.json.JSONObject
import java.util.UUID

/** One virtual Mac: its settings and where its files are. Stored as vm.json in its folder. */
data class VmConfig(
    val id: String = UUID.randomUUID().toString(),
    val name: String = "macOS Tahoe",
    val ramMb: Int = 4096,
    val cpus: Int = 4,
    val diskGb: Int = 64,
    val secondDiskGb: Int = 0,
    val width: Int = 1280,
    val height: Int = 800,
    val refreshHz: Int = 60,
    val gpuDriver: String = "turnip",   // "turnip" (bundled Mesa), "system" (Qualcomm) or an imported driver's name
    val cpuBackend: String = "auto",    // "auto" (KVM when usable, else JIT), "jit", "kvm"
    val perfMode: String = "balanced",  // "performance", "balanced", "powersave"
    val audio: Boolean = true,
    val microphone: Boolean = false,
    val network: Boolean = true,
    val sharedFolder: String = "",
    val inputMode: String = "trackpad", // "trackpad" or "mouse"
    val ecid: Long = 0,
    val seed: Long = 0,
    val installed: Boolean = false,
    val macosVersion: String = "",
    val storageRoot: String = "",       // empty: the app's internal storage
    val createdAt: Long = System.currentTimeMillis(),
) {
    fun toJson(): JSONObject = JSONObject().apply {
        put("id", id); put("name", name); put("ramMb", ramMb); put("cpus", cpus); put("diskGb", diskGb)
        put("secondDiskGb", secondDiskGb); put("width", width); put("height", height); put("refreshHz", refreshHz)
        put("gpuDriver", gpuDriver); put("cpuBackend", cpuBackend); put("perfMode", perfMode); put("audio", audio); put("microphone", microphone)
        put("network", network); put("sharedFolder", sharedFolder); put("inputMode", inputMode)
        put("ecid", ecid.toString()); put("seed", seed.toString()); put("installed", installed)
        put("macosVersion", macosVersion); put("storageRoot", storageRoot); put("createdAt", createdAt)
    }

    companion object {
        fun fromJson(o: JSONObject): VmConfig = VmConfig(
            id = o.optString("id", UUID.randomUUID().toString()),
            name = o.optString("name", "macOS"),
            ramMb = o.optInt("ramMb", 4096),
            cpus = o.optInt("cpus", 4),
            diskGb = o.optInt("diskGb", 64),
            secondDiskGb = o.optInt("secondDiskGb", 0),
            width = o.optInt("width", 1280),
            height = o.optInt("height", 800),
            refreshHz = o.optInt("refreshHz", 60),
            gpuDriver = o.optString("gpuDriver", "turnip"),
            cpuBackend = o.optString("cpuBackend", "auto"),
            perfMode = o.optString("perfMode", "balanced"),
            audio = o.optBoolean("audio", true),
            microphone = o.optBoolean("microphone", false),
            network = o.optBoolean("network", true),
            sharedFolder = o.optString("sharedFolder", ""),
            inputMode = o.optString("inputMode", "trackpad"),
            ecid = o.optString("ecid", "0").toLongOrNull() ?: 0,
            seed = o.optString("seed", "0").toLongOrNull() ?: 0,
            installed = o.optBoolean("installed", false),
            macosVersion = o.optString("macosVersion", ""),
            storageRoot = o.optString("storageRoot", ""),
            createdAt = o.optLong("createdAt", System.currentTimeMillis()),
        )

        /** The starting profile for Xiaomi Pad 6 (Snapdragon 870, 8 GB). RAM is lowered to what the host can spare. */
        fun pad6Profile(): VmConfig = VmConfig(
            name = "macOS Tahoe", ramMb = 4096, cpus = 4, diskGb = 64, width = 1280, height = 800, refreshHz = 60,
            gpuDriver = "turnip", cpuBackend = "auto",
        )
    }
}

/** A macOS restore image Apple publishes for Apple silicon Macs and virtual Macs. */
data class MacOSRelease(
    val build: String,
    val name: String,
    val version: String,
    val url: String,
    val bytes: Long,
    val sha1: String? = null,
    val note: String = "",
    val source: String = "catalog", // "builtin" (Apple CDN link kept in the app) or "apple-catalog" (mesu.apple.com, live)
)

val DISK_SIZES_GB = listOf(32, 64, 80, 100, 128, 150, 200)
val REFRESH_RATES = listOf(30, 60, 90, 120, 144)
val RESOLUTIONS = listOf(1280 to 800, 1440 to 900, 1680 to 1050, 1920 to 1200, 2560 to 1600, 2880 to 1800)
