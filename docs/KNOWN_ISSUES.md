# Masalah yang diketahui

Terakhir diperbarui: 2026-12-07 · versi 0.2.0-alpha

1. **Akselerasi GPU guest belum terbukti di Adreno 650.** Perintah Metal guest kini dieksekusi lewat pvg-vulkan + metal2vulkan
   (lihat [GPU.md](GPU.md)) dan diuji di CI pada lavapipe, tetapi belum dijalankan di Pad 6. Desktop macOS belum pernah tampil.
2. **Tidak ada KVM** di Xiaomi Pad 6 stok. Semua instruksi guest lewat JIT: jauh lebih lambat dari iPhone 17 Pro tempat Henge diuji.
3. **Jaringan dan audio** belum di-port (libslirp butuh glib; AAudio belum ditulis). Instalasi tidak membutuhkan jaringan guest.
4. **FCMA/FHM half-precision** dihitung lewat `float` lalu dibulatkan ke half; kasus pembulatan ganda yang sangat jarang bisa berbeda
   1 ulp dari perangkat keras. **FPCR.FZ16** dijalankan langsung oleh FPU A77/A55 (keduanya punya FP16). **FPCR.AH** (FEAT_AFP) tidak
   diiklankan ke guest dan tidak ada di SD870; bit itu dibuang saat ditulis.
5. **LSE2**: akses atomik dan acquire/release tak sejajar di dalam satu blok 16 byte kini dijalankan secara atomik oleh helper memori
   engine (compare-and-swap 64/128-bit atas blok itu) dan diiklankan lewat `ID_AA64MMFR2.AT`. Diuji di host (semua offset, 4 thread);
   belum di perangkat. Akses yang melintasi batas 16 byte, exclusive (LDXR/STXR) dan CASP tetap fault, sama seperti di perangkat keras LSE2.
   Jalur ini lebih lambat dari akses sejajar (lewat helper); penghitungnya ada di Diagnostics (`hostemu.LSE2`).
6. **QCOW2**: hanya impor (konversi ke disk raw sparse). Didukung v2/v3, cluster terkompresi zlib, cluster nol. Tidak didukung:
   enkripsi, backing file (ratakan dulu dengan `qemu-img convert`), file data eksternal, kompresi zstd, extended L2.
   Disk berjalan tetap raw sparse.
7. **Snapshot** = salin disk sparse + state; tidak ada copy-on-write (f2fs tidak mendukung reflink).
8. Installer berjalan di proses terpisah (`:installer`) yang mengakhiri dirinya setelah selesai, sehingga aplikasi tidak perlu ditutup
   manual sebelum boot. **Belum diuji di perangkat.**
9. **APK CI ditandatangani kunci debug baru tiap build** sampai secret kunci rilis (`MITAHOE_KEYSTORE_B64`, `MITAHOE_KEYSTORE_PASSWORD`,
   `MITAHOE_KEY_ALIAS`, `MITAHOE_KEY_PASSWORD`) diset di repositori; tanpa itu memperbarui antar-build perlu uninstall.
10. Shared folder dan clipboard memakai mekanisme Henge (butuh agen di guest); belum diuji.
11. **Mode performa** memindahkan thread vCPU antar-cluster (A55 / A77) berdasarkan `cpu_capacity` sysfs dan menaikkan prioritasnya
    sebatas yang diizinkan Android untuk aplikasi. Efeknya pada FPS dan suhu belum diukur.
