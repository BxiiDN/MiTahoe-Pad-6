# Instalasi dan penggunaan

## Persyaratan
- Android 10+ ARM64 dengan Vulkan 1.1 (target: Xiaomi Pad 6, HyperOS/Android 13–15). Tidak perlu root.
- Ruang kosong: ±19 GB untuk IPSW Tahoe + disk virtual (yang terpakai saja, sparse; instalasi menulis ±15 GB).

## Langkah
1. Unduh `MiTahoe-arm64-v8a.apk` dari Releases atau artefak Actions, cocokkan `sha256`, pasang.
2. **Diagnostics → all**: suite uji Henge berjalan di proses anak; hasil per suite + log. *Save report* menyimpan JSON di
   `Android/data/com.mitahoe.vm/files/reports/`.
3. **Download macOS**: daftar Tahoe diambil langsung dari katalog Apple (mesu.apple.com); unduhan bisa di-pause, dilanjutkan,
   dicoba ulang otomatis, lalu diverifikasi (SHA-1 Apple bila tersedia + pemeriksaan BuildManifest `VMA2MACOSAP`).
   Alternatif: **Import macOS** → pilih IPSW dari penyimpanan internal/SD/USB (tidak diunduh ulang).
4. **Create Virtual Machine**: profil Xiaomi Pad 6 (RAM 4 GB disesuaikan batas aman, 4 vCPU, disk 64 GB dinamis, 1280×800, 60 Hz,
   Vulkan Qualcomm, CPU auto → JIT). Ukuran disk: 32/64/80/100/128/150/200 GB atau custom.
5. **My Virtual Machines → Install macOS** → pilih IPSW. BootROM diambil sekali dari server Apple (<1 MB).
6. Setelah instalasi selesai (langkah 100), tutup paksa lalu buka ulang aplikasi, kemudian **Start**.

## Impor VM
**Import macOS → Choose machine folder**: folder berisi `disk.img` (raw), `aux.img`, opsional `vm.json` (backup MiTahoe atau mesin
Henge/Virtualization.framework). Disk disalin secara sparse.

## Backup, snapshot, hapus
**Storage Manager**: perbesar disk, tambah disk kedua, backup ke `Android/data/com.mitahoe.vm/files/backups/`, restore, hapus.
**My Virtual Machines → Delete** menghapus mesin beserta seluruh datanya.
