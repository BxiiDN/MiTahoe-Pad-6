/*
 * MiTahoe: JNI bridge for com.mitahoe.vm.engine.NativeBridge (Kotlin object, @JvmStatic).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include <jni.h>

#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "henge-vm.h"
#include "mitahoe_hostemu.h"
#include "mitahoe_lse2.h"
#include "mitahoe_perf.h"
#include "qcow2.h"
#include "mitahoe_q2.h"
#include <fcntl.h>
#include <libgen.h>
#include <sys/stat.h>
#include "mitahoe_audio.h"
#include "virtio_snd.h"
#include "dns_proxy.h"
#include "net_slirp.h"
int mitahoe_net_built(void); /* port/src/host_stubs_android.c */
#include "mitahoe_native.h"
#include "vk/mt_vulkan.h"

#define TAG "MiTahoe"
#define FN(name) Java_com_mitahoe_vm_engine_NativeBridge_##name

void mitahoe_jit_set_size(size_t bytes);
extern void (*mitahoe_layer_retain)(const void *);
extern void (*mitahoe_layer_release)(const void *);

/* ---- stderr -> logcat and a ring the app can read ---------------------- */

#define RING_BYTES (256 * 1024)
static char ring[RING_BYTES];
static size_t ring_head; /* total bytes written */
static pthread_mutex_t ring_mu = PTHREAD_MUTEX_INITIALIZER;
static int log_fd = -1;

static void ring_put(const char *s, size_t n) {
    pthread_mutex_lock(&ring_mu);
    for (size_t i = 0; i < n; i++) ring[(ring_head + i) % RING_BYTES] = s[i];
    ring_head += n;
    pthread_mutex_unlock(&ring_mu);
    if (log_fd >= 0) (void)!write(log_fd, s, n);
}

static void *log_pump(void *arg) {
    int fd = (int)(intptr_t)arg;
    pthread_setname_np(pthread_self(), "log-pump");
    char buf[2048], line[2048];
    size_t ln = 0;
    for (;;) {
        ssize_t k = read(fd, buf, sizeof buf);
        if (k <= 0) {
            if (k < 0 && errno == EINTR) continue;
            break;
        }
        ring_put(buf, (size_t)k);
        for (ssize_t i = 0; i < k; i++) {
            if (buf[i] == '\n' || ln + 1 >= sizeof line) {
                line[ln] = 0;
                __android_log_write(ANDROID_LOG_INFO, TAG, line);
                ln = 0;
            } else {
                line[ln++] = buf[i];
            }
        }
    }
    return NULL;
}

static void win_acquire(const void *w) { ANativeWindow_acquire((ANativeWindow *)w); }
static void win_release(const void *w) { ANativeWindow_release((ANativeWindow *)w); }

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)vm;
    (void)reserved;
    signal(SIGPIPE, SIG_IGN); /* sockets: Linux has no SO_NOSIGPIPE */
    int p[2];
    if (pipe(p) == 0) {
        setvbuf(stderr, NULL, _IOLBF, 0);
        dup2(p[1], 2);
        close(p[1]);
        pthread_t t;
        pthread_create(&t, NULL, log_pump, (void *)(intptr_t)p[0]);
        pthread_detach(t);
    }
    mitahoe_layer_retain = win_acquire;
    mitahoe_layer_release = win_release;
    mitahoe_hostemu_init();
    return JNI_VERSION_1_6;
}

static jstring jstr_free(JNIEnv *env, char *s) {
    jstring r = (*env)->NewStringUTF(env, s ? s : "{}");
    free(s);
    return r;
}

static const char *cstr(JNIEnv *env, jstring s) { return s ? (*env)->GetStringUTFChars(env, s, NULL) : NULL; }
static void cstr_release(JNIEnv *env, jstring s, const char *c) { if (s && c) (*env)->ReleaseStringUTFChars(env, s, c); }

void mitahoe_crash_report_install(void);
void mitahoe_crash_report_fd(int fd);

/* The installer's process: stderr straight into a file (no pipe, no thread), so what Henge prints when the
   machine dies (host/vm.c on_ill: pc, registers, the translated code) is on disk before the process ends.
   A fatal-signal report is added (crash_report.c). */
JNIEXPORT void JNICALL FN(setStderrFile)(JNIEnv *env, jclass cls, jstring path) {
    (void)cls;
    const char *p = cstr(env, path);
    /* emptied, then opened for appending: the app adds lines to the same file ([heartbeat], [step]) */
    if (p) close(open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    int fd = p ? open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600) : -1;
    cstr_release(env, path, p);
    if (fd < 0) return;
    fflush(stderr);
    fflush(stdout);
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IOLBF, 0);
    dup2(fd, 2);
    dup2(fd, 1); /* idevicerestore and usbmuxd log to stdout */
    close(fd);
    mitahoe_crash_report_install();
}

