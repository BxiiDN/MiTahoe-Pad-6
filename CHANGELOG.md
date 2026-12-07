# Changelog

## 0.3.7-alpha — 2026-12-08 (dari laporan ketujuh: instalasi Sonoma 14.6.1 selesai di Pad 6)
Terbukti di Pad 6 (0.3.6): restore macOS Sonoma 14.6.1 selesai (`restore finished: 0`, ±31 menit, 16,5 juta blok);
boot berikutnya sampai ke jaringan guest (287/310 frame, 42 jawaban DNS); framebuffer boot tampil lewat swapchain Qualcomm
(28.232 frame). GPU guest belum dipakai (0 draw, 0 scanout).

**Mengapa GPU nol: alat ukur**
- pvg-vulkan menulis log selalu-aktifnya (handshake protokol, draw gagal, present hitam) ke `/tmp`, yang tidak ada di
  Android: semuanya hilang. Kini ke `PVG_VULKAN_LOG_DIR` (folder aplikasi), satu file per boot, di Diagnostics dan ekspor.
- Penghitung MMIO driver GPU macOS (gfx/IOSurface baca/tulis, waktu sentuhan pertama): membedakan "kext GPU tidak pernah
  sampai ke perangkat" (masalah boot/matching) dari "Vulkan gagal".
- Penanda boot (milestone) dari penghitung engine: kode guest berjalan, EL0 (user space), frame jaringan, DNS, MMIO GPU,
  interupsi GPU, submit/draw Metal, scanout WindowServer, frame GPU di Surface. Heartbeat 15 s dengan thread host
  tersibuk dan memori; watchdog 60 s tanpa kode baru dengan pc/EL/LR/FP/SP/ELR/ESR/FAR tiap CPU guest.
- Statistik "saat masih berjalan" disimpan terpisah (GPU mesin yang sudah berhenti terbaca terlepas).

**Kematian proses**
- Crash Java: stack trace ditulis sebelum proses mati (`crash-java.log`); tombstone crash native/ANR dari Android.
- "EXCESSIVE CPU USAGE": CPU per thread dicatat tiap menit (thread native kini bernama: vcpu0..3, vm-kicker, vm-net,
  gpu-poll/drain/actions, display, log-pump); loop UI hanya berjalan saat layar terlihat; polling pvg-vulkan turun dari
  4 ms ke 50 ms setelah 1 s tanpa aktivitas GPU.
- "Pause saat layar disembunyikan" tidak lagi menghentikan boot: hanya setelah GPU guest menggambar.

**Tampilan**: framebuffer boot yang tidak berubah tidak dikirim ulang (hash baris sampel), dicek 30 Hz.

**RAM**: dengan RAM guest berbasis file, hingga 4 GB (≈ separuh perangkat); "Adaptive guest RAM" 2–4 GB menurut memori
bebas saat start.

**Henge**: `0x8300ff01` = SMCCC OEM Service "Call UID Query"; jawaban NOT_SUPPORTED (-1) benar untuk mesin tanpa layanan
OEM, kini dilabeli dan dicatat sekali. `aes2`: sama dengan QEMU (baca 0, tulis diabaikan), dicatat sekali per nilai.

**Katalog**: Apple kini hanya mencantumkan macOS 27.2.1; filter "26." membuat katalog tampak kosong. Semua versi ≥ 14
yang dicantumkan Apple ditampilkan dengan namanya; Tahoe 26.6.2 tetap dari CDN Apple (daftar bawaan) dan jadi pilihan
otomatis.

## 0.3.6-alpha — 2026-12-07 (dari laporan keenam: installer berhenti tanpa kata di "restore image 20%")
Terbukti di Pad 6 (0.3.5, menurut laporan pengguna): JIT, MMU, SMP, LSE2, exception, code cache lulus; Turnip
3/3 (terjemahan, render, compute); restore melewati prepare dan sampai di langkah 7 (restore images) 20%.

