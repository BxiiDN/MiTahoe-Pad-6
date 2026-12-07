package com.mitahoe.vm.service

import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.ensureActive
import kotlinx.coroutines.withContext
import java.io.File
import java.io.RandomAccessFile
import java.net.HttpURLConnection
import java.net.URL
import java.security.MessageDigest
import java.util.zip.ZipFile
import kotlin.coroutines.coroutineContext

/** Progress of one download, for the UI. */
data class DownloadProgress(
    val received: Long = 0,
    val total: Long = 0,
    val bytesPerSecond: Long = 0,
    val phase: String = "idle", // idle, downloading, paused, verifying, done, failed
    val message: String = "",
)

/**
 * Resumable HTTP download into `<target>.part` (HTTP Range), then verification, then the final name.
 * Cancelling the coroutine pauses it: the .part file stays and the next call continues from its end.
 */
object Downloader {
    suspend fun download(
        url: String,
        target: File,
        expectedSha1: String?,
        onProgress: (DownloadProgress) -> Unit,
    ): File = withContext(Dispatchers.IO) {
        val part = File(target.path + ".part")
        target.parentFile?.mkdirs()
        var attempt = 0
        var total = 0L
        while (true) {
            coroutineContext.ensureActive()
            try {
                val have = if (part.exists()) part.length() else 0L
                val conn = com.mitahoe.vm.data.AppleNet.openFollowing(url) {
                    it.connectTimeout = 20000
                    it.readTimeout = 60000
                    if (have > 0) it.setRequestProperty("Range", "bytes=$have-")
                }
                val code = conn.responseCode
                val start = when (code) {
                    206 -> have
                    200 -> 0L // the server ignored the range: start over
                    416 -> have // already complete
                    else -> throw java.io.IOException("HTTP $code from ${URL(url).host}")
                }
                val len = conn.getHeaderFieldLong("Content-Length", -1)
                total = if (code == 416) have else if (len >= 0) start + len else total
                if (code != 416) {
                    RandomAccessFile(part, "rw").use { raf ->
                        raf.setLength(start)
                        raf.seek(start)
                        conn.inputStream.use { input ->
                            val buf = ByteArray(1 shl 20)
                            var got = start
                            var windowStart = System.nanoTime()
                            var windowBytes = 0L
                            var rate = 0L
                            while (true) {
                                coroutineContext.ensureActive()
                                val n = input.read(buf)
                                if (n < 0) break
                                raf.write(buf, 0, n)
                                got += n
                                windowBytes += n
                                val now = System.nanoTime()
                                if (now - windowStart > 1_000_000_000L) {
                                    rate = windowBytes * 1_000_000_000L / (now - windowStart)
                                    windowStart = now
                                    windowBytes = 0
                                    onProgress(DownloadProgress(got, total, rate, "downloading"))
                                }
                            }
                        }
                    }
                }
                conn.disconnect()
                if (total > 0 && part.length() < total) throw java.io.IOException("connection ended early")
                break
            } catch (e: kotlinx.coroutines.CancellationException) {
                onProgress(DownloadProgress(part.length(), total, 0, "paused", "Paused"))
                throw e
            } catch (e: Exception) {
                attempt++
                if (attempt >= 6) {
                    onProgress(DownloadProgress(part.length(), total, 0, "failed", e.message ?: "download failed"))
                    throw e
                }
                onProgress(DownloadProgress(part.length(), total, 0, "downloading", "Retrying (${e.message})"))
                delay(2000L * attempt)
            }
        }
        onProgress(DownloadProgress(part.length(), total, 0, "verifying", "Verifying"))
        verify(part, expectedSha1)?.let {
            onProgress(DownloadProgress(part.length(), total, 0, "failed", it))
            throw java.io.IOException(it)
        }
        if (!part.renameTo(target)) throw java.io.IOException("Cannot move the download into place")
        onProgress(DownloadProgress(target.length(), target.length(), 0, "done", "Verified"))
        target
    }

    /** null if the image is good. With Apple's SHA-1: the hash. Always: it is a restore image (a zip with a BuildManifest). */
    fun verify(file: File, sha1: String?): String? {
        if (!sha1.isNullOrBlank()) {
            val md = MessageDigest.getInstance("SHA-1")
            file.inputStream().use { input ->
                val buf = ByteArray(1 shl 20)
                while (true) {
                    val n = input.read(buf)
                    if (n < 0) break
                    md.update(buf, 0, n)
                }
            }
            val hex = md.digest().joinToString("") { "%02x".format(it) }
            if (!hex.equals(sha1, ignoreCase = true)) return "SHA-1 mismatch: the file is damaged ($hex)"
        }
        return validateIpsw(file)
    }

    /** A macOS restore image for Apple silicon: a zip whose BuildManifest names VirtualMac or Mac hardware. */
    fun validateIpsw(file: File): String? = try {
        ZipFile(file).use { zip ->
            val manifest = zip.getEntry("BuildManifest.plist") ?: return "Not a restore image (no BuildManifest.plist)"
            val text = zip.getInputStream(manifest).use { it.readBytes() }.toString(Charsets.UTF_8)
            when {
                !text.contains("macOS") && !text.contains("Mac") -> "Not a macOS restore image"
                !text.contains("VMA2MACOSAP") && !text.contains("VirtualMac") -> "This image has no virtual Mac support (VMA2MACOSAP)"
                else -> null
            }
        }
    } catch (e: Exception) {
        "Not a readable restore image: ${e.message}"
    }
}
