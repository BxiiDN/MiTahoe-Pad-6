# Build

## Dengan GitHub Actions (disarankan)
Push ke `main` → workflow `Build MiTahoe` menjalankan uji host (`test_hostemu`), lalu `./gradlew assembleRelease` dengan NDK
27.2.12479018 dan CMake 3.22.1, menghasilkan artefak `MiTahoe-arm64-v8a.apk` + `.sha256`. Tag `v*` membuat GitHub Release
**pre-release**. APK ditandatangani dengan kunci dari secrets (`MITAHOE_KEYSTORE_B64`, `MITAHOE_KEYSTORE_PASSWORD`,
`MITAHOE_KEY_ALIAS`, `MITAHOE_KEY_PASSWORD`) bila ada; jika tidak, dengan kunci debug yang dibuat baru di setiap build CI (APK tetap bisa dipasang, tetapi memperbarui antar-build perlu uninstall dulu — set secret di atas untuk tanda tangan tetap).

## Lokal
```
sdkmanager "ndk;27.2.12479018" "cmake;3.22.1" "platforms;android-35"
./gradlew assembleRelease
```

## Uji tanpa Android
```
# emulasi instruksi Apple (x86-64 atau arm64)
cd app/src/main/cpp/port/tests && clang -std=gnu11 -I../include -I../../../../../../third_party/henge/core \
  -I../../../../../../third_party/henge/host -I../../../../../../third_party/henge/devices -I../compat \
  -include ../compat/mitahoe_compat.h test_hostemu.c -lm -o t && ./t
# file assembly test Henge versi ELF (harus tidak berubah)
python3 tools/gen_elf_tests.py && git diff --exit-code app/src/main/cpp/selftest/gen
```
`tools/android-xcc-check.sh` adalah pembungkus clang untuk kompilasi silang terhadap header bionic AOSP (tanpa NDK),
dipakai selama pengembangan.

## Membuat rilis
GitHub → **Actions → Build MiTahoe → Run workflow**, isi `release_tag` (mis. `v0.1.0-alpha`) → workflow mem-build APK lalu membuat
GitHub Release **pre-release** berisi `MiTahoe-arm64-v8a.apk` dan `.sha256`. Push tag `v*` atau menerbitkan rilis dari UI juga memicu hal yang sama.
