# Laporan benchmark

Terakhir diperbarui: 2026-12-07 · versi 0.2.0-alpha

**Belum ada angka**: belum ada pengujian di Xiaomi Pad 6. Angka tidak akan ditulis sebelum diukur di perangkat.

Alat ukur yang tersedia di aplikasi:
| Metrik | Sumber |
|---|---|
| FPS | Frame yang dipresentasikan swapchain per detik (HUD, Performance Monitor) |
| CPU | `/proc/self/stat` proses MiTahoe, dinormalisasi per core |
| Kecepatan JIT | Blok terjemahan per detik (`henge_vm_blocks`) |
| GPU host | GPU Manager → beban 64 MB fill + copy, diukur dengan timestamp GPU (GB/s) |
| GPU guest | `draws`, `dispatches`, `metal_translated`, `gpu_frames` dari pvg-vulkan (Diagnostics → GPU) |
| RAM | `ActivityManager.MemoryInfo` |
| Suhu | `/sys/class/thermal/thermal_zone*` yang boleh dibaca aplikasi |
| Emulasi instruksi | Jumlah instruksi per fitur yang dijalankan helper, termasuk akses LSE2 tak sejajar |
| Mode performa | Core tempat thread vCPU berjalan dan kapasitasnya (`perf` di statistik VM) |

Template hasil (isi dari laporan Diagnostics):

| Uji | Qualcomm | Turnip | Catatan |
|---|---|---|---|
| Vulkan fill GB/s | – | – | |
| Vulkan copy GB/s | – | – | |
| Suite `jit` (detik) | – | | |
| Waktu boot ke log kernel | – | | |

## Angka dari CI (bukan perangkat)

Ini bukan kinerja tablet; hanya waktu uji di runner GitHub (x86_64, lavapipe) agar regresi terlihat.

| Uji | Hasil |
|---|---|
| metal2vulkan: 1115 uji terjemahan AIR→SPIR-V | < 1 detik |
| pvg-vulkan: ~1900 uji unit | < 2 detik |