**Installer**
- Log berhenti tanpa baris exit dan tanpa laporan crash: proses dihentikan dengan sinyal yang tak bisa ditangkap,
  pola low-memory killer Android (2 GB guest RAM anonim, sekitar 2,3 GB tersedia). Kini:
  - alasan kematian proses dari Android sendiri (`ApplicationExitInfo`: low memory, sinyal, kebijakan baterai),
    tanpa ADB, di pesan error, di log (`[died]`) dan di Diagnostics;
  - `[heartbeat]` tiap 30 detik (langkah, persen, blok, memori perangkat dan proses), `[step]` tiap pergantian
    langkah, `[trim]`/`[low-memory]` saat Android meminta memori kembali, DNS, RAM, status baterai di awal;
  - log sebelumnya disimpan (`install-prev.log`); pesan error memuat error terakhir idevicerestore (ASR, restored,
    TSS); disk mesin tidak pernah dihapus.
- **Guest RAM adaptif**: bila RAM guest + cadangan tidak muat di memori yang tersedia, RAM guest disimpan di file
  (`HV_RAM_FILE` Henge) sehingga kernel bisa menulisnya keluar, bukan membunuh proses. Pengaturan: Auto, Always a file,
  Always memory. Tombol untuk membebaskan MiTahoe dari optimasi baterai HyperOS.
- Nama langkah sesuai idevicerestore (0–7); "restore image" adalah langkah 7.

**Jaringan / katalog**
- DNS yang menjawab 0.0.0.0 untuk host Apple terdeteksi; alamat asli dicari lewat DNS over HTTPS (1.1.1.1,
  lalu 8.8.8.8). Koneksi tetap memakai nama host Apple untuk SNI dan pemeriksaan sertifikat, jadi alamat yang salah
  gagal di TLS. Dipakai untuk katalog, unduhan IPSW, boot ROM, dan (lewat `MITAHOE_HOSTS`) permintaan tanda tangan
  native ke gs.apple.com. Diagnostics: "Apple hosts in DNS" dan "Apple's catalog (macOS Tahoe)".

**GPU / tampilan**
- Turnip bawaan tidak punya `VK_KHR_swapchain`, sehingga presenter gagal dan tidak ada frame yang tampil. Presenter
  kini memakai swapchain driver sistem (Qualcomm 1.1 cukup untuk menampilkan), lalu driver pilihan, lalu salinan CPU
  lewat `ANativeWindow_lock`. Frame GPU yang tidak berubah tidak dikirim ulang.
- Mesin bersetelan "system" memakai Turnip untuk engine GPU bila driver sistem di bawah Vulkan 1.2.
- Diagnostics membedakan empat tingkat: 1 uji GPU sintetis, 2 eksekusi Metal guest, 3 frame WindowServer (scanout
  guest), 4 frame di Surface Android (dari GPU guest vs framebuffer boot).

**Laporan**
- Log boot sendiri (`boot-last.log`, laporan sinyal fatal langsung ke file) dan statistik boot tiap 5 detik.
- Ekspor Diagnostics memuat log install/boot (terakhir dan sebelumnya), alasan exit proses, memori, statistik boot.

## 0.3.5-alpha — 2026-12-07 (dari laporan Diagnostics kelima: boot ROM berjalan, restore dimulai)
- Terbukti di Pad 6 (0.3.4): boot ROM berjalan (516.257 blok), Mac virtual masuk DFU, idevicerestore mengirim iBSS/iBEC,
  TSS Apple dijawab, ramdisk restore boot (xHCI, trackpad, AES). Restore berhenti di langkah 1 (prepare, 70%).
- **Batas waktu restore**: setelah kernelcache dikirim, idevicerestore menunggu Mac virtual lepas dari recovery hanya 30 s.
  Di JIT tablet itu terjadi sekitar satu menit kemudian (usbmuxd menemukannya dalam mode restore setelah idevicerestore
  menyerah, -2). Semua penantian peristiwa perangkat, percobaan sambung ulang restored dan ASR kini dikali
  `HV_INSTALL_TIMEOUT_SCALE` (10 di Android). Penantian berakhir begitu peristiwanya datang.
- **Log installer lengkap**: stdout proses installer (log idevicerestore dan usbmuxd) juga masuk `install-last.log`.
- **Code cache**: `hv_jit_finish_branch` kini menunggu invalidasi I-cache selesai (`dsb ish`); suite `code_cache`
  mendapati 1 dari 2001 tambalan cabang menjalankan cabang lama.
- **Suite `mem`** (dczva, pageend, groups dengan MMU aktif): halaman terakhir teks program tidak dipetakan karena awalnya
  tidak sejajar 16 KB di `libmitahoe.so`. Pemetaan kini dibulatkan ke halaman utuh.

