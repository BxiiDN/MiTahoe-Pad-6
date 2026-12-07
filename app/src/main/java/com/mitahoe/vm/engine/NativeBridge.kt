package com.mitahoe.vm.engine

import android.view.Surface

/**
 * The native engine (libmitahoe.so): Henge's virtual Mac ported to Android, plus
 * MiTahoe's host services. Every function here is implemented in
 * app/src/main/cpp/native/jni_bridge.c.
 */
object NativeBridge {
    init {
        System.loadLibrary("mitahoe")
    }

    // Logs
    @JvmStatic external fun setLogFile(path: String?)
    @JvmStatic external fun logTail(maxBytes: Int): String
    /** stderr (Henge's log and crash reports) straight into this file; the installer's process uses it. */
    @JvmStatic external fun setStderrFile(path: String)
    /** Each guest CPU's pc, EL, lr, fp, sp, ELR/ESR/FAR_EL1, off and halted: JSON array (empty when no Mac runs). */
    @JvmStatic external fun cpuState(): String

    // Probes and tests (JSON)
    @JvmStatic external fun hostProbe(): String
    @JvmStatic external fun vulkanProbe(driverPath: String?): String
    @JvmStatic external fun vulkanBench(driverPath: String?): String
    @JvmStatic external fun selfTest(which: String): String

    // Boot ROM: downloaded from Apple by the app, unpacked and checked here
    @JvmStatic external fun bootromUrl(): String
    @JvmStatic external fun bootromBlockOffset(): Long
    @JvmStatic external fun bootromBlockLength(): Int
    @JvmStatic external fun bootromUnpack(block: ByteArray): ByteArray?
    @JvmStatic external fun bootromGenuine(rom: ByteArray): Boolean

    // Disks (null on success, else the reason)
    @JvmStatic external fun diskCreate(path: String, bytes: Long): String?
    @JvmStatic external fun diskResize(path: String, bytes: Long): String?
    @JvmStatic external fun diskAllocated(path: String): Long
    /** QCOW2 (open descriptor) to a raw sparse disk at [out]; null, or why not. */
    @JvmStatic external fun diskQcow2ToRaw(fd: Int, out: String): String?
    /** A copy-on-write overlay [path] over [backing] (a file name in the same folder). null, or why not. */
    @JvmStatic external fun diskOverlay(path: String, backing: String): String?
    /** Writes the overlays from [top] down into [base]. null, or why not. */
    @JvmStatic external fun diskCommit(top: String, base: String): String?
    /** JSON: format (qcow2/raw), size, allocated, backing. */
    @JvmStatic external fun diskInfo(path: String): String
    /** [bytes done, disk size] of the QCOW2 conversion in progress. */
    @JvmStatic external fun diskQcow2Progress(): LongArray
    @JvmStatic external fun makeAux(path: String): Int

    // The machine
    @JvmStatic external fun setJitCacheMb(mb: Int)
    @JvmStatic external fun setDisplay(width: Int, height: Int, widthMm: Int, heightMm: Int)
    @JvmStatic external fun vmBoot(rom: String, disk: String, aux: String, ecid: Long, seed: Long, ramMb: Long, cpus: Int): String?
    @JvmStatic external fun vmInstall(rom: String, disk: String, aux: String, ecid: Long, ipsw: String, workDir: String, ramMb: Long, cpus: Int): String?
    @JvmStatic external fun installProgress(): DoubleArray
    @JvmStatic external fun vmState(): Int
    @JvmStatic external fun vmExitReason(): String
    @JvmStatic external fun vmStop()
    @JvmStatic external fun vmPause(): String?
    @JvmStatic external fun vmContinue(): Int
    @JvmStatic external fun vmSuspend(path: String, ident: String): String?
    @JvmStatic external fun vmResume(rom: String, disk: String, aux: String, ecid: Long, seed: Long, ramMb: Long, cpus: Int, path: String, ident: String): String?
    @JvmStatic external fun vmStats(): String

    // Input
    @JvmStatic external fun key(linuxCode: Int, down: Boolean)
    @JvmStatic external fun keyHid(usage: Int, down: Boolean)
    @JvmStatic external fun mouseMove(dx: Int, dy: Int)
    @JvmStatic external fun mouseButton(button: Int, down: Boolean)
    @JvmStatic external fun mouseScroll(dx: Int, dy: Int)
    @JvmStatic external fun touch(finger: Int, phase: Int, x: Int, y: Int, tsMs: Int)
    @JvmStatic external fun touchFrame(tsMs: Int)
    @JvmStatic external fun touchButton(down: Boolean)

    // Sharing
    @JvmStatic external fun clipboardSet(text: String)
    @JvmStatic external fun clipboardTake(): String?
    @JvmStatic external fun shareFolder(folder: String, socketPath: String)

    // GPU: driver to load, AIR disassembler, translator's temporary directory (read when the machine's GPU starts)
    /** Diagnostics: AIR -> SPIR-V -> this GPU (triangle pixels, compute result), with driver [icd] (null: system). JSON. */
    @JvmStatic external fun gpuSelftest(icd: String?): String
    /** Diagnostics: a DNS query through the guest's path (Android's resolver). JSON. */
    @JvmStatic external fun dnsSelftest(): String
    /** Diagnostics: disk speed, sparse files and copy-on-write overlays in [dir]. JSON. */
    @JvmStatic external fun storageSelftest(dir: String): String
    /** Before boot: whether the guest's sound device has a microphone input. */
    @JvmStatic external fun setAudioInput(on: Boolean)
    /** Diagnostics: AAudio speaker (input=false) or microphone (true) for [ms]; JSON. */
    @JvmStatic external fun audioProbe(input: Boolean, ms: Int): String
    /** 0 powersave (little cores), 1 balanced (big cores), 2 performance (big cores, highest priority). */
    @JvmStatic external fun setPerfMode(mode: Int)
    @JvmStatic external fun setGpuEnv(icdPath: String?, llvmDisPath: String?, spirvValPath: String?, tmpDir: String?)

    // Display (Vulkan swapchain on the Surface)
    @JvmStatic external fun setSurface(surface: Surface?, driverPath: String?, refreshHz: Int)
    @JvmStatic external fun framesPresented(): Long
    @JvmStatic external fun displayError(): String

    /** henge-vm.c's states. */
    object State {
        const val IDLE = 0
        const val RUNNING = 1
        const val STOPPED = 2
        const val STARTING = 3
        const val PAUSED = 4
    }
}
