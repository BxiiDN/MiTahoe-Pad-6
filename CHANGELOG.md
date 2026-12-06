# Changelog

## 0.2.0-alpha — 2026-12-07 (pre-release eksperimental)
### GPU
- Perintah Metal guest kini **dieksekusi**: perangkat PVG diganti pvg-vulkan (medfa12) dengan penerjemah AIR→SPIR-V metal2vulkan
  (`native/pvg_medfa.c`). Opcode yang tidak didukung ditolak eksplisit; tidak ada lagi perintah yang "diselesaikan" tanpa dieksekusi.
- `hv_pvg_lite_frame`/`snapshot`/`gpu_frames` dari scanout nyata; penghitung `draws`, `dispatches`, `metal_translated`, `gpu_frames`.
- Mesa Turnip (25.1.x, Vulkan 1.3, KGSL) dibangun headless oleh CI dan dibundel sebagai driver default; driver Qualcomm dan impor
  manual tetap tersedia. `llvm-dis` untuk Android dibundel (dipakai metal2vulkan).
- Uji GPU di CI (lavapipe): metal2vulkan, pvg-vulkan, fixture AIR buatan tangan (segitiga, warna konstan, quad bertekstur, kernel
  compute) yang diterjemahkan dan divalidasi, uji engine dengan readback piksel. Lihat [docs/GPU.md](docs/GPU.md).
### CPU
- LSE2: atomik dan acquire/release tak sejajar di dalam 16 byte dijalankan secara atomik (sebelumnya alignment fault di guest);
  `ID_AA64MMFR2.AT` diiklankan. Uji host di semua offset + 4 thread.
- Mode performa (hemat daya / seimbang / performa) kini benar-benar menempatkan thread vCPU di cluster A55 atau A77 dan mengatur
  prioritasnya; hemat daya membatasi layar ke 30 Hz.
### Penyimpanan
- Impor QCOW2 (v2/v3, cluster terkompresi zlib dan cluster nol) menjadi disk raw sparse; uji host dengan citra buatan.
### Aplikasi
- Installer berjalan di prosesnya sendiri dan berakhir setelah selesai: tidak perlu menutup aplikasi sebelum boot.
- Diagnostics menampilkan penghitung LSE2 dan mode performa.
### CI dan distribusi
- Satu run per ref; signing dengan kunci rilis dari secret (tidak ada kunci di repositori), verifikasi `apksigner` dan SHA-256.
### Belum
- Bukti di Xiaomi Pad 6 (boot macOS, GPU di Adreno 650, FPS). Jaringan (libslirp), audio (AAudio), snapshot copy-on-write.

## 0.1.0-alpha — 2026-12-06 (pre-release eksperimental)
### Ditambahkan
- Port engine Henge (JIT ARM64→ARM64, MMU, perangkat vmapple, snapshot, shared folder, installer) ke Android NDK.
- Lapisan kompatibilitas Mach/Darwin → bionic; region JIT W^X memfd; skala timer 19,2→24 MHz; pembersihan D-cache untuk A55.
- Emulasi fitur CPU Apple yang tidak ada di Snapdragon 870 (FlagM, FlagM2, JSCVT, FCMA, FRINTTS, SHA3, SHA512, FHM; SB, DSB nXS,
  LDAPUR/STLUR) + uji host.
- Stack restore Apple untuk Android dengan klien HTTPS mbedtls.
- BootROM dari server Apple (LZFSE/LZVN, SHA-256).
- Backend PVG Vulkan (protokol + penghitung), probe/benchmark Vulkan, presenter swapchain; driver Qualcomm atau Turnip impor.
- Aplikasi Kotlin/Compose: 10 menu, foreground service, unduhan IPSW resume/verifikasi, katalog Apple, disk sparse, backup/restore,
  input sentuh (trackpad/mouse), keyboard, mouse fisik, clipboard.
- Self-test Henge di perangkat (fork per suite).
- CI GitHub Actions, dokumentasi.
### Belum
- Terjemahan Metal→Vulkan (akselerasi GPU guest), jaringan, audio, backend KVM, QCOW2.