## 0.3.4-alpha — 2026-12-07 (dari laporan Diagnostics keempat: laporan crash installer pertama)
- **Installer mati di blok pertama boot ROM (SIGILL pada instruksi yang sah)**: code cache mesin sungguhan dibuat
  lewat `hv_jit_region_attach`, yang tidak pernah membaca CTR_EL0. IDC/DIC tetap -1 (dibaca "true"), sehingga tidak
  ada DC CVAU maupun IC IVAU. Snapdragon 870 (IDC = DIC = 0) lalu mengambil instruksi basi (nol) dari cache.
  Laporan crash menunjukkan pc pada `ubfx`/`cmp` yang sah di rx+0x58/rx+0x80. Kini CTR_EL0 dibaca di semua jalur.
  CI tidak bisa melihatnya (CPU server IDC = DIC = 1).
- **Suite baru `code_cache`**: jalur yang sama dengan VM sungguhan (attach, tulis, finish, jalankan), 4096 fungsi di
  tempat baru, 20000 tulis-ulang di satu tempat, dan 2000 tambalan cabang.
- **Suite `mem` mode MMU on/EL0**: pointer heap Android bertag di byte teratas (0xb4…); program uji memetakan memori
  heap 1:1 ke guest, sehingga alamatnya di luar jangkauan guest (instruction abort di VBAR+0x200). Tag pointer heap
  dimatikan untuk aplikasi (`allowNativeHeapPointerTagging="false"`) dan di proses uji.

## 0.3.3-alpha — 2026-12-07 (dari laporan Diagnostics ketiga)
- Laporan ketiga: `exc`, `lse2` lulus di tablet; GPU Turnip lulus 3/3 (terjemahan, render, compute) di Adreno 650.
- **Suite `mem` (SIGILL)**: bukan JIT. Referensi native program `atomics` berisi LDAPUR/STLUR (LRCPC2, Armv8.4)
  yang tidak dimiliki A77/A55. Ditemukan di CI dengan menjalankan suite di qemu model Cortex-A76 (fitur sama dengan
  A77): pc pada `stlur x27, [x14, #8]`. Di CPU tanpa LRCPC2 kini instruksi itu dikerjakan software hanya selama
  referensi berjalan; hasil JIT tetap dibandingkan.
- **CI**: semua suite engine juga dijalankan pada model Cortex-A76; kegagalan di sana menggagalkan build.
- **Installer**: stderr proses installer langsung ke file (`install-last.log`), ditambah laporan sinyal fatal (pc,
  instruksi di sekitar pc, register). Aplikasi langsung tahu bila proses installer mati (cek PID), tanpa menunggu
  120 detik. Diagnostics › Last install menandai FAIL bila ada laporan crash.

## 0.3.2-alpha — 2026-12-07 (dari laporan Diagnostics kedua di Xiaomi Pad 6)
- **JIT, x16/x17 (akar masalah suite `mem`, `exc`, `lse2`)**: simbol assembly `hv_enter`, `hv_helper_entry`,
  `hv_fp_enter`, `hv_fp_leave` (dan thunk lainnya) tidak bertipe fungsi, sehingga `-Bsymbolic-functions` tidak berlaku
  dan panggilannya tetap lewat PLT. Stub PLT menimpa x16 (alamat slot GOT) dan x17 (alamat `hv_helper_entry`) sebelum
  helper menyimpannya. Dibuktikan dari alamat di laporan: FAR/x16 = `.got.plt+0x130` (slot `hv_helper_entry`),
  x17 = `hv_helper_entry`. Kini bertipe fungsi dan `hidden`, lib di-link dengan `-Bsymbolic`, dan CI gagal bila
  masih ada panggilan internal lewat PLT.
- **Instalasi**: tombol Open screen/Pause/Suspend/Restart tidak lagi muncul saat instalasi (restore berjalan di proses
  terpisah, sehingga tombol itu memberi "No Mac is running"); diganti **Cancel install** yang menghentikan proses
  installer. Status menampilkan nama langkah, CPU guest aktif, dan jumlah blok terjemahan. Bila boot ROM tidak masuk
  mode DFU dalam 5 menit, instalasi dihentikan dengan pesan jelas.
