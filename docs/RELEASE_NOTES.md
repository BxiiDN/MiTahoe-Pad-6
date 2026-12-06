# MiTahoe 0.2.0-alpha (EKSPERIMENTAL)

**macOS belum terbukti boot di perangkat, dan akselerasi GPU belum terbukti di Adreno 650.** Rilis ini untuk menjalankan
Diagnostics di Xiaomi Pad 6 dan melaporkan hasilnya. Semua yang tertulis "lulus" di bawah lulus di CI (runner x86_64 dan
Vulkan perangkat lunak lavapipe), bukan di tablet.

## Yang baru
- **Perintah Metal guest dieksekusi** lewat pvg-vulkan + metal2vulkan (AIR→SPIR-V), tidak lagi diselesaikan tanpa dieksekusi.
  Lihat [GPU.md](GPU.md).
- **Mesa Turnip** (mesa-25.1.9, Vulkan 1.3, KGSL) dibundel sebagai driver default; driver Qualcomm dan impor manual tetap ada.
- **LSE2**: atomik tak sejajar di dalam 16 byte dijalankan secara atomik, tidak lagi alignment fault di guest.
- **Mode performa** menempatkan thread vCPU di core A55 atau A77 dan mengatur prioritas; hemat daya membatasi layar ke 30 Hz.
- **Impor QCOW2** ke disk raw sparse.
- Installer berjalan di prosesnya sendiri: tidak perlu menutup aplikasi sebelum boot.

## Hasil uji (CI)
| Uji | Hasil |
|---|---|
| metal2vulkan (AIR→SPIR-V) | 1115 lulus, 0 gagal |
| pvg-vulkan unit | 1902 lulus, 0 gagal, 5 dilewati dengan alasan tertulis |
| Fixture AIR buatan tangan → SPIR-V valid | 5/5 |
| Engine di lavapipe: draw dengan readback piksel | 10/10 |
| Engine di lavapipe: compute dengan hasil diketahui | 16/16 (6 butuh capture privat, diabaikan) |
| Emulasi instruksi Apple, LSE2, QCOW2, mode performa (host) | lulus |

## Pembaruan tanpa uninstall
APK ditandatangani dengan kunci rilis bila secret `MITAHOE_KEYSTORE_B64`, `MITAHOE_KEYSTORE_PASSWORD`, `MITAHOE_KEY_ALIAS`,
`MITAHOE_KEY_PASSWORD` diset di repositori (Settings → Secrets → Actions). Tanpa itu, CI memakai kunci debug sementara dan
memperbarui dari build lain perlu uninstall dulu. Tanda tangan dan SHA-256 dicetak di log build dan disertakan sebagai
`signature.txt` dan `MiTahoe-arm64-v8a.apk.sha256`.

## Yang diminta dari penguji Xiaomi Pad 6
1. Buka **Diagnostics → all**, lalu **Save report**, dan lampirkan JSON-nya (di `Android/data/com.mitahoe.vm/files/reports/`) ke issue.
2. Bila Anda mencoba boot: catat di **Diagnostics → GPU** nilai `metal_translated`, `gpu_frames` dan `device_lost`, dan simpan logcat
   (`adb logcat -s MiTahoe hengevm pvg mesa`).
