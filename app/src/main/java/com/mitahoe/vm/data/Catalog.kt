package com.mitahoe.vm.data

import android.util.Xml
import org.xmlpull.v1.XmlPullParser
import java.net.HttpURLConnection
import java.net.URL

/**
 * Where macOS comes from: Apple's own servers, never a copy of ours.
 *
 * - Apple's live catalog for restore images (mesu.apple.com) names the newest
 *   build Apple signs for Apple silicon Macs and virtual Macs, with its SHA-1.
 * - A few earlier images on Apple's CDN (the same links Henge offers), which
 *   Apple still signs for virtual Macs; useful when the newest is untested.
 */
object Catalog {
    const val MESU = "https://mesu.apple.com/assets/macos/com_apple_macOSIPSW/com_apple_macOSIPSW.xml"

    val builtin = listOf(
        MacOSRelease(
            build = "25G83", name = "macOS Tahoe", version = "26.6.2",
            url = "https://updates.cdn-apple.com/2026SummerFCS/fullrestores/140-75212/A2A24B94-1FC1-45A3-93F7-C51B02AF1F4D/UniversalMac_26.6.2_25G83_Restore.ipsw",
            bytes = 18_856L shl 20, source = "builtin",
            note = "The Tahoe build Henge installs and runs on iPhone 17 Pro. Not yet verified on Snapdragon 870.",
        ),
        MacOSRelease(
            build = "24G90", name = "macOS Sequoia", version = "15.6.1",
            url = "https://updates.cdn-apple.com/2025SummerFCS/fullrestores/093-10809/CFD6DD38-DAF0-40DA-854F-31AAD1294C6F/UniversalMac_15.6.1_24G90_Restore.ipsw",
            bytes = 16_035L shl 20, source = "builtin",
            note = "The version Henge is tested with most; a fallback if Tahoe fails to install.",
        ),
        MacOSRelease(
            build = "23G93", name = "macOS Sonoma", version = "14.6.1",
            url = "https://updates.cdn-apple.com/2024SummerFCS/fullrestores/062-52859/932E0A8F-6644-4759-82DA-F8FA8DEA806A/UniversalMac_14.6.1_23G93_Restore.ipsw",
            bytes = 14_106L shl 20, source = "builtin",
            note = "Smaller download. Its boot ROM is the one MiTahoe fetches for every version.",
        ),
    )

    /** The marketing name of a macOS version, by its major number. */
    fun nameOf(version: String): String = when (version.substringBefore('.')) {
        "14" -> "macOS Sonoma"; "15" -> "macOS Sequoia"; "26" -> "macOS Tahoe"
        else -> "macOS ${version.substringBefore('.')}"
    }

    /**
     * Reads Apple's catalog and returns every macOS restore image it lists for Macs (14 and newer). Apple lists only
     * the newest release there (in December 2026: 27.2.1), so Tahoe 26 comes from [builtin], whose URLs are Apple's
     * own CDN; either way Apple's signing server decides at install whether a build may still be installed.
     */
    fun fetchApple(): List<MacOSRelease> {
        // Through AppleNet: a DNS filter answering 0.0.0.0 for mesu.apple.com no longer hides the catalog.
        val conn = AppleNet.openFollowing(MESU) { it.connectTimeout = 15000; it.readTimeout = 30000 }
        conn.inputStream.use { input ->
            val parser = Xml.newPullParser()
            parser.setInput(input, null)
            val root = readPlist(parser)
            val found = mutableListOf<Map<String, Any?>>()
            collect(root, found)
            return found.mapNotNull { d ->
                val url = d["FirmwareURL"] as? String ?: return@mapNotNull null
                if (!url.contains("UniversalMac")) return@mapNotNull null
                val version = d["ProductVersion"] as? String ?: Regex("UniversalMac_([0-9.]+)_").find(url)?.groupValues?.get(1) ?: return@mapNotNull null
                val build = d["BuildVersion"] as? String ?: Regex("_([0-9A-Z]+)_Restore").find(url)?.groupValues?.get(1) ?: "?"
                MacOSRelease(
                    build = build, name = nameOf(version), version = version,
                    url = url, bytes = (d["FirmwareSize"] as? Long) ?: 0L, sha1 = d["FirmwareSHA1"] as? String,
                    note = "Listed by Apple's catalog now (signed).", source = "apple-catalog",
                )
            }.filter { (it.version.substringBefore('.').toIntOrNull() ?: 0) >= 14 }.distinctBy { it.build }
        }
    }

    private fun collect(node: Any?, out: MutableList<Map<String, Any?>>) {
        when (node) {
            is Map<*, *> -> {
                @Suppress("UNCHECKED_CAST")
                if (node.containsKey("FirmwareURL")) out += node as Map<String, Any?>
                node.values.forEach { collect(it, out) }
            }
            is List<*> -> node.forEach { collect(it, out) }
        }
    }

    /** A minimal XML property-list reader: dict, array, string, integer, true/false, data, date. */
    private fun readPlist(p: XmlPullParser): Any? {
        while (p.next() != XmlPullParser.END_DOCUMENT) {
            if (p.eventType == XmlPullParser.START_TAG && p.name != "plist") return readValue(p)
        }
        return null
    }

    private fun readValue(p: XmlPullParser): Any? = when (p.name) {
        "dict" -> {
            val m = LinkedHashMap<String, Any?>()
            var key: String? = null
            while (!(p.next() == XmlPullParser.END_TAG && p.name == "dict")) {
                if (p.eventType != XmlPullParser.START_TAG) continue
                if (p.name == "key") key = p.nextText() else { val v = readValue(p); if (key != null) m[key] = v; key = null }
            }
            m
        }
        "array" -> {
            val l = mutableListOf<Any?>()
            while (!(p.next() == XmlPullParser.END_TAG && p.name == "array")) {
                if (p.eventType == XmlPullParser.START_TAG) l += readValue(p)
            }
            l
        }
        "integer" -> p.nextText().trim().toLongOrNull()
        "true" -> { p.next(); true }
        "false" -> { p.next(); false }
        else -> p.nextText()
    }
}