JNIEXPORT void JNICALL FN(setLogFile)(JNIEnv *env, jclass cls, jstring path) {
    (void)cls;
    const char *p = cstr(env, path);
    if (log_fd >= 0) close(log_fd);
    log_fd = p ? open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600) : -1;
    cstr_release(env, path, p);
    /* A fatal signal's report straight into the file: the pipe behind stderr dies with the process. */
    mitahoe_crash_report_install();
    mitahoe_crash_report_fd(log_fd);
}

JNIEXPORT jstring JNICALL FN(logTail)(JNIEnv *env, jclass cls, jint max) {
    (void)cls;
    pthread_mutex_lock(&ring_mu);
    size_t have = ring_head < RING_BYTES ? ring_head : RING_BYTES;
    size_t n = (size_t)max < have ? (size_t)max : have;
    char *out = malloc(n + 1);
    for (size_t i = 0; out && i < n; i++) out[i] = ring[(ring_head - n + i) % RING_BYTES];
    pthread_mutex_unlock(&ring_mu);
    if (!out) return (*env)->NewStringUTF(env, "");
    out[n] = 0;
    for (size_t i = 0; i < n; i++) if ((unsigned char)out[i] >= 0x80 || (out[i] < 0x20 && out[i] != '\n')) out[i] = '?';
    return jstr_free(env, out);
}

/* ---- Probes and tests ---------------------------------------------------- */

JNIEXPORT jstring JNICALL FN(hostProbe)(JNIEnv *env, jclass cls) { (void)cls; return jstr_free(env, mitahoe_host_probe_json()); }

JNIEXPORT jstring JNICALL FN(vulkanProbe)(JNIEnv *env, jclass cls, jstring driver) {
    (void)cls;
    const char *d = cstr(env, driver);
    char *r = mt_vk_probe_json(d);
    cstr_release(env, driver, d);
    return jstr_free(env, r);
}

JNIEXPORT jstring JNICALL FN(vulkanBench)(JNIEnv *env, jclass cls, jstring driver) {
    (void)cls;
    const char *d = cstr(env, driver);
    char *r = mt_vk_transfer_bench_json(d);
    cstr_release(env, driver, d);
    return jstr_free(env, r);
}

JNIEXPORT jstring JNICALL FN(selfTest)(JNIEnv *env, jclass cls, jstring which) {
    (void)cls;
    const char *w = cstr(env, which);
    char *r = mitahoe_selftest_json(w);
    cstr_release(env, which, w);
    return jstr_free(env, r);
}

/* ---- Boot ROM ------------------------------------------------------------- */

JNIEXPORT jstring JNICALL FN(bootromUrl)(JNIEnv *env, jclass cls) { (void)cls; return (*env)->NewStringUTF(env, mitahoe_bootrom_url()); }
JNIEXPORT jlong JNICALL FN(bootromBlockOffset)(JNIEnv *env, jclass cls) { (void)env; (void)cls; return (jlong)mitahoe_bootrom_block_offset(); }
JNIEXPORT jint JNICALL FN(bootromBlockLength)(JNIEnv *env, jclass cls) { (void)env; (void)cls; return (jint)mitahoe_bootrom_block_length(); }

/* Returns the ROM bytes, or null if the block does not unpack to the genuine ROM. */
JNIEXPORT jbyteArray JNICALL FN(bootromUnpack)(JNIEnv *env, jclass cls, jbyteArray block) {
    (void)cls;
    jsize n = (*env)->GetArrayLength(env, block);
    jbyte *b = (*env)->GetByteArrayElements(env, block, NULL);
    uint32_t len = mitahoe_bootrom_length();
    uint8_t *rom = malloc(len);
    int rc = rom ? mitahoe_bootrom_unpack((const uint8_t *)b, (size_t)n, rom) : -1;
    (*env)->ReleaseByteArrayElements(env, block, b, JNI_ABORT);
    jbyteArray out = NULL;
    if (rc == 0) {
        out = (*env)->NewByteArray(env, (jsize)len);
        (*env)->SetByteArrayRegion(env, out, 0, (jsize)len, (const jbyte *)rom);
    }
    free(rom);
    return out;
}

JNIEXPORT jboolean JNICALL FN(bootromGenuine)(JNIEnv *env, jclass cls, jbyteArray rom) {
    (void)cls;
    jsize n = (*env)->GetArrayLength(env, rom);
    jbyte *b = (*env)->GetByteArrayElements(env, rom, NULL);
    int ok = mitahoe_bootrom_genuine((const uint8_t *)b, (size_t)n);
    (*env)->ReleaseByteArrayElements(env, rom, b, JNI_ABORT);
    return ok ? JNI_TRUE : JNI_FALSE;
}

/* ---- Disks ---------------------------------------------------------------- */

JNIEXPORT jstring JNICALL FN(diskCreate)(JNIEnv *env, jclass cls, jstring path, jlong bytes) {
    (void)cls;
    char err[512] = "";
    const char *p = cstr(env, path);
    int rc = mitahoe_disk_create_sparse(p, (uint64_t)bytes, err, sizeof err);
    cstr_release(env, path, p);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err);
}

