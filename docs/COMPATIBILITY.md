# Laporan kompatibilitas

Terakhir diperbarui: 2026-12-07 · versi 0.3.0-alpha

**Belum ada pengujian di Xiaomi Pad 6 asli.** APK dibangun oleh GitHub Actions (NDK 27.2, AGP 8.7); pengembangan tanpa perangkat.
Tabel ini hanya mencatat apa yang terbukti dan bagaimana.

| Tahap uji (permintaan §11) | Hasil | Bukti |
|---|---|---|
| Build APK ARM64 | **Lulus** | GitHub Actions run 47704874352 (commit 11f0743): `libmitahoe.so` 13 MB (engine + pvg-vulkan/metal2vulkan Rust) ter-link `--no-undefined`, hanya bergantung libc/libm/libdl/libz/liblog/libandroid; `libvulkan_freedreno.so` 10 MB, `libllvmdis.so` 3,4 MB; tanda tangan v2 terverifikasi `apksigner`; SHA-256 `28f1557d…6b743` |
| Kompilasi native ke aarch64-linux-android | **Lulus** (kompilasi silang, clang, header bionic) | Seluruh engine, port, native, stack restore, test: 0 error, 0 warning engine; link `.so` tanpa simbol hilang selain libc/libandroid/liblog/libz/libzip |
| LSE2 (atomik tak sejajar dalam 16 byte) | **Lulus di host** | `port/tests/test_lse2.c`: 292 cek di semua offset, 4 thread × 100 000 LDADDAL tanpa kehilangan |
| Impor QCOW2 | **Lulus di host** | `native/tests/test_qcow2.c`: v2/v3, cluster 4 KB/64 KB, terkompresi, nol; hasil identik byte-per-byte, lubang tetap lubang |
| Emulasi instruksi Apple (host x86, juga di CI) | **Lulus** | `port/tests/test_hostemu.c`: 36 encoding LLVM dikenali, 21 tetangga tidak salah tangkap, uji nilai FJCVTZS/FCMLA/FCADD/SHA3/FRINT/FMLAL/flag |
| Native engine initialization | Belum diuji | — |
| CPU dan SMP, RAM dan MMU | Belum diuji | Suite Henge siap di Diagnostics (fork, native vs JIT) |
| Virtual storage | Belum diuji | — |
| GPU Vulkan host | Belum diuji | Probe + benchmark transfer bertimestamp tersedia |
| Terjemahan Metal (AIR→SPIR-V) | **Lulus di CI** | metal2vulkan 1115 uji; 5 entry point AIR buatan tangan → SPIR-V valid (`spirv-val`, Vulkan 1.2) |
| Eksekusi perintah Metal di Vulkan (perangkat lunak, lavapipe) | **Lulus di CI** | pvg-vulkan 1902 uji unit; uji engine 10/10 draw (segitiga, batch, scissor, quad bertekstur dari RAM guest, readback piksel) dan 16/16 compute (hasil diketahui), 0 dilewati karena tidak ada Vulkan |
| Virtual GPU guest di Adreno 650 | **Belum diuji** | Butuh perangkat; bukti = `metal_translated` dan `gpu_frames` > 0 di Diagnostics |
| Mesa Turnip untuk Android | **Terbangun** | `libvulkan_freedreno.so` dari mesa-25.1.9, hanya bergantung libc/libm/libdl/liblog/libz; belum dijalankan di Adreno |
| Boot firmware / kernel macOS | Belum diuji | — |
| Instalasi macOS Tahoe | Belum diuji | — |
| Setup Assistant, Desktop, Finder, Safari | Belum diuji | Butuh boot macOS di perangkat |
| Metal hardware acceleration | **Belum terbukti** | Jalur ada dan teruji di lavapipe; belum di GPU tablet |
| Jaringan (NAT libslirp, DNS lewat resolver Android) | **Terkompilasi**; framing DNS lulus uji host | libslirp 4.9.1 + GLib dibangun CI untuk Android; belum diuji dengan macOS |
| Audio speaker dan mikrofon (AAudio) | **Terkompilasi** | Probe AAudio ada di Diagnostics; belum diuji dengan macOS |
| QCOW2 langsung, snapshot copy-on-write | **Lulus CI** | `test_q2` terhadap model + `qemu-img check` (tanpa error) dan `qemu-img compare` (identik) |
| Suite engine di ARM asli (runner GitHub ubuntu-24.04-arm, Linux, bukan Android) | **9 dari 10 lulus** | classify, operands, jit_region, jit, mem, mmu, lse2 (level guest, dua mode), smp (4 CPU guest, tanpa update hilang), dt_fixup lulus; **exc crash** (penyebab belum diketahui; lihat KNOWN_ISSUES) |
| Bug JIT yang ditemukan uji LSE2 | **Diperbaiki** | Akses acquire/release tak sejajar membuat vCPU berputar selamanya di refill TLB (bug Henge upstream); kini ke helper |
| Touchscreen, keyboard, mouse | Belum diuji | Diimplementasikan |
| Suspend/resume, stabilitas 60 menit, persistensi | Belum diuji | — |

Bila Anda menjalankan Diagnostics di Pad 6, simpan laporannya (Save report) dan lampirkan di issue — tabel ini diperbarui dari situ.
