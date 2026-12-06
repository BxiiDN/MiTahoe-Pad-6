# GPU guest: Metal macOS → Vulkan Android

Terakhir diperbarui: 2026-12-07 · versi 0.3.0-alpha

Dokumen ini menjelaskan jalur GPU MiTahoe, apa yang sudah teruji, dan apa yang **belum** terbukti.
Ringkasnya: perintah Metal dari guest kini **dieksekusi** di Vulkan, bukan lagi "diselesaikan tanpa dieksekusi".
Namun **belum ada bukti di Adreno 650** bahwa desktop macOS tergambar lewat jalur ini. Uji di CI memakai lavapipe
(Vulkan perangkat lunak), bukan GPU tablet, dan itu bukan bukti akselerasi GPU guest.

## Jalur

```
macOS (driver AppleParavirtGPU)
  │  MMIO 0x4000 (gfx) + IOSurface window, IRQ
  ▼
pvg_medfa.c  ── host_ops: baca/tulis RAM guest, walk MMU, IRQ ke GICv3, MMIO Henge
  ▼
pvg-vulkan (Rust, medfa12)  ── perangkat PVG lengkap: antrean perintah, decoder Metal
  │   render / compute / blit encoder, pipeline, tekstur, buffer, sampler, sinkronisasi, BC
  │   cache shader, umur resource, scanout BGRA8, kursor
  ├── metal2vulkan (Rust, medfa12): AIR (bitcode LLVM di metallib guest) → llvm-dis → SPIR-V native
  ▼
Vulkan ≥ 1.2: Mesa Turnip (bawaan, Vulkan 1.3, KGSL) atau driver Qualcomm sistem
  ▼
scanout → hv_pvg_lite_frame/snapshot → presenter swapchain (loader Vulkan Android) → Surface
```

