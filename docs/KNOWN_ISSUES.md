# Masalah yang diketahui

Terakhir diperbarui: 2026-12-07 · versi 0.3.2-alpha

Status memakai empat tingkat: **diimplementasikan** (kode ada), **terkompilasi** (masuk APK), **lulus CI** (diuji otomatis di
GitHub Actions: x86_64, arm64 Linux, atau Vulkan perangkat lunak lavapipe), **terbukti di perangkat** (Xiaomi Pad 6).
Terbukti di Pad 6 (laporan Diagnostics 0.3.0): classify, operands, jit_region, mmu, smp, dt_fixup; Vulkan Turnip 1.3 di Adreno 650; AAudio speaker; DNS guest lewat resolver Android; penyimpanan (198/1016 MB/s, sparse, copy-on-write). Qualcomm Vulkan di Pad 6 hanya 1.1 (tidak cukup untuk engine GPU).

1. **Boot macOS belum pernah diuji di Pad 6.** Semua di bawah ini menunggu laporan Diagnostics dari tablet.
2. **Akselerasi GPU guest belum terbukti di Adreno 650.** Jalur Metal→Vulkan lulus CI di lavapipe; self-test GPU di aplikasi
   (Diagnostics → Metal / GPU rendering) adalah bukti pertama yang akan ada di tablet.
3. **Tidak ada KVM** di Xiaomi Pad 6 stok: semua instruksi guest lewat JIT.
4. **Suspend ke file tidak tersedia saat GPU aktif.** pvg-vulkan belum punya format penyimpanan state GPU (resource,
   pipeline, antrean). Saving ditolak dengan pesan jelas; Pause (di memori) tetap tersedia dan layar yang disembunyikan
   menjeda Mac otomatis. File suspend lama yang dibuat dengan GPU aktif tidak boleh dilanjutkan.
5. **Resolusi dinamis**: macOS bisa berganti antar-mode yang diiklankan (1280×800 … 2880×1800, 16:10, plus 1920×1080 dan
   2560×1440) saat berjalan, dan layar mengikuti. Perubahan yang dimulai dari Android (memutar layar, jendela) belum
   dikirim ke guest; gambar diskalakan.
6. **Mikrofon**: buffer tangkapan dilepas dengan laju stream menurut jam; isinya dari AAudio. Setelah resume dari file,
   stream input mulai lagi dari diam. Belum diuji dengan macOS.
7. **Jaringan**: NAT libslirp (TCP/UDP keluar, DNS lewat resolver Android). Port forwarding masuk dan ICMP ping tidak
   diatur di UI. Belum diuji dengan macOS.
8. **QCOW2**: hanya v3 yang bisa ditulis (v2 dan citra dengan snapshot internal hanya dibaca, atau dikonversi saat impor).
   Tidak didukung: enkripsi, file data eksternal, zstd, extended L2. Disk QCOW2 dan disk dengan snapshot tidak bisa
   diubah ukurannya dari aplikasi.
9. **Snapshot copy-on-write**: menghapus snapshot di tengah rantai belum bisa (hanya yang terbaru, atau gabungkan semua).
   Snapshot dibuat saat Mac mati; tidak saat sedang berjalan.
10. **FPCR.AH** (FEAT_AFP) tidak diiklankan ke guest dan tidak ada di SD870; bitnya dibuang. FCMLA/FCADD half-precision kini
    dibulatkan sekali (FP16 perangkat keras di bawah FPCR guest). FMLAL (FHM) dihitung lewat FMA float, yang tepat karena
    produk dua half muat persis di float.
11. **LSE2**: akses tak sejajar di dalam 16 byte dijalankan atomik oleh helper memori (lebih lambat dari akses sejajar).
    Lintas 16 byte, exclusive (LDXR/STXR) dan CASP tetap alignment fault, sama seperti perangkat keras LSE2.
12. **Optimasi** (mode performa, jeda di latar belakang, 30 Hz hemat daya, cache pipeline Vulkan di cache aplikasi) sudah
    diimplementasikan, tetapi efeknya pada FPS, suhu dan baterai belum diukur.
13. **APK CI ditandatangani kunci debug sementara** sampai secret kunci rilis diset di repositori (lihat RELEASE_NOTES);
    memperbarui antar-build tanpa kunci itu perlu uninstall.
14. Suite `exc` sudah lulus di arm64 Linux setelah perbaikan pembacaan counter (0.3.1); hasil di tablet menunggu laporan berikutnya.
15. Shared folder dan clipboard memakai mekanisme Henge (butuh agen di guest); belum diuji.