- **Diagnostics**: item baru "Installer › Last install" berisi ekor log engine dari proses installer. Uji GPU tidak lagi
  dilewati hanya karena instalasi berjalan.

## 0.3.1-alpha — 2026-12-07 (perbaikan dari laporan Diagnostics pertama di Xiaomi Pad 6)
- **JIT, x16/x17**: panggilan dari thunk JIT ke kode engine lewat stub PLT di Android menimpa x16/x17 guest (suite `mem`).
  `libmitahoe.so` kini di-link dengan `-Bsymbolic-functions`.
- **JIT, counter**: pembacaan CNTVCT/CNTPCT guest membaca commpage Darwin (tidak ada di Android/Linux) → SIGSEGV (suite
  `exc`). Kini lewat helper. macOS membaca counter terus-menerus, jadi ini akan mematikan VM.
- **JIT, LSE2**: akses acquire/release tak sejajar tidak lagi berputar selamanya di refill TLB.
- **GPU**: `spirv-val` dibundel untuk Android; validator yang tidak ada tidak lagi dibaca sebagai "modul tidak valid"
  (render/compute di Turnip gagal karena itu). Driver di bawah Vulkan 1.2 (Qualcomm 1.1 di Pad 6) dilewati dengan alasan.
- **Suite `jit`**: program DIT diperiksa terhadap model di CPU tanpa DIT (A77/A55), bukan dijalankan native (SIGILL).
- **Suite `lse2`**: kesalahan dilaporkan dengan ESR/FAR/ELR aslinya.
- CI: 10/10 suite engine lulus di mesin ARM asli (arm64 Linux).

## 0.3.0-alpha — 2026-12-07 (pre-release eksperimental)
### Jaringan dan suara
- **NAT virtual**: libslirp 4.9.1 + inti GLib dibangun untuk Android oleh CI dan dipakai `net_slirp.c` Henge. DNS guest
  (10.0.2.3) dijawab resolver Android (`android_res_nsend`: jaringan aktif, Private DNS, VPN), karena Android tidak punya
  `/etc/resolv.conf`.
- **Audio AAudio**: speaker (tarik dari ring virtio-snd, S16/S32/float) dan **mikrofon** (stream input baru di virtio-snd,
  opsional per mesin, butuh izin). Stream dibuka ulang otomatis saat rute audio berubah.
### Penyimpanan
- **QCOW2 langsung** sebagai disk berjalan (v3; baca/tulis, cluster terkompresi dan nol, rantai backing file); refcount
  dibangun ulang saat ditutup. Diuji terhadap model dan diperiksa `qemu-img check`/`compare` di CI.
- **Snapshot copy-on-write**: instan (disk dibekukan, overlay QCOW2 tipis menampung tulisan), kembali ke snapshot, hapus
  yang terbaru, gabungkan semua.
- Ukuran disk bebas (ketik GB, hingga 2048) untuk disk utama, perbesaran, dan disk kedua.
### GPU dan tampilan
- Mode tampilan diatur host (16:10 untuk tablet, ukuran panel 237×148 mm); macOS bisa ganti resolusi saat berjalan dan
  layar mengikuti.
- Self-test GPU di perangkat: AIR buatan tangan → SPIR-V → GPU tablet (segitiga dengan cek piksel, compute dengan hasil
  diketahui), per driver (Turnip dan Qualcomm), di proses anak.
- Suspend ke file ditolak saat GPU aktif (pvg-vulkan belum punya format simpan) alih-alih menulis file yang tidak bisa
  dilanjutkan; layar yang tersembunyi menjeda Mac di memori (GPU tetap utuh).
### CPU
- FCMLA/FCADD half-precision: FP16 perangkat keras di bawah FPCR guest; tanpa itu, round-to-odd di double. Jalur lama
  (FMA float lalu konversi) membulatkan dua kali — kasus uji membuktikannya.
- Uji LSE2 dan SMP di level guest (melalui JIT, 4 CPU guest, tanpa update yang hilang).
### Diagnostics
- **Run All Diagnostics** dan **Export Report** (JSON ke Download/MiTahoe + menu bagikan): CPU, JIT, MMU, SMP, LSE2,
  Vulkan (dua driver), Metal/GPU rendering, installer, input, audio, jaringan, penyimpanan.
