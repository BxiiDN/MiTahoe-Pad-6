# MiTahoe 0.3.0-alpha (EKSPERIMENTAL)

**macOS belum terbukti boot di perangkat, dan akselerasi GPU belum terbukti di Adreno 650.** Rilis ini untuk menjalankan
**Diagnostics → Run All Diagnostics** di Xiaomi Pad 6 lalu **Export Report**. Semua yang tertulis "lulus" di bawah lulus di CI
(runner x86_64, runner arm64 Linux, dan Vulkan perangkat lunak lavapipe), bukan di tablet.

## Yang baru
- **Jaringan**: NAT virtual libslirp; DNS guest lewat resolver Android.
- **Audio**: speaker dan mikrofon lewat AAudio.
- **Penyimpanan**: QCOW2 langsung, snapshot copy-on-write (instan), ukuran disk bebas.
- **GPU**: self-test di tablet (Metal/AIR → SPIR-V → GPU, piksel dan hasil compute dicek) untuk Turnip dan Qualcomm; mode
  tampilan 16:10; macOS bisa ganti resolusi saat berjalan.
- **CPU**: FCMLA/FCADD half-precision dibulatkan sekali; uji LSE2 dan SMP di level guest.
- **Instalasi otomatis** (unduh Tahoe terbaru lalu pasang) atau manual (pilih IPSW).
- **Diagnostics**: satu tombol untuk semua uji; satu tombol untuk mengekspor laporan.
- Suspend ke file ditolak saat GPU aktif (belum ada format simpan GPU); Pause di memori tetap ada.

## Hasil uji (CI)
| Uji | Hasil |
|---|---|
| metal2vulkan (AIR→SPIR-V) | 1115 lulus, 0 gagal |
| pvg-vulkan unit (termasuk self-test GPU di lavapipe dan mode tampilan) | 1904 lulus, 0 gagal, 5 dilewati dengan alasan tertulis |
| Engine pvg-vulkan di lavapipe: draw dengan readback piksel / compute | 10/10, 16/16 (6 butuh capture privat) |
| Fixture AIR buatan tangan → SPIR-V valid | 5/5 |
| QCOW2 + snapshot (model + `qemu-img check`/`compare`) | lulus, tanpa error |
| Emulasi instruksi, FP16 FMA, LSE2 (host), DNS framing, impor QCOW2, mode performa | lulus |
| Suite engine di mesin ARM asli (arm64 Linux): classify, operands, jit_region, jit, mem, mmu, lse2, smp, dt_fixup | 9/10 lulus; `exc` crash (diselidiki) |

## Signing
APK ditandatangani dengan kunci rilis bila secret `MITAHOE_KEYSTORE_B64`, `MITAHOE_KEYSTORE_PASSWORD`, `MITAHOE_KEY_ALIAS`,
`MITAHOE_KEY_PASSWORD` diset di repositori (Settings → Secrets and variables → Actions). Sesi pengembangan ini tidak punya
akses untuk menyetel secret, jadi build saat ini memakai kunci debug sementara: memasang build berikutnya perlu uninstall
dulu (data mesin virtual ikut terhapus — backup dulu). Tanda tangan dan SHA-256 ada di log build dan artefak.

## Yang diminta dari penguji Xiaomi Pad 6
Buka **Diagnostics → Run All Diagnostics** (beberapa menit), lalu **Export Report** dan kirim file JSON-nya.
