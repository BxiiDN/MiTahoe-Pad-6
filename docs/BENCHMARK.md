# Laporan benchmark

**Belum ada angka**: belum ada pengujian di Xiaomi Pad 6. Angka tidak akan ditulis sebelum diukur di perangkat.

Alat ukur yang tersedia di aplikasi:
| Metrik | Sumber |
|---|---|
| FPS | Frame yang dipresentasikan swapchain per detik (HUD, Performance Monitor) |
| CPU | `/proc/self/stat` proses MiTahoe, dinormalisasi per core |
| Kecepatan JIT | Blok terjemahan per detik (`henge_vm_blocks`) |
| GPU host | GPU Manager → beban 64 MB fill + copy, diukur dengan timestamp GPU (GB/s) |
| GPU guest | Penghitung command buffer Metal yang dieksekusi di Adreno vs yang belum diterjemahkan |
| RAM | `ActivityManager.MemoryInfo` |
| Suhu | `/sys/class/thermal/thermal_zone*` yang boleh dibaca aplikasi |
| Emulasi instruksi | Jumlah instruksi per fitur yang dijalankan helper |

Template hasil (isi dari laporan Diagnostics):

| Uji | Qualcomm | Turnip | Catatan |
|---|---|---|---|
| Vulkan fill GB/s | – | – | |
| Vulkan copy GB/s | – | – | |
| Suite `jit` (detik) | – | | |
| Waktu boot ke log kernel | – | | |