JNIEXPORT jstring JNICALL FN(diskResize)(JNIEnv *env, jclass cls, jstring path, jlong bytes) {
    (void)cls;
    char err[512] = "";
    const char *p = cstr(env, path);
    int rc = mitahoe_disk_resize(p, (uint64_t)bytes, err, sizeof err);
    cstr_release(env, path, p);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err);
}

JNIEXPORT jlong JNICALL FN(diskAllocated)(JNIEnv *env, jclass cls, jstring path) {
    (void)cls;
    const char *p = cstr(env, path);
    int64_t r = mitahoe_disk_allocated(p);
    cstr_release(env, path, p);
    return (jlong)r;
}

JNIEXPORT jint JNICALL FN(makeAux)(JNIEnv *env, jclass cls, jstring path) {
    (void)cls;
    const char *p = cstr(env, path);
    int r = henge_make_aux(p);
    cstr_release(env, path, p);
    return r;
}

/* ---- The machine ---------------------------------------------------------- */

JNIEXPORT void JNICALL FN(setJitCacheMb)(JNIEnv *env, jclass cls, jint mb) {
    (void)env; (void)cls;
    mitahoe_jit_set_size((size_t)mb << 20);
}

JNIEXPORT void JNICALL FN(setDisplay)(JNIEnv *env, jclass cls, jint w, jint h, jint wmm, jint hmm) {
    (void)env; (void)cls;
    henge_vm_set_display((uint32_t)w, (uint32_t)h);
    if (wmm > 0 && hmm > 0) henge_vm_set_display_mm((uint32_t)wmm, (uint32_t)hmm);
}

JNIEXPORT jstring JNICALL FN(vmBoot)(JNIEnv *env, jclass cls, jstring rom, jstring disk, jstring aux, jlong ecid, jlong seed,
                                     jlong ram_mb, jint cpus) {
    (void)cls;
    char err[512] = "";
    const char *r = cstr(env, rom), *d = cstr(env, disk), *a = cstr(env, aux);
    int rc = henge_vm_boot(r, d, a, (uint64_t)ecid, (uint64_t)seed, (uint64_t)ram_mb, cpus, err, sizeof err);
    cstr_release(env, rom, r), cstr_release(env, disk, d), cstr_release(env, aux, a);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err[0] ? err : "start failed");
}

JNIEXPORT jstring JNICALL FN(vmInstall)(JNIEnv *env, jclass cls, jstring rom, jstring disk, jstring aux, jlong ecid,
                                        jstring ipsw, jstring workdir, jlong ram_mb, jint cpus) {
    (void)cls;
    char err[512] = "";
    const char *r = cstr(env, rom), *d = cstr(env, disk), *a = cstr(env, aux), *i = cstr(env, ipsw), *w = cstr(env, workdir);
    int rc = henge_vm_install(r, d, a, (uint64_t)ecid, i, w, (uint64_t)ram_mb, cpus, err, sizeof err);
    cstr_release(env, rom, r), cstr_release(env, disk, d), cstr_release(env, aux, a), cstr_release(env, ipsw, i),
        cstr_release(env, workdir, w);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err[0] ? err : "install failed to start");
}

JNIEXPORT jdoubleArray JNICALL FN(installProgress)(JNIEnv *env, jclass cls) {
    (void)cls;
    jdouble v[2] = {(jdouble)henge_install_step(), henge_install_progress()};
    jdoubleArray a = (*env)->NewDoubleArray(env, 2);
    (*env)->SetDoubleArrayRegion(env, a, 0, 2, v);
    return a;
}

JNIEXPORT jint JNICALL FN(vmState)(JNIEnv *env, jclass cls) { (void)env; (void)cls; return henge_vm_state(); }
JNIEXPORT jstring JNICALL FN(vmExitReason)(JNIEnv *env, jclass cls) { (void)cls; return (*env)->NewStringUTF(env, henge_vm_exit_reason()); }
JNIEXPORT void JNICALL FN(vmStop)(JNIEnv *env, jclass cls) { (void)env; (void)cls; henge_vm_stop(); }

JNIEXPORT jstring JNICALL FN(vmPause)(JNIEnv *env, jclass cls) {
    (void)cls;
    char err[256] = "";
    return henge_vm_pause(err, sizeof err) == 0 ? NULL : (*env)->NewStringUTF(env, err);
}
JNIEXPORT jint JNICALL FN(vmContinue)(JNIEnv *env, jclass cls) { (void)env; (void)cls; return henge_vm_continue(); }

JNIEXPORT jstring JNICALL FN(vmSuspend)(JNIEnv *env, jclass cls, jstring path, jstring ident) {
    (void)cls;
    char err[256] = "";
    const char *p = cstr(env, path), *i = cstr(env, ident);
    int rc = henge_vm_suspend(p, i, err, sizeof err);
    cstr_release(env, path, p), cstr_release(env, ident, i);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err);
}

