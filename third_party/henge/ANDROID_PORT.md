# Perubahan MiTahoe pada Henge

Salinan asli: commit pertama repositori (`Vendor Henge engine ... unmodified`). Semua perubahan berpenjaga
(`#if defined(__APPLE__)` / `#ifdef MITAHOE_HOSTEMU`) sehingga build iOS asli tidak berubah:

| File | Perubahan |
|---|---|
| `core/translate.h` | `HV_OP_HOSTEMU = 12` |
| `core/translate.c` | intersepsi `mitahoe_hostemu_wants` di `translate_one`; grup memori tidak melintasi helper; `SB`/`DSB nXS` ditulis ulang; `LDAPUR`/`STLUR` → `LDAPR`/`STLR` |
| `core/dispatch.c` | `case HV_OP_HOSTEMU` |
| `host/vm.c` | register konteks sinyal via makro `UC_PC/UC_LR/UC_SP/UC_X` (Darwin atau Linux) |
| `host/snapshot.c` | tanpa optimasi `mincore` di Linux (halaman di zram tak bisa dibedakan) |

Semua lainnya (Mach, libdispatch, CommonCrypto, dsb.) disediakan dari luar oleh `app/src/main/cpp/port`.
`git diff 5a2bcb5 -- third_party/henge` menunjukkan seluruh patch.
