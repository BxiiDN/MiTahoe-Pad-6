# Laporan kompatibilitas

Terakhir diperbarui: 2026-12-06 · versi 0.1.0-alpha

**Belum ada pengujian di Xiaomi Pad 6 asli.** Pengembangan dilakukan di lingkungan cloud tanpa perangkat, tanpa Android SDK/NDK
(kompilasi silang terhadap header bionic). Tabel ini hanya mencatat apa yang terbukti dan bagaimana.

| Tahap uji (permintaan §11) | Hasil | Bukti |
|---|---|---|
| Build APK ARM64 | **Belum diverifikasi** | Proyek Gradle + CMake + workflow CI tersedia; belum pernah dijalankan |
| Kompilasi native ke aarch64-linux-android | **Lulus** (kompilasi silang, clang, header bionic) | Seluruh engine, port, native, stack restore, test: 0 error, 0 warning engine; link `.so` tanpa simbol hilang selain libc/libandroid/liblog/libz/libzip |
| Emulasi instruksi Apple (host x86) | **Lulus** | `port/tests/test_hostemu.c`: 36 encoding LLVM dikenali, 21 tetangga tidak salah tangkap, uji nilai FJCVTZS/FCMLA/FCADD/SHA3/FRINT/FMLAL/flag |
| Native engine initialization | Belum diuji | — |
| CPU dan SMP, RAM dan MMU | Belum diuji | Suite Henge siap di Diagnostics (fork, native vs JIT) |
| Virtual storage | Belum diuji | — |
| GPU Vulkan host | Belum diuji | Probe + benchmark transfer bertimestamp tersedia |
| Virtual GPU guest | **Tidak berfungsi** | Terjemahan Metal→Vulkan belum diimplementasikan |
| Boot firmware / kernel macOS | Belum diuji | — |
| Instalasi macOS Tahoe | Belum diuji | — |
| Setup Assistant, Desktop, Finder, Safari | **Tidak mungkin saat ini** | Butuh GPU guest |
| Metal hardware acceleration | **Tidak** | — |
| Audio, jaringan | **Belum di-port** | Link NIC dimatikan; tidak ada pemutar AAudio |
| Touchscreen, keyboard, mouse | Belum diuji | Diimplementasikan |
| Suspend/resume, stabilitas 60 menit, persistensi | Belum diuji | — |

Bila Anda menjalankan Diagnostics di Pad 6, simpan laporannya (Save report) dan lampirkan di issue — tabel ini diperbarui dari situ.