JNIEXPORT jstring JNICALL FN(vmResume)(JNIEnv *env, jclass cls, jstring rom, jstring disk, jstring aux, jlong ecid, jlong seed,
                                       jlong ram_mb, jint cpus, jstring path, jstring ident) {
    (void)cls;
    char err[512] = "";
    const char *r = cstr(env, rom), *d = cstr(env, disk), *a = cstr(env, aux), *p = cstr(env, path), *i = cstr(env, ident);
    int rc = henge_vm_resume(r, d, a, (uint64_t)ecid, (uint64_t)seed, (uint64_t)ram_mb, cpus, p, i, err, sizeof err);
    cstr_release(env, rom, r), cstr_release(env, disk, d), cstr_release(env, aux, a), cstr_release(env, path, p),
        cstr_release(env, ident, i);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err);
}

static int display_describe(char *out, size_t cap);

/* Where each guest CPU is, for the boot watchdog: pc, exception level, the link and frame registers, SP, the last
   exception taken to EL1 (ELR, ESR, FAR), and whether it is off or halted. A snapshot read without stopping the
   CPUs (a few instructions old at most), under Henge's API lock. */
int henge_vm_cpu_snapshot(char *out, size_t cap);
JNIEXPORT jstring JNICALL FN(cpuState)(JNIEnv *env, jclass cls) {
    (void)cls;
    char *s = malloc(4096);
    henge_vm_cpu_snapshot(s, 4096);
    return jstr_free(env, s);
}

JNIEXPORT jstring JNICALL FN(vmStats)(JNIEnv *env, jclass cls) {
    (void)cls;
    MitahoePvgStats g;
    int have_gpu = mitahoe_pvg_stats(&g) == 0;
    uint64_t emu[MITAHOE_FEAT_COUNT];
    mitahoe_hostemu_counts(emu);
    char *s = malloc(4096);
    int n = snprintf(s, 4096,
                     "{\"state\":%d,\"cpus_on\":%d,\"blocks\":%llu,\"guest_el0\":%d,\"gpu\":{\"attached\":%s,\"backend_built\":%s,"
                     "\"submits\":%llu,\"draws\":%llu,\"dispatches\":%llu,\"shaders_compiled\":%llu,\"metal_translated\":%llu,"
                     "\"gpu_stamps\":%llu,\"device_lost\":%llu,\"gpu_frames\":%llu,\"irqs\":%llu,\"scanout_failures\":%llu,"
                     "\"driver_mmio\":{\"gfx_reads\":%llu,\"gfx_writes\":%llu,\"iosfc_reads\":%llu,\"iosfc_writes\":%llu,"
                     "\"first_access_ms\":%llu}},\"hostemu\":{",
                     henge_vm_state(), henge_vm_cpus_on(), (unsigned long long)henge_vm_blocks(), henge_vm_guest_el0(),
                     have_gpu ? "true" : "false", g.backend_built ? "true" : "false", (unsigned long long)g.submits,
                     (unsigned long long)g.draws, (unsigned long long)g.dispatches, (unsigned long long)g.shaders_compiled,
                     (unsigned long long)g.metal_translated, (unsigned long long)g.gpu_stamps, (unsigned long long)g.device_lost,
                     (unsigned long long)g.gpu_frames, (unsigned long long)g.irqs, (unsigned long long)g.scanout_failures,
                     (unsigned long long)g.gfx_reads, (unsigned long long)g.gfx_writes, (unsigned long long)g.iosfc_reads,
                     (unsigned long long)g.iosfc_writes, (unsigned long long)g.first_access_ms);
    for (int i = 0; i < MITAHOE_FEAT_COUNT; i++)
        n += snprintf(s + n, 4096 - (size_t)n, "%s\"%s\":%llu", i ? "," : "", mitahoe_hostemu_feature_name(i), (unsigned long long)emu[i]);
    /* Unaligned atomics inside 16 bytes the engine performed for the guest (LSE2). */
    n += snprintf(s + n, 4096 - (size_t)n, ",\"LSE2\":%llu},\"perf\":", (unsigned long long)mitahoe_lse2_fixups());
    n += mitahoe_perf_describe(s + n, 4096 - (size_t)n - 2);
    uint64_t dns_a = 0, dns_h = 0, dns_t = 0;
    hv_dns_proxy_stats(&dns_a, &dns_h, &dns_t);
    n += snprintf(s + n, 4096 - (size_t)n,
                  ",\"net\":{\"built\":%s,\"tx_frames\":%llu,\"rx_frames\":%llu,\"dns_answered\":%llu,\"dns_handed_back\":%llu,"
                  "\"dns_timed_out\":%llu},\"audio\":",
                  mitahoe_net_built() ? "true" : "false", (unsigned long long)hv_net_tx_frames, (unsigned long long)hv_net_rx_frames,
                  (unsigned long long)dns_a, (unsigned long long)dns_h, (unsigned long long)dns_t);
    n += mitahoe_audio_describe(s + n, 4096 - (size_t)n - 2);
    n += snprintf(s + n, 4096 - (size_t)n, ",\"display\":");
    n += display_describe(s + n, 4096 - (size_t)n - 2);
    snprintf(s + n, 4096 - (size_t)n, "}");
    return jstr_free(env, s);
}

