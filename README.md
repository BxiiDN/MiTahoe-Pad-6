<p align="center"><img src="docs/assets/icon.png" width="128" alt="MiTahoe"></p>

# MiTahoe

**Mesin virtual untuk macOS Tahoe 26 ARM64 asli di Android**, dengan target utama **Xiaomi Pad 6** (Snapdragon 870, Adreno 650, 8 GB).
Gratis, open source (GPL-2.0-or-later), tanpa iklan, akun, langganan, root, cloud, maupun Mac.

> **Status: ALPHA eksperimental.** Engine CPU, installer, dan aplikasi sudah dibangun dan dikompilasi silang untuk Android ARM64,
> tetapi **belum ada bukti di perangkat asli** bahwa macOS berhasil boot. Jalur GPU Metal→Vulkan (pvg-vulkan + metal2vulkan) kini
> mengeksekusi perintah Metal dan lulus uji di CI pada Vulkan perangkat lunak (lavapipe), tetapi **belum terbukti di Adreno 650**. Lihat [COMPATIBILITY](docs/COMPATIBILITY.md) dan [KNOWN_ISSUES](docs/KNOWN_ISSUES.md).
> Klaim di repositori ini hanya yang sudah benar-benar diuji; sisanya ditandai jelas.

## Apa yang sudah ada

| Bagian | Isi | Status |
|---|---|---|
| CPU engine | JIT ARM64→ARM64 + MMU perangkat lunak + perangkat vmapple dari [Henge](https://github.com/Leviidev/Henge), di-port ke Android NDK | Terkompilasi untuk `aarch64-linux-android`; belum diuji di perangkat |
| Fitur CPU Apple yang tidak ada di SD870 | FlagM, FlagM2, JSCVT, FCMA, FRINTTS, SHA3, SHA512, FHM diemulasikan; SB, DSB nXS, LDAPUR/STLUR ditulis ulang; LSE2 (atomik tak sejajar dalam 16 byte) | Lulus uji host (decoder vs encoding LLVM + semantik; LSE2 semua offset, 4 thread) |
| JIT di Android | memfd dual-mapping W^X, DC CVAU sebelum IC IVAU (Cortex-A55 IDC=0), timer 19,2→24 MHz | Terkompilasi; diuji via self-test di perangkat |
| Instalasi tanpa Mac | idevicerestore, libirecovery, usbmuxd, libtatsu, libplist, libzip + klien HTTPS mbedtls | Terkompilasi; belum diuji |
| BootROM | Diambil dari server Apple (1 Range request), didekompresi LZFSE/LZVN, dicek SHA-256 | Diimplementasikan |
| GPU | Perangkat PVG (driver `AppleParavirtGPU` macOS) → [pvg-vulkan + metal2vulkan](docs/GPU.md) (AIR→SPIR-V, render/compute/blit) → Vulkan; Mesa Turnip bawaan atau driver Qualcomm | Lulus uji CI di lavapipe (draw + compute + readback piksel); **belum diuji di Adreno 650** |
| Tampilan | Swapchain Vulkan di `ANativeWindow`, framebuffer boot iBoot/kernel | Diimplementasikan |
| KVM | Dideteksi; Xiaomi Pad 6 stok tidak mengizinkannya (EL2 milik hypervisor Qualcomm) | JIT dipakai |
| Jaringan | NAT virtual libslirp 4.9.1 (dibangun CI untuk Android), DNS guest lewat resolver Android | Terkompilasi; belum diuji dengan macOS |
| Audio | AAudio: speaker dan mikrofon (stream input virtio-snd) | Terkompilasi; probe di Diagnostics |
| Penyimpanan | Disk raw sparse atau QCOW2 langsung, snapshot copy-on-write, ukuran bebas | Lulus CI (uji model + `qemu-img check`) |
| Diagnostics | Run All Diagnostics + Export Report: CPU, JIT, MMU, SMP, LSE2, Vulkan, Metal/GPU, installer, input, audio, jaringan, penyimpanan | Terkompilasi; menunggu laporan dari tablet |
| Aplikasi | Kotlin + Jetpack Compose, foreground service, unduhan IPSW resume/verifikasi, instalasi otomatis atau manual, impor QCOW2, mode performa | APK dibangun CI; belum diuji di perangkat |

## Mulai cepat
1. Pasang `MiTahoe-arm64-v8a.apk` dari [Releases](../../releases) (alpha) atau artefak GitHub Actions.
2. **Diagnostics** → **Run All Diagnostics**, lalu **Export Report** dan kirimkan file JSON-nya (tersimpan juga di Download/MiTahoe).
3. **Download macOS** → Tahoe dari katalog Apple → **Create Virtual Machine** (profil Pad 6) → **Install macOS**.

Detail: [INSTALL](docs/INSTALL.md) · Build: [BUILDING](docs/BUILDING.md) · Arsitektur: [ARCHITECTURE](docs/ARCHITECTURE.md) ·
GPU: [GPU](docs/GPU.md) · Audit referensi: [AUDIT](docs/AUDIT.md) · Benchmark: [BENCHMARK](docs/BENCHMARK.md) · [CHANGELOG](CHANGELOG.md)

## Hukum dan Apple
MiTahoe tidak berisi perangkat lunak Apple. macOS dan BootROM mesin virtual diunduh pengguna langsung dari server Apple.
Lisensi macOS dari Apple membatasi perangkat tempat macOS boleh dijalankan; keputusan itu ada pada pengguna.

## Lisensi
Kode MiTahoe dan Henge: GPL-2.0-or-later. Karena APK juga memuat metal2vulkan (LGPL-3.0-or-later) dan pvg-vulkan
(GPL-2.0-or-later), distribusi gabungannya efektif **GPL-3.0-or-later**. Mesa Turnip: MIT. Komponen pihak ketiga mempertahankan lisensinya masing-masing — lihat `third_party/*/UPSTREAM` dan [AUDIT](docs/AUDIT.md).
