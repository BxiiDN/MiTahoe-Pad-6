package com.mitahoe.vm.service

import android.content.Context
import com.mitahoe.vm.engine.NativeBridge
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.Locale

/**
 * Where a boot has got to, from what the host can see. macOS's own log is not reachable from outside the
 * machine (boot-args such as -v or serial=3 come from the guest's NVRAM under its boot policy), so progress is read
 * off the engine's counters, each of which only moves when the guest does the thing it names:
 *
 *   translated blocks        the CPUs run guest code at all (iBoot, then the kernel)
 *   guest at EL0             user space: launchd and what it starts
 *   network frames out       configd/mDNSResponder bring the network up
 *   GPU driver MMIO          macOS's AppleParavirtGPU kext reached the paravirtual GPU
 *   GPU interrupts           the device answered the driver
 *   Metal submits / draws    something (WindowServer first) renders with Metal
 *   guest-GPU scanouts       WindowServer's frames reach the display controller
 *   frames on the Surface    those frames were shown on the tablet
 *
 * The first time each moves is a milestone, logged with its time. A heartbeat every 15 s records the counters, the
 * busiest host threads and memory. A watchdog notes when the guest runs no new code for 60 s while it is meant
 * to be running, with each CPU's pc, EL and last exception: the place a boot is stuck.
 */
class BootMonitor(private val context: Context, private val log: File) {
    private val started = System.currentTimeMillis()
    private val seen = LinkedHashMap<String, Double>()
    private val cpu = HealthLog.ThreadCpu()
    private var lastBeat = 0L
    private var lastBlocks = -1L
    private var lastProgressAt = System.currentTimeMillis()
    private var watchdogSaid = false
    var lastRunning: JSONObject? = null
        private set

    private fun t() = (System.currentTimeMillis() - started) / 1000.0
    private fun line(s: String) = runCatching { log.appendText(s + "\n") }

    private fun milestone(name: String, cond: Boolean) {
        if (cond && name !in seen) {
            seen[name] = t()
            line("[milestone] %.1f s: %s".format(Locale.US, t(), name))
        }
    }

    fun milestones(): JSONArray = JSONArray(seen.map { (k, v) -> JSONObject().put("name", k).put("s", v) })

    /** Called every 500 ms while the machine exists. */
    fun tick(paused: Boolean) {
        val j = runCatching { JSONObject(NativeBridge.vmStats()) }.getOrNull() ?: return
        val g = j.optJSONObject("gpu") ?: JSONObject()
        val mmio = g.optJSONObject("driver_mmio") ?: JSONObject()
        val net = j.optJSONObject("net") ?: JSONObject()
        val disp = j.optJSONObject("display") ?: JSONObject()
        val blocks = j.optLong("blocks")
        milestone("guest code runs (blocks translated)", blocks > 0)
        milestone("user space: a CPU at EL0 (launchd and its children)", j.optInt("guest_el0") != 0)
        milestone("network: the guest sent its first frame", net.optLong("tx_frames") > 0)
        milestone("network: DNS answered for the guest", net.optLong("dns_answered") > 0)
        milestone("GPU: macOS's driver reached the device (MMIO)",
            mmio.optLong("gfx_reads") + mmio.optLong("gfx_writes") + mmio.optLong("iosfc_reads") + mmio.optLong("iosfc_writes") > 0)
        milestone("GPU: first interrupt to the guest driver", g.optLong("irqs") > 0)
        milestone("GPU: first Metal submit (WindowServer or another client)", g.optLong("submits") > 0)
        milestone("GPU: first Metal draw executed on Vulkan", g.optLong("draws") > 0)
        milestone("GPU: first guest-GPU scanout (WindowServer frame)", g.optLong("gpu_frames") > 0)
        milestone("display: first guest-GPU frame on the Android Surface", disp.optLong("surface_frames_gpu") > 0)
        if (!paused) lastRunning = j.put("at_s", t()).put("milestones", milestones())

        val now = System.currentTimeMillis()
        if (blocks != lastBlocks) { lastBlocks = blocks; lastProgressAt = now; watchdogSaid = false }
        // A guest idle in WFI still translates the odd block (timers, interrupts); 60 s of none is a stall.
        if (!paused && !watchdogSaid && now - lastProgressAt > 60_000 && blocks > 0) {
            watchdogSaid = true
            line("[watchdog] %.1f s: no new guest code for 60 s (blocks %d); CPUs: %s".format(Locale.US, t(), blocks,
                NativeBridge.cpuState()))
        }
        if (now - lastBeat >= 15_000) {
            lastBeat = now
            line("[heartbeat] %.0f s%s · blocks %d · EL0 %d · net %d/%d frames, DNS %d · GPU MMIO %d/%d gfx %d/%d iosfc, irqs %d, submits %d, draws %d, scanouts %d · surface %d gpu / %d boot (%s) · %s · %s".format(
                Locale.US, t(), if (paused) " (paused)" else "", blocks, j.optInt("guest_el0"),
                net.optLong("tx_frames"), net.optLong("rx_frames"), net.optLong("dns_answered"),
                mmio.optLong("gfx_reads"), mmio.optLong("gfx_writes"), mmio.optLong("iosfc_reads"), mmio.optLong("iosfc_writes"),
                g.optLong("irqs"), g.optLong("submits"), g.optLong("draws"), g.optLong("gpu_frames"),
                disp.optLong("surface_frames_gpu"), disp.optLong("surface_frames_boot"), disp.optString("path"),
                cpu.busiest(4).first, ProcessHealth.memoryLine(context)))
            line("[cpus] ${NativeBridge.cpuState()}")
        }
    }
}
