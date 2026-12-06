# MiTahoe 0.1.0-alpha (EKSPERIMENTAL)

**macOS belum terbukti boot di perangkat dan akselerasi GPU belum berfungsi.** Rilis ini untuk menjalankan Diagnostics di Xiaomi Pad 6 dan melaporkan hasilnya.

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

## Verifikasi build
- Dibangun oleh GitHub Actions (NDK 27.2.12479018, AGP 8.7.3): `libmitahoe.so` ter-link dengan `--no-undefined`, hanya bergantung pada
  libc/libm/libdl/libz/liblog/libandroid, 42/42 fungsi JNI ada, segmen sejajar 16 KB.
- Uji emulasi instruksi Apple: 36 encoding dikenali, 21 tetangga tidak salah tangkap, 0 kegagalan.
- Ditandatangani kunci debug buatan CI: hapus versi sebelumnya sebelum memasang build baru.

## Yang diminta dari penguji Xiaomi Pad 6
Buka **Diagnostics → all**, lalu **Save report**, dan lampirkan JSON-nya (di `Android/data/com.mitahoe.vm/files/reports/`) ke issue.
