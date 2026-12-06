# Arsitektur MiTahoe

```
Kotlin / Jetpack Compose (com.mitahoe.vm)
  MainActivity (10 menu) · MacScreenActivity (SurfaceView, input) · VmService (foreground, wake lock)
  Catalog (mesu.apple.com) · Downloader (Range, resume, SHA-1, cek BuildManifest) · VmRepository (disk sparse, backup)
        │ JNI (native/jni_bridge.c)
        ▼
libmitahoe.so (NDK, arm64-v8a)
  native/   host_probe · selftest (fork) · bootrom (LZFSE/LZVN/SHA-256) · disk_tools · vk/mt_vulkan · pvg_vulkan
  Henge     core/ (JIT, MMU, exception, sysreg, SMP) · devices/ (vmapple: GIC, timer, virtio-blk, xHCI, PVG...)
            host/ (vm, disk, snapshot, share, install) · ios/Henge/Native/henge-vm.c (pengendali VM)
  port/     compat Mach/Darwin → bionic · jit_region_android · enter_elf.S · hostemu · curl_shim_android
  restore   idevicerestore · libirecovery · usbmuxd · libimobiledevice · libtatsu · libplist · libzip · mbedtls
```

## CPU
- Kode guest diterjemahkan per blok ke kode host ARM64 (Henge `core/translate.c`); akses memori lewat TLB perangkat lunak.
- Instruksi yang tidak dimiliki host: `mitahoe_hostemu_wants()` → `HV_OP_HOSTEMU` → helper C yang bekerja pada register guest
  tersimpan (`HvCpu.x[]`, `v[]`, `nzcv`). FPCR/FPSR guest tetap aktif di register host selama helper, jadi mode pembulatan dan
  flag pengecualian benar.
- Penulisan ulang inline: `SB` → `DSB SY; ISB`; `DSB nXS` → `DSB`; `LDAPUR`/`STLUR` → `LDAPR`/`STLR` (+`SXT*`).
- SMP: satu thread host per vCPU (default 4). Pad 6 punya 1+3 core A77 dan 4 core A55.
- KVM: diprobe (`/dev/kvm`); backend KVM belum ada karena tidak ada di perangkat target.

## Memori
Guest RAM satu alokasi anonim (`vm_allocate` → `mmap`); halaman guest 16 KB dipetakan ke halaman host 4 KB yang bersebelahan.
Batas aman RAM: `HostLimits.safeGuestRamMb` (RAM tersedia − 1,5 GB − cache JIT, maksimal ~½ RAM + 512 MB).

## Penyimpanan
Disk = file raw sparse (`ftruncate`), seperti Virtualization.framework. GPT, container dan volume APFS dibuat oleh restore macOS
**di dalam** file. `aux.img` = penyimpanan tambahan VM. Resize hanya memperbesar. Backup/snapshot = salinan sparse folder mesin.

## Instalasi
`VmService.install` → BootROM (Apple, Range request) → `henge_vm_install` → protokol restore Apple melalui USB virtual (xHCI ↔ usbmuxd
dalam proses) → TSS ke `gs.apple.com` lewat `curl_shim_android.c` → langkah 100 = selesai.

## GPU (target)
`macOS Metal → AppleParavirtGPU (guest) → PVG MMIO → pvg_lite.c → pvg_vulkan.c → [AIR→SPIR-V + Metal encoder→Vulkan] → Vulkan → Adreno 650`

Sekarang yang ada: protokol, penyelesaian perintah, penghitung per-opcode, presenter swapchain, probe & benchmark Vulkan.
Yang belum: kurung `[...]`. Penghitung `metal_translated` di GPU Manager adalah bukti satu-satunya yang diterima.

## Tampilan
`MacScreenActivity` → `NativeBridge.setSurface` → thread presenter: `henge_vm_boot_display` (framebuffer iBoot/kernel) → staging
buffer → `vkCmdCopyBufferToImage` ke gambar swapchain → present. Refresh rate via `Surface.setFrameRate`.

## Input
Keyboard fisik: scan code Linux langsung (`hv_xhci_key_linux`). Keyboard layar: keycode Android → HID. Layar sentuh: Magic Trackpad 2
virtual (absolut, multi-jari) atau mode mouse. Mouse Bluetooth/USB: pointer capture, gerak relatif.