/* A QCOW2 image (an open, readable descriptor; the caller closes it) to a raw sparse disk. null, or the reason. */
JNIEXPORT jstring JNICALL FN(diskQcow2ToRaw)(JNIEnv *env, jclass cls, jint fd, jstring out) {
    (void)cls;
    const char *o = (*env)->GetStringUTFChars(env, out, NULL);
    char err[256] = "";
    int rc = mitahoe_qcow2_to_raw(fd, o, err, sizeof err);
    (*env)->ReleaseStringUTFChars(env, out, o);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err);
}

/* A copy-on-write overlay at `path` over `backing` (a file name in the same folder, raw or QCOW2): the
   backing file stays as it is (a snapshot) and writes go to the overlay. null, or the reason. */
JNIEXPORT jstring JNICALL FN(diskOverlay)(JNIEnv *env, jclass cls, jstring jpath, jstring jbacking) {
    (void)cls;
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL), *backing = (*env)->GetStringUTFChars(env, jbacking, NULL);
    char err[256] = "", dir[1024], full[1536];
    snprintf(dir, sizeof dir, "%s", path);
    snprintf(full, sizeof full, "%s/%s", dirname(dir), backing);
    uint64_t size = 0;
    const char *fmt = "raw";
    int fd = open(full, O_RDONLY | O_CLOEXEC);
    if (fd < 0) snprintf(err, sizeof err, "Cannot open %s", full);
    else {
        if (mitahoe_q2_probe(fd)) {
            fmt = "qcow2";
            if (mitahoe_q2_stat(full, &size, NULL, NULL, NULL, 0) != 0) snprintf(err, sizeof err, "Cannot read %s", full);
        } else {
            struct stat st;
            if (fstat(fd, &st) == 0) size = (uint64_t)st.st_size;
        }
        close(fd);
    }
    if (!err[0] && size == 0) snprintf(err, sizeof err, "%s is empty", full);
    if (!err[0]) mitahoe_q2_create(path, size, backing, fmt, 16, err, sizeof err);
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    (*env)->ReleaseStringUTFChars(env, jbacking, backing);
    return err[0] ? (*env)->NewStringUTF(env, err) : NULL;
}

/* Writes what the overlays from `top` down to `base` hold into `base`. null, or the reason. */
JNIEXPORT jstring JNICALL FN(diskCommit)(JNIEnv *env, jclass cls, jstring jtop, jstring jbase) {
    (void)cls;
    const char *top = (*env)->GetStringUTFChars(env, jtop, NULL), *base = (*env)->GetStringUTFChars(env, jbase, NULL);
    char err[256] = "";
    int rc = mitahoe_q2_commit(top, base, NULL, err, sizeof err);
    (*env)->ReleaseStringUTFChars(env, jtop, top);
    (*env)->ReleaseStringUTFChars(env, jbase, base);
    return rc == 0 ? NULL : (*env)->NewStringUTF(env, err[0] ? err : "commit failed");
}

/* JSON: {"format":"qcow2"|"raw","size":..,"allocated_clusters":..,"cluster":..,"backing":".."} */
JNIEXPORT jstring JNICALL FN(diskInfo)(JNIEnv *env, jclass cls, jstring jpath) {
    (void)cls;
    const char *path = (*env)->GetStringUTFChars(env, jpath, NULL);
    char out[1400];
    uint64_t size = 0, alloc = 0;
    uint32_t cb = 0;
    char backing[1024] = "";
    if (mitahoe_q2_stat(path, &size, &alloc, &cb, backing, sizeof backing) == 0) {
        char e2[128];
        Q2 *w = mitahoe_q2_open(path, 0, e2, sizeof e2); /* can it run as a disk (v3, no internal snapshots)? */
        if (w) mitahoe_q2_close(w);
        snprintf(out, sizeof out, "{\"format\":\"qcow2\",\"size\":%llu,\"allocated_clusters\":%llu,\"cluster\":%u,\"backing\":\"%s\",\"writable\":%s}",
                 (unsigned long long)size, (unsigned long long)alloc, cb, backing, w ? "true" : "false");
    }
    else {
        struct stat st;
        if (stat(path, &st) == 0)
            snprintf(out, sizeof out, "{\"format\":\"raw\",\"size\":%lld,\"allocated_bytes\":%lld}", (long long)st.st_size,
                     (long long)st.st_blocks * 512);
        else snprintf(out, sizeof out, "{\"format\":\"missing\"}");
    }
    (*env)->ReleaseStringUTFChars(env, jpath, path);
    return (*env)->NewStringUTF(env, out);
}

/* [bytes done, disk size] of the QCOW2 conversion in progress. */
JNIEXPORT jlongArray JNICALL FN(diskQcow2Progress)(JNIEnv *env, jclass cls) {
    (void)cls;
    uint64_t d, t;
    mitahoe_qcow2_progress(&d, &t);
    jlong v[2] = {(jlong)d, (jlong)t};
    jlongArray a = (*env)->NewLongArray(env, 2);
    if (a) (*env)->SetLongArrayRegion(env, a, 0, 2, v);
    return a;
}

