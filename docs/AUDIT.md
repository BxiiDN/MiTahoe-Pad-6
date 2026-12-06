# Audit repositori referensi

Diaudit pada Desember 2026 dari salinan `git clone --depth 1`. Pertanyaan utamanya: komponen mana yang benar-benar bisa berjalan
di **Android ARM64 tanpa root, tanpa KVM**, di Snapdragon 870?

| Repositori | Bahasa / lisensi | Cara menjalankan macOS | Butuh | Dipakai di MiTahoe |
|---|---|---|---|---|
| **Leviidev/Henge** (commit `7b55730`) | C (+ Swift UI iOS), GPL-2.0-or-later | JIT ARM64→ARM64 sendiri, MMU perangkat lunak, model mesin vmapple Apple, install dari IPSW lewat protokol restore Apple | Hanya memori JIT; tidak butuh hypervisor | **Ya — basis engine CPU, perangkat, installer** (vendored di `third_party/henge`) |
| **steelbrain/reims-vgpu** | Rust, GPL-2.0-or-later atau LGPL-3.0-or-later | QEMU + firmware Ambrosia; vGPU dengan kext guest sendiri + `metal2vulkan` | KVM (atau TCG di x86), `/dev/udmabuf`, Linux desktop | **Desain** (Metal→Vulkan, zero-copy); kode belum karena butuh kext guest & KVM/udmabuf |
| **medfa12/apple-silicon-anyos-project** | Rust/C, GPL-2.0 | QEMU + KVM yang dimodifikasi (hypercall Apple, GIC, adaptasi frekuensi timer); GPU lewat driver `AppleParavirtGPU` bawaan macOS, AIR → SPIR-V → Vulkan | KVM ARM (divalidasi di Google Axion `c4a-metal`) | **Rencana backend GPU**: guest tanpa kext — protokol yang sama dengan `pvg_lite.c` Henge |
| **qemu/qemu** | C, GPL-2.0 | Mesin `vmapple` (hanya HVF di Mac) | HVF/KVM; TCG tidak mendukung vmapple | **Semantik instruksi** (`target/arm/tcg`: crypto, vec, vfp, a64.decode) untuk emulasi fitur CPU yang tak ada di SD870 |
| **Mesa3D/mesa** | C, MIT | — | — | **Turnip** sebagai driver Vulkan opsional (dimuat langsung sebagai ICD dari file pengguna); tidak di-vendor |

## Kesimpulan arsitektur
1. **CPU:** KVM tidak tersedia di Pad 6 stok (kernel berjalan di EL1 di bawah hypervisor Qualcomm; `/dev/kvm` tidak ada).
   Satu-satunya referensi yang menjalankan macOS **tanpa hypervisor** adalah Henge → dipakai dan di-port.
2. **Installer tanpa Mac:** stack restore Henge (idevicerestore dkk.) portabel C → dikompilasi untuk Android; libcurl diganti klien
   HTTP/HTTPS di atas mbedtls yang sudah di-vendor.
3. **GPU:** Henge memutar ulang perintah Metal guest dengan Metal iOS (memuat AIR langsung). Android tidak punya Metal → backend
   Vulkan wajib menerjemahkan AIR → SPIR-V dan encoder Metal → Vulkan (pendekatan medfa12). Ini belum diimplementasikan.
4. **Fitur CPU Apple:** Henge memberi tahu macOS bahwa CPU punya FlagM, JSCVT, FCMA, LRCPC2, FRINTTS, SB, SHA3, SHA512, FHM
   (`core/sysreg.c`) dan menyalin instruksi itu ke host. Di Apple A19 aman; di SD870 (Armv8.2) akan SIGILL → MiTahoe menambahkan
   `hostemu.c`.

## Perbedaan host yang ditemukan saat port (Apple A19 → Snapdragon 870)
| Asumsi Henge | Kenyataan di Pad 6 | Penanganan |
|---|---|---|
| Counter sistem 24 MHz | CNTFRQ 19,2 MHz | `mach_absolute_time` diskalakan ke 24 MHz dari CNTVCT_EL0 |
| CTR_EL0.IDC=1 (I/D koheren) | Cortex-A55 IDC=0 | `DC CVAU` sebelum `IC IVAU` di region JIT |
| `MAP_JIT` + debugger | `execmem` SELinux, memfd | Dual-mapping memfd RW/RX (W^X) |
| Instruksi Armv8.4–8.6 | Armv8.2 | Emulasi/penulisan ulang (`hostemu.c`) |
| Simbol Mach-O, `mcontext` Darwin, libdispatch, CommonCrypto, libcompression, `dns_sd`, NSURLSession | ELF/bionic | Lapisan `port/compat` + patch kecil berpenjaga di Henge (`third_party/henge/ANDROID_PORT.md`) |
| `mincore` membedakan halaman swap | Linux tidak (zram) | Optimasi snapshot dimatikan di Android agar tidak kehilangan memori guest |
