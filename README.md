<p align="center"><img src="docs/assets/icon.png" width="128" alt="MiTahoe"></p>

# MiTahoe

**Mesin virtual untuk macOS Tahoe 26 ARM64 asli di Android**, dengan target utama **Xiaomi Pad 6** (Snapdragon 870, Adreno 650, 8 GB).
Gratis, open source (GPL-2.0-or-later), tanpa iklan, akun, langganan, root, cloud, maupun Mac.

> **Status: ALPHA eksperimental.** Engine CPU, installer, dan aplikasi sudah dibangun dan dikompilasi silang untuk Android ARM64,
> tetapi **belum ada bukti di perangkat asli** bahwa macOS berhasil boot, dan **akselerasi GPU Metal→Vulkan belum diimplementasikan**,
> sehingga desktop macOS belum bisa tampil. Lihat [COMPATIBILITY](docs/COMPATIBILITY.md) dan [KNOWN_ISSUES](docs/KNOWN_ISSUES.md).
> Klaim di repositori ini hanya yang sudah benar-benar diuji; sisanya ditandai jelas.

## Apa yang sudah ada

| Bagian | Isi | Status |
|---|---|---|
| CPU engine | JIT ARM64→ARM64 + MMU perangkat lunak + perangkat vmapple dari [Henge](https://github.com/Leviidev/Henge), di-port ke Android NDK | Terkompilasi untuk `aarch64-linux-android`; belum diuji di perangkat |
| Fitur CPU Apple yang tidak ada di SD870 | FlagM, FlagM2, JSCVT, FCMA, FRINTTS, SHA3, SHA512, FHM diemulasikan; SB, DSB nXS, LDAPUR/STLUR ditulis ulang | Lulus uji host (decoder vs encoding LLVM + semantik) |
| JIT di Android | memfd dual-mapping W^X, DC CVAU sebelum IC IVAU (Cortex-A55 IDC=0), timer 19,2→24 MHz | Terkompilasi; diuji via self-test di perangkat |
| Instalasi tanpa Mac | idevicerestore, libirecovery, usbmuxd, libtatsu, libplist, libzip + klien HTTPS mbedtls | Terkompilasi; belum diuji |
| BootROM | Diambil dari server Apple (1 Range request), didekompresi LZFSE/LZVN, dicek SHA-256 | Diimplementasikan |
| GPU | Perangkat PVG (driver `AppleParavirtGPU` macOS) → backend Vulkan; driver Qualcomm atau Mesa Turnip | **Protokol saja. Terjemahan Metal→Vulkan belum ada** |
| Tampilan | Swapchain Vulkan di `ANativeWindow`, framebuffer boot iBoot/kernel | Diimplementasikan |
| KVM | Dideteksi; Xiaomi Pad 6 stok tidak mengizinkannya (EL2 milik hypervisor Qualcomm) | JIT dipakai |
| Aplikasi | Kotlin + Jetpack Compose, 10 menu, foreground service, unduhan IPSW resume/verifikasi | Belum dikompilasi (lihat di bawah) |

## Mulai cepat
1. Pasang `MiTahoe-arm64-v8a.apk` dari [Releases](../../releases) (alpha) atau artefak GitHub Actions.
2. **Diagnostics** → jalankan *all*: suite uji instruksi Henge (native vs JIT) di tablet Anda. Kirimkan laporannya (Save report) bila ada yang gagal.
3. **Download macOS** → Tahoe dari katalog Apple → **Create Virtual Machine** (profil Pad 6) → **Install macOS**.

Detail: [INSTALL](docs/INSTALL.md) · Build: [BUILDING](docs/BUILDING.md) · Arsitektur: [ARCHITECTURE](docs/ARCHITECTURE.md) ·
Audit referensi: [AUDIT](docs/AUDIT.md) · Benchmark: [BENCHMARK](docs/BENCHMARK.md) · [CHANGELOG](CHANGELOG.md)

## Hukum dan Apple
MiTahoe tidak berisi perangkat lunak Apple. macOS dan BootROM mesin virtual diunduh pengguna langsung dari server Apple.
Lisensi macOS dari Apple membatasi perangkat tempat macOS boleh dijalankan; keputusan itu ada pada pengguna.

## Lisensi
GPL-2.0-or-later (mengikuti Henge). Komponen pihak ketiga mempertahankan lisensinya masing-masing — lihat `third_party/*/UPSTREAM` dan [AUDIT](docs/AUDIT.md).