### Instalasi
- Instalasi otomatis: unduh macOS Tahoe terbaru dari katalog Apple dan pasang sendiri setelah terverifikasi; manual tetap
  dengan memilih IPSW.
### CI
- Suite engine (CPU/JIT/MMU/LSE2/SMP) dibangun dan dijalankan di mesin arm64 asli (Linux, bukan Android).

## 0.2.0-alpha — 2026-12-07 (pre-release eksperimental)
### GPU
- Perintah Metal guest kini **dieksekusi**: perangkat PVG diganti pvg-vulkan (medfa12) dengan penerjemah AIR→SPIR-V metal2vulkan
  (`native/pvg_medfa.c`). Opcode yang tidak didukung ditolak eksplisit; tidak ada lagi perintah yang "diselesaikan" tanpa dieksekusi.
- `hv_pvg_lite_frame`/`snapshot`/`gpu_frames` dari scanout nyata; penghitung `draws`, `dispatches`, `metal_translated`, `gpu_frames`.
- Mesa Turnip (25.1.x, Vulkan 1.3, KGSL) dibangun headless oleh CI dan dibundel sebagai driver default; driver Qualcomm dan impor
  manual tetap tersedia. `llvm-dis` untuk Android dibundel (dipakai metal2vulkan).
- Uji GPU di CI (lavapipe): metal2vulkan, pvg-vulkan, fixture AIR buatan tangan (segitiga, warna konstan, quad bertekstur, kernel
  compute) yang diterjemahkan dan divalidasi, uji engine dengan readback piksel. Lihat [docs/GPU.md](docs/GPU.md).
### CPU
- LSE2: atomik dan acquire/release tak sejajar di dalam 16 byte dijalankan secara atomik (sebelumnya alignment fault di guest);
  `ID_AA64MMFR2.AT` diiklankan. Uji host di semua offset + 4 thread.
- Mode performa (hemat daya / seimbang / performa) kini benar-benar menempatkan thread vCPU di cluster A55 atau A77 dan mengatur
  prioritasnya; hemat daya membatasi layar ke 30 Hz.
### Penyimpanan
- Impor QCOW2 (v2/v3, cluster terkompresi zlib dan cluster nol) menjadi disk raw sparse; uji host dengan citra buatan.
### Aplikasi
- Installer berjalan di prosesnya sendiri dan berakhir setelah selesai: tidak perlu menutup aplikasi sebelum boot.
- Diagnostics menampilkan penghitung LSE2 dan mode performa.
### CI dan distribusi
- Satu run per ref; signing dengan kunci rilis dari secret (tidak ada kunci di repositori), verifikasi `apksigner` dan SHA-256.
### Belum
- Bukti di Xiaomi Pad 6 (boot macOS, GPU di Adreno 650, FPS). Jaringan (libslirp), audio (AAudio), snapshot copy-on-write.

## 0.1.0-alpha — 2026-12-06 (pre-release eksperimental)
### Ditambahkan
- Port engine Henge (JIT ARM64→ARM64, MMU, perangkat vmapple, snapshot, shared folder, installer) ke Android NDK.
- Lapisan kompatibilitas Mach/Darwin → bionic; region JIT W^X memfd; skala timer 19,2→24 MHz; pembersihan D-cache untuk A55.
- Emulasi fitur CPU Apple yang tidak ada di Snapdragon 870 (FlagM, FlagM2, JSCVT, FCMA, FRINTTS, SHA3, SHA512, FHM; SB, DSB nXS,
  LDAPUR/STLUR) + uji host.
- Stack restore Apple untuk Android dengan klien HTTPS mbedtls.
- BootROM dari server Apple (LZFSE/LZVN, SHA-256).
- Backend PVG Vulkan (protokol + penghitung), probe/benchmark Vulkan, presenter swapchain; driver Qualcomm atau Turnip impor.
- Aplikasi Kotlin/Compose: 10 menu, foreground service, unduhan IPSW resume/verifikasi, katalog Apple, disk sparse, backup/restore,
  input sentuh (trackpad/mouse), keyboard, mouse fisik, clipboard.
- Self-test Henge di perangkat (fork per suite).
- CI GitHub Actions, dokumentasi.
### Belum
- Terjemahan Metal→Vulkan (akselerasi GPU guest), jaringan, audio, backend KVM, QCOW2.