- `third_party/medfa12/` berisi `metal2vulkan` dan `pvg-vulkan` dari
  [medfa12/apple-silicon-anyos-project](https://github.com/medfa12/apple-silicon-anyos-project) commit `59fd73a`
  (lihat `UPSTREAM`). Pohon QEMU, korpus validasi LFS, dan `.gitattributes` dibuang; selain itu kode upstream utuh,
  kecuali gerbang `compile_error!` yang kini juga mengizinkan `target_os = "android"`, loader ICD langsung
  (`engine/android_entry.rs`), dan fungsi C `pvg_vulkan_mitahoe_counters`.
- `app/src/main/cpp/native/pvg_medfa.c` menggantikan `pvg_vulkan.c` lama (yang menyelesaikan opcode Metal 0x37, 0x43, 0x45
  tanpa mengeksekusinya). Semua perintah kini masuk decoder pvg-vulkan; perintah yang tidak didukung ditolak secara eksplisit
  dan dicatat oleh pvg-vulkan, bukan dianggap selesai.
- `hv_pvg_lite_frame`, `hv_pvg_lite_snapshot`, `hv_pvg_lite_gpu_frames` diimplementasikan di atas scanout pvg-vulkan.
- Penghitung di Diagnostics → GPU berasal dari pvg-vulkan: `draws`, `dispatches`, `metal_translated` (= draw + dispatch yang
  benar-benar dieksekusi di Vulkan), `gpu_frames` (scanout yang berhasil), `device_lost`, `shaders_compiled`.
  Kartu "Akselerasi terukur" hanya menyatakan GPU guest aktif bila `metal_translated > 0` **dan** `gpu_frames > 0`.

## Driver

| Driver | Vulkan | Peran |
|---|---|---|
| Mesa Turnip (bawaan, `libvulkan_freedreno.so`) | 1.3 | Default. Dibangun headless (tanpa platform window) dari tag `mesa-25.1.x` oleh CI; hanya bergantung pada libc/libm/libdl/liblog. |
| Qualcomm (sistem) | biasanya 1.1 di Pad 6 | Alternatif. pvg-vulkan butuh ≥ 1.2 (buffer device address); bila kurang, aplikasi memperingatkan. |
| Impor manual | — | `.so` ICD pilihan pengguna. |

Presentasi ke layar selalu lewat loader Vulkan sistem Android (swapchain `ANativeWindow`); Turnip hanya menjalankan kerja GPU guest.

## Lisensi

`metal2vulkan` LGPL-3.0-or-later, `pvg-vulkan` GPL-2.0-or-later, Henge GPL-2.0-or-later, Mesa MIT.
Gabungan yang didistribusikan dalam APK karenanya efektif **GPL-3.0-or-later**. Kode sumber lengkap ada di repositori ini.

## Uji otomatis (CI, job "GPU tests")

| Uji | Isi | Hasil terakhir |
|---|---|---|
| metal2vulkan unit | Terjemahan AIR→SPIR-V, divalidasi `spirv-val` | 1115 lulus, 0 gagal |
| pvg-vulkan unit | Decoder protokol, format piksel, encoder render/compute/blit, sinkronisasi | 1904 lulus, 0 gagal, 3 dilewati (lihat bawah) |
| Fixture AIR buatan tangan (`tests/gpu/air/*.ll`) | AIR ditulis langsung (tanpa compiler Metal Apple), dirakit `llvm-as`, diterjemahkan metal2vulkan, divalidasi `spirv-val --target-env vulkan1.2` | 5/5 entry point valid: `render_tri` (vertex), `render_frag` (fragment), `textured_quad` (vertex + fragment, sampling tekstur), `float_mul4_add3` (kernel) |
| Engine pvg-vulkan di perangkat Vulkan (lavapipe) | Gambar segitiga, batch draw, scissor, sampling tekstur dari RAM guest, compute dengan hasil yang diketahui, readback piksel | Lihat COMPATIBILITY.md untuk run terbaru |

Tiga uji pvg-vulkan dilewati dengan alasan tertulis di workflow:
`the_cursor_bound_matches_the_sprite_size_qemu_will_allocate` membaca `ui/cursor.c` QEMU (tidak disertakan);
`a_texture_the_graphics_rail_samples_is_not_refused_by_the_compute_one` dan
`a_byte_copy_destination_is_the_texel_every_other_table_agrees_it_is` adalah uji tabel yang usang di upstream
(jalur compute kini menerima format sRGB yang uji itu anggap ditolak; format 0x3f disimpan sebagai BGRA8 tetapi tidak punya kelas
sampling, sehingga sampling-nya ditolak secara eksplisit, bukan salah baca).

Uji engine yang tidak bisa menjangkau perangkat Vulkan dulu "lulus" diam-diam; kini job gagal bila itu terjadi.

## Self-test GPU di tablet (Diagnostics)

`pvg-vulkan/src/mitahoe_selftest.rs` menjalankan, tanpa macOS, di proses anak per driver (Turnip dan Qualcomm):
AIR buatan tangan (`tests/gpu/air`) → metal2vulkan → SPIR-V → engine pvg-vulkan → GPU perangkat. Lulus hanya bila
(1) ketiga shader diterjemahkan, (2) segitiga penuh 64×64 menghasilkan warna shader di 9 titik sampel (readback piksel), dan
(3) kernel compute menghasilkan `x*4+3` yang benar untuk 8 nilai. Kode yang sama diuji di CI (lavapipe), jadi kegagalan di
tablet menunjuk ke driver/perangkat, bukan ke langkah ujinya.

## Mode tampilan

Host mengatur mode yang diiklankan ke macOS (`mitahoe_display.rs`, `pvg_vulkan_mitahoe_set_modes`): resolusi mesin lebih
dulu, lalu 1280×800, 1440×900, 1680×1050, 1920×1200, 2560×1600, 2880×1800, 1920×1080, 2560×1440, dengan panel 237×148 mm
(Pad 6). macOS dapat berganti resolusi saat berjalan; scanout dan presentasi mengikuti ukuran permukaan.

## Yang belum terbukti

- Eksekusi di **Adreno 650** (Turnip atau Qualcomm): belum ada perangkat di CI. Bukti yang dibutuhkan: `metal_translated > 0`
  dan `gpu_frames > 0` di Diagnostics saat macOS berjalan, plus logcat tanpa `device_lost`.
- WindowServer/Desktop macOS tergambar lewat jalur ini: belum diuji (macOS belum di-boot di perangkat).
- Kinerja (FPS) di Pad 6: belum diukur.
