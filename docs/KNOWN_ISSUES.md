# Masalah yang diketahui

1. **Tidak ada akselerasi GPU di guest.** `pvg_vulkan.c` menyelesaikan perintah Metal (0x37/0x43/0x45) tanpa mengeksekusinya. Akibatnya
   WindowServer tidak menggambar apa pun; desktop macOS tidak tampil. Langkah berikutnya: penerjemah AIR (bitcode LLVM di metallib
   guest) → SPIR-V, lalu pemetaan render/compute/blit encoder Metal ke Vulkan (lihat medfa12 dan `metal2vulkan` reims).
2. **Tidak ada KVM** di Xiaomi Pad 6 stok. Semua instruksi guest lewat JIT: jauh lebih lambat dari iPhone 17 Pro tempat Henge diuji.
3. **Jaringan dan audio** belum di-port (libslirp butuh glib; AAudio belum ditulis). Instalasi tidak membutuhkan jaringan guest.
4. **FCMA/FHM half-precision** dihitung lewat `float` lalu dibulatkan ke half; kasus pembulatan ganda yang sangat jarang bisa berbeda
   1 ulp dari perangkat keras. Bit FPCR.FZ16/AH tidak diemulasikan.
5. **LSE2** (atomisitas akses tak sejajar dalam 16 byte) tidak ada di SD870; atomik tak sejajar guest akan fault di host.
6. **QCOW2** belum didukung (disk raw sparse saja). Import QCOW2 perlu konversi.
7. **Snapshot** = salin disk sparse + state; tidak ada copy-on-write (f2fs tidak mendukung reflink).
8. **Setelah instalasi selesai, tutup dan buka ulang aplikasi** sebelum boot (sesi installer Henge memegang perangkat USB virtual).
9. **Proyek Android belum pernah dikompilasi**: lingkungan pengembangan tidak punya akses ke Google Maven/SDK. CI GitHub Actions
   akan menjadi kompilasi pertama; kesalahan Kotlin/CMake mungkin masih ada.
10. Shared folder dan clipboard memakai mekanisme Henge (butuh agen di guest); belum diuji.
