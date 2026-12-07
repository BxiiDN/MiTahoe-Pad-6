package com.mitahoe.vm.data

import org.json.JSONObject
import java.net.HttpURLConnection
import java.net.InetAddress
import java.net.Socket
import java.net.URL
import java.util.concurrent.ConcurrentHashMap
import javax.net.ssl.HttpsURLConnection
import javax.net.ssl.SNIHostName
import javax.net.ssl.SSLSocket
import javax.net.ssl.SSLSocketFactory

/**
 * Reaching Apple's servers when the network's DNS hides them.
 *
 * Private DNS services and ad blockers often answer 0.0.0.0 for mesu.apple.com (Apple's restore-image catalog),
 * which on the Pad 6 made the catalog, and with it macOS Tahoe, unreachable. When the system's answer for an Apple
 * host is such an address (or there is none), the real address is asked of DNS over HTTPS (Cloudflare 1.1.1.1,
 * then Google 8.8.8.8, both reached by IP so no DNS is needed) and the connection goes there.
 *
 * Nothing is trusted on the strength of that answer: SNI, the Host header and the certificate check all use
 * Apple's own host name, so a wrong address fails TLS instead of serving anything. Downloads are still checked
 * against Apple's SHA-1 from the catalog, and the restore checks Apple's signatures.
 */
object AppleNet {
    /** The hosts an install talks to: catalog, restore images, signing (TSS), the boot ROM's update. */
    val HOSTS = listOf("mesu.apple.com", "updates.cdn-apple.com", "gs.apple.com", "swcdn.apple.com", "gdmf.apple.com")

    data class Resolution(
        val host: String,
        val system: List<String>,
        val blocked: Boolean,
        val doh: List<String>,
        val dohVia: String?,
        val error: String?,
    ) {
        /** The address to dial when the system's answer is unusable, null when the system's answer is fine. */
        val override: String? get() = if (blocked) doh.firstOrNull() else null
        fun describe(): String = when {
            !blocked -> "$host: ${system.joinToString()}"
            doh.isNotEmpty() -> "$host: DNS answered ${system.joinToString().ifEmpty { "nothing" }} (blocked); " +
                "DNS over HTTPS ($dohVia): ${doh.joinToString()}"
            else -> "$host: DNS answered ${system.joinToString().ifEmpty { "nothing" }} (blocked); DNS over HTTPS failed: $error"
        }
    }

    private val cache = ConcurrentHashMap<String, Resolution>()

    private fun unusable(a: InetAddress) = a.isAnyLocalAddress || a.isLoopbackAddress || a.isLinkLocalAddress

    fun resolve(host: String, fresh: Boolean = false): Resolution {
        if (!fresh) cache[host]?.let { return it }
        val sys = runCatching { InetAddress.getAllByName(host).toList() }.getOrDefault(emptyList())
        val blocked = sys.isEmpty() || sys.all(::unusable)
        var r = Resolution(host, sys.map { it.hostAddress ?: "?" }, blocked, emptyList(), null, null)
        if (blocked) {
            var err: String? = null
            for ((via, url) in listOf(
                "Cloudflare 1.1.1.1" to "https://1.1.1.1/dns-query?name=$host&type=A",
                "Google 8.8.8.8" to "https://8.8.8.8/resolve?name=$host&type=A",
            )) {
                try {
                    val c = URL(url).openConnection() as HttpURLConnection
                    c.connectTimeout = 8000
                    c.readTimeout = 8000
                    c.setRequestProperty("Accept", "application/dns-json")
                    val body = c.inputStream.use { it.readBytes().decodeToString() }
                    val answers = JSONObject(body).optJSONArray("Answer")
                    val ips = (0 until (answers?.length() ?: 0)).mapNotNull { i ->
                        answers!!.getJSONObject(i).takeIf { it.optInt("type") == 1 }?.optString("data")
                    }.filter { ip -> ip.isNotEmpty() && !ip.startsWith("0.") && !ip.startsWith("127.") }
                    if (ips.isNotEmpty()) { r = r.copy(doh = ips, dohVia = via); break }
                    err = "$via: no address"
                } catch (e: Exception) {
                    err = "$via: ${e.message ?: e.javaClass.simpleName}"
                }
            }
            if (r.doh.isEmpty()) r = r.copy(error = err)
        }
        cache[host] = r
        return r
    }

    /** "host=ip,..." for the native HTTPS client (curl_shim_android.c), for the hosts whose DNS answer is blocked. */
    fun nativeOverrides(): String =
        HOSTS.mapNotNull { h -> resolve(h).override?.let { "$h=$it" } }.joinToString(",")

    /**
     * An HTTP(S) connection to [url]. Through the system's DNS when that works; to the DNS-over-HTTPS address
     * otherwise, with TLS still checked against the URL's own host name.
     */
    fun open(url: String): HttpURLConnection {
        val u = URL(url)
        val host = u.host
        val ip = if (u.protocol == "https" && host.endsWith("apple.com")) resolve(host).override else null
        if (ip == null) return u.openConnection() as HttpURLConnection
        val direct = URL(u.protocol, ip, u.port, u.file)
        val c = direct.openConnection() as HttpsURLConnection
        c.setRequestProperty("Host", host)
        c.sslSocketFactory = NamedSni(host, HttpsURLConnection.getDefaultSSLSocketFactory())
        val verifier = HttpsURLConnection.getDefaultHostnameVerifier()
        c.hostnameVerifier = javax.net.ssl.HostnameVerifier { _, session -> verifier.verify(host, session) }
        // A redirect would leave the pinned address: follow by hand (resolving the new host the same way).
        c.instanceFollowRedirects = false
        return c
    }

    /** open() with redirects followed (each hop resolved again), at most 5. */
    fun openFollowing(url: String, prepare: (HttpURLConnection) -> Unit = {}): HttpURLConnection {
        var target = url
        repeat(5) {
            val c = open(target)
            prepare(c)
            val code = c.responseCode
            if (code !in 300..399) return c
            val next = c.getHeaderField("Location") ?: return c
            c.disconnect()
            target = URL(URL(target), next).toString()
        }
        throw java.io.IOException("too many redirects from ${URL(url).host}")
    }

    /** Sends the real host name in SNI whatever address the socket was opened to. */
    private class NamedSni(private val host: String, private val d: SSLSocketFactory) : SSLSocketFactory() {
        private fun named(s: Socket): Socket {
            (s as? SSLSocket)?.let { ss ->
                val p = ss.sslParameters
                p.serverNames = listOf(SNIHostName(host))
                ss.sslParameters = p
            }
            return s
        }
        override fun getDefaultCipherSuites(): Array<String> = d.defaultCipherSuites
        override fun getSupportedCipherSuites(): Array<String> = d.supportedCipherSuites
        override fun createSocket(s: Socket, h: String, port: Int, autoClose: Boolean) = named(d.createSocket(s, host, port, autoClose))
        override fun createSocket(h: String, port: Int) = named(d.createSocket(h, port))
        override fun createSocket(h: String, port: Int, la: InetAddress, lp: Int) = named(d.createSocket(h, port, la, lp))
        override fun createSocket(h: InetAddress, port: Int) = named(d.createSocket(h, port))
        override fun createSocket(a: InetAddress, port: Int, la: InetAddress, lp: Int) = named(d.createSocket(a, port, la, lp))
    }
}