/* Before boot: whether the guest gets a microphone (an input stream on its sound device). */
JNIEXPORT void JNICALL FN(setAudioInput)(JNIEnv *env, jclass cls, jboolean on) { (void)env; (void)cls; hv_virtio_snd_set_input(on); }

/* Diagnostics: play a short tone (input false) or capture (input true) through AAudio, without a guest. */
JNIEXPORT jstring JNICALL FN(audioProbe)(JNIEnv *env, jclass cls, jboolean input, jint ms) {
    (void)cls;
    char buf[512];
    mitahoe_audio_probe(input, ms, buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}

char *mitahoe_gpu_selftest_json(const char *icd_path);
int mitahoe_dns_selftest(char *out, size_t cap);
int mitahoe_storage_selftest(const char *dir, char *out, size_t cap);

/* Diagnostics: one DNS query through the path the guest's queries take (Android's resolver). JSON. */
JNIEXPORT jstring JNICALL FN(dnsSelftest)(JNIEnv *env, jclass cls) {
    (void)cls;
    char buf[512];
    mitahoe_dns_selftest(buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}

/* Diagnostics: speed, sparseness and copy-on-write disks in `dir`. JSON. */
JNIEXPORT jstring JNICALL FN(storageSelftest)(JNIEnv *env, jclass cls, jstring dir) {
    (void)cls;
    const char *d = (*env)->GetStringUTFChars(env, dir, NULL);
    char buf[1024];
    mitahoe_storage_selftest(d, buf, sizeof buf);
    (*env)->ReleaseStringUTFChars(env, dir, d);
    return (*env)->NewStringUTF(env, buf);
}

/* Diagnostics: Metal shaders (hand-written AIR) -> SPIR-V -> this device's GPU, pixels and results checked, in a
   child process with the given Vulkan driver (null: the system's). JSON. Not while a Mac is running. */
JNIEXPORT jstring JNICALL FN(gpuSelftest)(JNIEnv *env, jclass cls, jstring icd) {
    (void)cls;
    const char *p = icd ? (*env)->GetStringUTFChars(env, icd, NULL) : NULL;
    char *r = mitahoe_gpu_selftest_json(p);
    if (p) (*env)->ReleaseStringUTFChars(env, icd, p);
    jstring s = (*env)->NewStringUTF(env, r);
    free(r);
    return s;
}

/* 0 powersave, 1 balanced, 2 performance: where the guest's CPU threads run and at what priority. */
JNIEXPORT void JNICALL FN(setPerfMode)(JNIEnv *env, jclass cls, jint mode) { (void)env; (void)cls; mitahoe_perf_set_mode(mode); }

/* ---- Input ---------------------------------------------------------------- */

JNIEXPORT void JNICALL FN(keyHid)(JNIEnv *env, jclass cls, jint usage, jboolean down) { (void)env; (void)cls; henge_vm_key_hid((uint8_t)usage, down); }
JNIEXPORT void JNICALL FN(key)(JNIEnv *env, jclass cls, jint code, jboolean down) { (void)env; (void)cls; henge_vm_key((uint16_t)code, down); }
JNIEXPORT void JNICALL FN(mouseMove)(JNIEnv *env, jclass cls, jint dx, jint dy) { (void)env; (void)cls; henge_vm_mouse_move(dx, dy); }
JNIEXPORT void JNICALL FN(mouseButton)(JNIEnv *env, jclass cls, jint b, jboolean down) { (void)env; (void)cls; henge_vm_mouse_button(b, down); }
JNIEXPORT void JNICALL FN(mouseScroll)(JNIEnv *env, jclass cls, jint dx, jint dy) { (void)env; (void)cls; henge_vm_mouse_scroll(dx, dy); }
JNIEXPORT void JNICALL FN(touch)(JNIEnv *env, jclass cls, jint finger, jint phase, jint x, jint y, jint ts) {
    (void)env; (void)cls;
    henge_vm_touch(finger, phase, x, y, (uint32_t)ts);
}
JNIEXPORT void JNICALL FN(touchFrame)(JNIEnv *env, jclass cls, jint ts) { (void)env; (void)cls; henge_vm_touch_frame((uint32_t)ts); }
JNIEXPORT void JNICALL FN(touchButton)(JNIEnv *env, jclass cls, jboolean down) { (void)env; (void)cls; henge_vm_touch_button(down); }

JNIEXPORT void JNICALL FN(clipboardSet)(JNIEnv *env, jclass cls, jstring text) {
    (void)cls;
    const char *t = cstr(env, text);
    if (t) henge_share_set_clipboard(t);
    cstr_release(env, text, t);
}
JNIEXPORT jstring JNICALL FN(clipboardTake)(JNIEnv *env, jclass cls) {
    (void)cls;
    char *t = henge_share_take_clipboard();
    if (!t) return NULL;
    return jstr_free(env, t);
}
JNIEXPORT void JNICALL FN(shareFolder)(JNIEnv *env, jclass cls, jstring folder, jstring sock) {
    (void)cls;
    const char *f = cstr(env, folder), *s = cstr(env, sock);
    henge_vm_share(f, s, NULL);
    cstr_release(env, folder, f), cstr_release(env, sock, s);
}

/* ---- GPU environment -------------------------------------------------------
   Read by pvg-vulkan and metal2vulkan when the machine's GPU starts:
   MITAHOE_VK_ICD          the Vulkan driver to load (empty: the system's libvulkan.so)
   METAL2VULKAN_LLVM_DIS   the AIR bitcode disassembler (packaged as libllvmdis.so)
   TMPDIR                  where the translator writes intermediates (Android's default is not writable) */
JNIEXPORT void JNICALL FN(setGpuEnv)(JNIEnv *env, jclass cls, jstring icd, jstring llvm_dis, jstring spirv_val, jstring tmp) {
    (void)cls;
    const char *i = cstr(env, icd), *l = cstr(env, llvm_dis), *v = cstr(env, spirv_val), *t = cstr(env, tmp);
    if (i && *i) setenv("MITAHOE_VK_ICD", i, 1); else unsetenv("MITAHOE_VK_ICD");
    if (l && *l) setenv("METAL2VULKAN_LLVM_DIS", l, 1);
    /* The bundled validator: every SPIR-V module is checked before a driver sees it. */
    if (v && *v) setenv("METAL2VULKAN_SPIRV_VAL", v, 1);
    if (t && *t) setenv("TMPDIR", t, 1);
    cstr_release(env, icd, i), cstr_release(env, llvm_dis, l), cstr_release(env, spirv_val, v), cstr_release(env, tmp, t);
}

/* ---- Display: the Mac's screen on the app's Surface -------------------------------
 * Three ways, tried in order, the first that works is kept:
 *  1. a Vulkan swapchain through the system driver (Qualcomm). Its Vulkan 1.1 is too old for the guest GPU
 *     engine but has VK_KHR_swapchain, which is all a presenter needs;
 *  2. a Vulkan swapchain through the chosen driver (an imported Turnip built with Android WSI);
 *  3. ANativeWindow_lock: a copy into the window's buffer by the CPU, which every Android device has.
 *     The bundled Turnip is built headless (no VK_KHR_swapchain, no AHardwareBuffer), so before 0.3.6 the
 *     presenter failed and nothing was shown.
 * A GPU frame that has not changed is not presented again. Frames are counted by source: the guest GPU's scanout
 * (WindowServer, through pvg-vulkan) or the boot framebuffer (iBoot and the kernel, before the GPU driver). */

static pthread_t present_thread;
static atomic_int present_run;
static ANativeWindow *present_window;
static char present_driver[512];
static atomic_int present_hz = 60;
static atomic_uint_fast64_t presented, presented_gpu, presented_boot, present_skipped;
static char present_error[256];
static char present_path[48] = "none";

static int cpu_present(ANativeWindow *win, const uint8_t *bgra, int w, int h, int stride) {
    static int gw, gh;
    if (gw != w || gh != h) {
        if (ANativeWindow_setBuffersGeometry(win, w, h, WINDOW_FORMAT_RGBA_8888) != 0) return -1;
        gw = w, gh = h;
    }
    ANativeWindow_Buffer b;
    if (ANativeWindow_lock(win, &b, NULL) != 0) return -1;
    int rows = h < b.height ? h : b.height, cols = w < b.width ? w : b.width;
    for (int y = 0; y < rows; y++) {
        const uint32_t *src = (const uint32_t *)(bgra + (size_t)y * (size_t)stride);
        uint32_t *dst = (uint32_t *)b.bits + (size_t)y * (size_t)b.stride;
        for (int x = 0; x < cols; x++) { /* BGRA to RGBA: swap bytes 0 and 2 */
            uint32_t v = src[x];
            dst[x] = (v & 0xff00ff00u) | (v & 0xffu) << 16 | (v >> 16 & 0xffu);
        }
    }
    return ANativeWindow_unlockAndPost(win);
}

/* A fingerprint of a frame: every 4th row, every word (about a quarter of the pixels, under a millisecond for
   1920x1200). A progress bar or a line of text changes it; an unchanged boot screen does not. */
static uint64_t frame_hash(const uint8_t *px, int w, int h, int stride) {
    uint64_t x = 0x9e3779b97f4a7c15ull ^ (uint64_t)w << 32 ^ (uint64_t)h;
    for (int y = 0; y < h; y += 4) {
        const uint64_t *row = (const uint64_t *)(px + (size_t)y * (size_t)stride);
        for (int i = 0; i < w / 2; i++) x = (x ^ row[i]) * 0x100000001b3ull;
    }
    return x;
}

static void *present_main(void *arg) {
    (void)arg;
    pthread_setname_np(pthread_self(), "display");
    char err[256] = "", err2[256] = "";
    MtVkPresenter *p = mt_vk_presenter_create(NULL, present_window, 1, err, sizeof err);
    if (p) snprintf(present_path, sizeof present_path, "vulkan (system driver)");
    if (!p && present_driver[0]) {
        p = mt_vk_presenter_create(present_driver, present_window, 1, err2, sizeof err2);
        if (p) snprintf(present_path, sizeof present_path, "vulkan (chosen driver)");
    }
    if (!p) {
        snprintf(present_path, sizeof present_path, "cpu (ANativeWindow)");
        snprintf(present_error, sizeof present_error, "Vulkan presenter: %s%s%s; using the CPU copy", err, err2[0] ? " / " : "", err2);
        for (char *c = present_error; *c; c++) if (*c == '"' || *c == '\\' || *c < 0x20) *c = '\''; /* it goes into JSON */
        fprintf(stderr, "mitahoe: display: %s\n", present_error);
    } else {
        present_error[0] = 0;
    }
    fprintf(stderr, "mitahoe: display: presenting with %s\n", present_path);
    uint8_t *packed = NULL;
    size_t packed_cap = 0;
    uint64_t last_gpu = 0, last_hash = 0;
    int shown_once = 0;
    while (atomic_load(&present_run)) {
        uint64_t gpu = henge_vm_gpu_frames();
        if (gpu && gpu == last_gpu) { /* the guest GPU drew nothing new */
            atomic_fetch_add(&present_skipped, 1);
        } else {
            const uint8_t *px = NULL;
            int w = 0, h = 0, stride = 0;
            /* the guest GPU's newest scanout once it has drawn; before that iBoot's and the kernel's framebuffer */
            if (henge_vm_boot_display(&px, &w, &h, &stride) == 0 && w > 0 && h > 0) {
                int ok;
                if (!gpu) { /* the boot framebuffer: only when it changed (or the window is new) */
                    uint64_t hsh = frame_hash(px, w, h, stride);
                    if (shown_once && hsh == last_hash) {
                        atomic_fetch_add(&present_skipped, 1);
                        henge_vm_free_display(px);
                        struct timespec ts = {0, 33 * 1000 * 1000}; /* look again at 30 Hz */
                        nanosleep(&ts, NULL);
                        continue;
                    }
                    last_hash = hsh;
                }
                if (p) {
                    const uint8_t *src = px;
                    if (stride != w * 4) {
                        size_t need = (size_t)w * (size_t)h * 4;
                        if (need > packed_cap) { free(packed); packed = malloc(need); packed_cap = packed ? need : 0; }
                        if (packed) {
                            for (int y = 0; y < h; y++) memcpy(packed + (size_t)y * w * 4, px + (size_t)y * stride, (size_t)w * 4);
                            src = packed;
                        }
                    }
                    ok = src && mt_vk_presenter_present_bgra(p, src, (uint32_t)w, (uint32_t)h) == 0;
                } else {
                    ok = cpu_present(present_window, px, w, h, stride) == 0;
                }
                if (ok) {
                    shown_once = 1;
                    atomic_fetch_add(&presented, 1);
                    atomic_fetch_add(gpu ? &presented_gpu : &presented_boot, 1);
                    last_gpu = gpu;
                }
                henge_vm_free_display(px);
            }
        }
        int hz = atomic_load(&present_hz);
        struct timespec ts = {0, 1000000000L / (hz > 0 ? hz : 60)};
        nanosleep(&ts, NULL);
    }
    free(packed);
    if (p) mt_vk_presenter_destroy(p);
    return NULL;
}

/* The display's half of the stats: how frames reach the Android Surface. */
static int display_describe(char *out, size_t cap) {
    return snprintf(out, cap,
                    "{\"path\":\"%s\",\"surface_frames\":%llu,\"surface_frames_gpu\":%llu,\"surface_frames_boot\":%llu,"
                    "\"unchanged_skipped\":%llu,\"error\":\"%s\"}",
                    present_path, (unsigned long long)atomic_load(&presented), (unsigned long long)atomic_load(&presented_gpu),
                    (unsigned long long)atomic_load(&presented_boot), (unsigned long long)atomic_load(&present_skipped),
                    present_error);
}

JNIEXPORT void JNICALL FN(setSurface)(JNIEnv *env, jclass cls, jobject surface, jstring driver, jint hz) {
    (void)cls;
    if (atomic_exchange(&present_run, 0)) pthread_join(present_thread, NULL);
    if (present_window) { ANativeWindow_release(present_window); present_window = NULL; }
    if (!surface) return;
    present_window = ANativeWindow_fromSurface(env, surface);
    if (!present_window) return;
    const char *d = cstr(env, driver);
    snprintf(present_driver, sizeof present_driver, "%s", d ? d : "");
    cstr_release(env, driver, d);
    atomic_store(&present_hz, hz);
    atomic_store(&present_run, 1);
    pthread_create(&present_thread, NULL, present_main, NULL);
}

JNIEXPORT jlong JNICALL FN(framesPresented)(JNIEnv *env, jclass cls) { (void)env; (void)cls; return (jlong)atomic_load(&presented); }
JNIEXPORT jstring JNICALL FN(displayError)(JNIEnv *env, jclass cls) { (void)cls; return (*env)->NewStringUTF(env, present_error); }
