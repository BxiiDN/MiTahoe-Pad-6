# MiTahoe native engine: libmitahoe.so (arm64-v8a only).
#
#   Henge's virtual Mac (third_party/henge: arm64->arm64 JIT, software MMU,
#   vmapple devices, the restore stack that installs macOS without a Mac)
#   + MiTahoe's Android port layer (cpp/port) + native services (cpp/native).
#
# SPDX-License-Identifier: GPL-2.0-or-later
cmake_minimum_required(VERSION 3.22.1)
project(mitahoe C ASM)

if(NOT ANDROID_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "MiTahoe runs arm64 guests on an arm64 host: build for arm64-v8a only (got ${ANDROID_ABI})")
endif()

set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../..)
set(HENGE ${ROOT}/third_party/henge)
set(HTP ${HENGE}/third_party)
set(PORT ${CMAKE_CURRENT_SOURCE_DIR}/port)
set(NATIVE ${CMAKE_CURRENT_SOURCE_DIR}/native)
set(GEN ${CMAKE_CURRENT_SOURCE_DIR}/selftest/gen)
set(MEDFA ${ROOT}/third_party/medfa12)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_EXTENSIONS ON)
add_compile_options(-O2 -fno-strict-aliasing -Wno-unused-parameter -Wno-missing-field-initializers)

# ---- Small dependencies -----------------------------------------------------
add_library(blocksruntime STATIC ${ROOT}/third_party/blocksruntime/runtime.c ${ROOT}/third_party/blocksruntime/data.c)
target_include_directories(blocksruntime PUBLIC ${ROOT}/third_party/blocksruntime)
target_compile_options(blocksruntime PRIVATE -w)

file(GLOB LZFSE_SRC ${ROOT}/third_party/lzfse/*.c)
add_library(lzfse STATIC ${LZFSE_SRC})
target_include_directories(lzfse PUBLIC ${ROOT}/third_party/lzfse)
target_compile_options(lzfse PRIVATE -w)

file(GLOB MBEDTLS_SRC ${HTP}/mbedtls/library/*.c)
add_library(mbedtls_all STATIC ${MBEDTLS_SRC})
target_include_directories(mbedtls_all PUBLIC ${HTP}/mbedtls/include PRIVATE ${HTP}/mbedtls/library)
target_compile_options(mbedtls_all PRIVATE -w)

find_package(ZLIB REQUIRED)

# libzip (idevicerestore reads the IPSW, a zip): its own CMake, everything optional off.
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
foreach(opt ENABLE_COMMONCRYPTO ENABLE_GNUTLS ENABLE_OPENSSL ENABLE_MBEDTLS ENABLE_WINDOWS_CRYPTO ENABLE_BZIP2
            ENABLE_LZMA ENABLE_ZSTD ENABLE_READLINE BUILD_TOOLS BUILD_REGRESS BUILD_OSSFUZZ BUILD_EXAMPLES BUILD_DOC
            LIBZIP_DO_INSTALL)
    set(${opt} OFF CACHE BOOL "" FORCE)
endforeach()
add_subdirectory(${HTP}/libzip libzip EXCLUDE_FROM_ALL)

# ---- The restore stack (macOS install without a Mac) ---------------------------
set(RESTORE_INC
    ${PORT}/restore_config ${HTP} ${HTP}/libusb-1.0 ${HTP}/curl_include ${HTP}/libplist/include
    ${HTP}/libimobiledevice-glue/include ${HTP}/libusbmuxd/include ${HTP}/libimobiledevice/include
    ${HTP}/libimobiledevice ${HTP}/libtatsu/include ${HTP}/libirecovery/include ${HTP}/libzip/lib
    ${CMAKE_CURRENT_BINARY_DIR}/libzip ${HTP}/mbedtls/include)

function(restore_part name)
    cmake_parse_arguments(P "" "" "DEFS;INCS;SRCS" ${ARGN})
    add_library(${name} OBJECT ${P_SRCS})
    target_include_directories(${name} PRIVATE ${P_INCS} ${RESTORE_INC})
    target_compile_definitions(${name} PRIVATE HAVE_CONFIG_H ${P_DEFS})
    target_compile_options(${name} PRIVATE -w)
    add_dependencies(${name} zip)
endfunction()

file(GLOB PLIST_SRC ${HTP}/libplist/src/*.c ${HTP}/libplist/libcnary/*.c)
file(GLOB GLUE_SRC ${HTP}/libimobiledevice-glue/src/*.c)
file(GLOB USBMUXDC_SRC ${HTP}/libusbmuxd/src/*.c)
file(GLOB IMD_SRC ${HTP}/libimobiledevice/src/*.c ${HTP}/libimobiledevice/common/*.c)
file(GLOB TATSU_SRC ${HTP}/libtatsu/src/*.c)
file(GLOB MUXD_SRC ${HTP}/usbmuxd/src/*.c)
file(GLOB IDR_SRC ${HTP}/idevicerestore/src/*.c)
restore_part(r_plist DEFS PACKAGE_VERSION="2.8.0-mitahoe" INCS ${HTP}/libplist/libcnary/include ${HTP}/libplist/src SRCS ${PLIST_SRC})
restore_part(r_glue DEFS PACKAGE_VERSION="1.3.3-mitahoe" INCS ${HTP}/libimobiledevice-glue/src SRCS ${GLUE_SRC})
restore_part(r_usbmuxdc DEFS PACKAGE_VERSION="2.1.1-mitahoe" PACKAGE_STRING="libusbmuxd" INCS ${HTP}/libusbmuxd/src SRCS ${USBMUXDC_SRC})
restore_part(r_imd DEFS HAVE_MBEDTLS PACKAGE_VERSION="1.4.0-mitahoe" PACKAGE_STRING="libimobiledevice"
             INCS ${HTP}/libimobiledevice/src ${HTP}/libimobiledevice/common SRCS ${IMD_SRC})
restore_part(r_tatsu DEFS PACKAGE_VERSION="1.0.5-mitahoe" INCS ${HTP}/libtatsu/src SRCS ${TATSU_SRC})
restore_part(r_irecv DEFS PACKAGE_VERSION="1.3.1-mitahoe" INCS ${HTP}/libirecovery/src SRCS ${HTP}/libirecovery/src/libirecovery.c)
restore_part(r_muxd DEFS PACKAGE_NAME="usbmuxd" PACKAGE_VERSION="1.1.1-mitahoe" main=usbmuxd_main log_level=usbmuxd_log_level
             INCS ${HTP}/usbmuxd/src SRCS ${MUXD_SRC})
restore_part(r_idr DEFS IDEVICERESTORE_NOMAIN PACKAGE_NAME="idevicerestore" PACKAGE_VERSION="1.0.0-mitahoe"
             INCS ${HTP}/idevicerestore/src SRCS ${IDR_SRC})
restore_part(r_curl SRCS ${PORT}/src/curl_shim_android.c)

# ---- The engine ---------------------------------------------------------------
file(GLOB CORE_SRC ${HENGE}/core/*.c)
file(GLOB DEV_SRC ${HENGE}/devices/*.c)
# Apple's paravirtual GPU: Henge's pvg_lite.c (Metal replay on iOS) is replaced by native/pvg_medfa.c, the same
# API on medfa12's pvg-vulkan device (Metal on Vulkan).
list(REMOVE_ITEM DEV_SRC ${HENGE}/devices/pvg_lite.c)
set(ENGINE_SRC
    ${CORE_SRC} ${DEV_SRC}
    ${HENGE}/host/disk.c ${HENGE}/host/hvsparse.c ${HENGE}/host/dt_fixup.c ${HENGE}/host/snapshot.c
    ${HENGE}/host/share.c ${HENGE}/host/vm.c ${HENGE}/host/usb_host.c ${HENGE}/host/libusb_shim.c
    ${HENGE}/host/install.c ${HENGE}/ios/Henge/Native/henge-vm.c
    ${PORT}/src/mach_compat.c ${PORT}/src/jit_region_android.c ${PORT}/src/dispatch_compat.c
    ${PORT}/src/posix_compat.c ${PORT}/src/commoncrypto_mbedtls.c ${PORT}/src/host_stubs_android.c
    ${PORT}/src/henge_android_jit.c ${PORT}/src/hostemu.c ${PORT}/src/lse2_emu.c ${PORT}/src/perf_android.c ${PORT}/src/audio_aaudio.c ${PORT}/src/dns_frame.c ${PORT}/src/qcow2_rw.c ${PORT}/src/storage_selftest.c ${PORT}/src/crash_report.c ${PORT}/src/enter_elf.S
    ${NATIVE}/pvg_medfa.c)
# Virtual NAT: libslirp and GLib, built for Android by CI (tools/build-slirp-android.sh) into prebuilt/slirp.
set(SLIRP ${CMAKE_CURRENT_SOURCE_DIR}/prebuilt/slirp)
if(EXISTS ${SLIRP}/lib/libslirp.a)
    list(APPEND ENGINE_SRC ${HENGE}/host/net_slirp.c ${PORT}/src/dns_proxy_android.c)
    set(HAVE_SLIRP ON)
    message(STATUS "Virtual NAT: libslirp from ${SLIRP}")
elseif(MITAHOE_REQUIRE_SLIRP)
    message(FATAL_ERROR "MITAHOE_REQUIRE_SLIRP is set but ${SLIRP}/lib/libslirp.a is missing")
else()
    message(WARNING "No libslirp in ${SLIRP}: this build has no guest network")
endif()
add_library(engine OBJECT ${ENGINE_SRC})
if(HAVE_SLIRP)
    target_compile_definitions(engine PUBLIC MITAHOE_SLIRP)
    target_include_directories(engine PRIVATE ${SLIRP}/include)
endif()
target_include_directories(engine PUBLIC
    ${MEDFA}/pvg-vulkan/crates/pvg-vulkan/include
    ${PORT}/compat ${PORT}/include ${HENGE}/core ${HENGE}/host ${HENGE}/devices ${HENGE}/ios/Henge/Native ${NATIVE}
    ${ROOT}/third_party/blocksruntime ${HTP}/mbedtls/include ${HTP}
    PRIVATE ${RESTORE_INC})
target_compile_definitions(engine PUBLIC MITAHOE_HOSTEMU)
target_compile_options(engine PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-include ${PORT}/compat/mitahoe_compat.h -fblocks -Wall -Wno-unused-function -Wno-sign-compare>)
# hv_tlb_refill runs with the guest's SIMD registers live: no SIMD in the MMU.
set_source_files_properties(${HENGE}/core/mmu.c PROPERTIES COMPILE_OPTIONS -mgeneral-regs-only)
add_dependencies(engine zip)

# ---- Henge's instruction-level tests, run on the device (Diagnostics) ----------
set(TESTS classify operands jit mem mmu exc jit_region dt_fixup)
set(SELFTEST_SRC ${GEN}/harness.S ${GEN}/jit_programs.S ${GEN}/mem_programs.S ${GEN}/exc_programs.S
                 ${CMAKE_CURRENT_SOURCE_DIR}/selftest/lse2/lse2_programs.S ${CMAKE_CURRENT_SOURCE_DIR}/selftest/lse2/test_lse2_guest.c
                 ${CMAKE_CURRENT_SOURCE_DIR}/selftest/code_cache/test_code_cache.c
                 ${GEN}/classify_cases.s ${GEN}/operand_cases.s)
foreach(t ${TESTS})
    list(APPEND SELFTEST_SRC ${HENGE}/tests/test_${t}.c)
    set_source_files_properties(${HENGE}/tests/test_${t}.c PROPERTIES COMPILE_DEFINITIONS main=mitahoe_test_${t}_main)
endforeach()
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/selftest/lse2/test_lse2_guest.c PROPERTIES COMPILE_DEFINITIONS main=mitahoe_test_lse2_main)
set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/selftest/code_cache/test_code_cache.c PROPERTIES COMPILE_DEFINITIONS main=mitahoe_test_code_cache_main)
add_library(selftest OBJECT ${SELFTEST_SRC})
target_include_directories(selftest PRIVATE ${GEN} $<TARGET_PROPERTY:engine,INTERFACE_INCLUDE_DIRECTORIES>)
target_compile_definitions(selftest PRIVATE MITAHOE_HOSTEMU)
target_compile_options(selftest PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-include ${PORT}/compat/mitahoe_compat.h -fblocks -w>
    # The test programs are assembled for the instructions macOS uses; whether this CPU runs them natively
    # is what the native half of each test finds out.
    $<$<COMPILE_LANGUAGE:ASM>:-march=armv8.5-a+sha3+fp16fml+fp16+sb+flagm>)

# ---- pvg-vulkan (Rust): the GPU device, Metal on Vulkan, AIR -> SPIR-V -----------
find_program(CARGO cargo HINTS $ENV{HOME}/.cargo/bin REQUIRED)
if(DEFINED ENV{CARGO_TARGET_DIR})
    set(CARGO_DIR $ENV{CARGO_TARGET_DIR})
else()
    set(CARGO_DIR ${CMAKE_BINARY_DIR}/cargo)
endif()
set(PVG_RS_LIB ${CARGO_DIR}/aarch64-linux-android/release/libpvg_vulkan.a)
set(RUST_LINKER ${ANDROID_TOOLCHAIN_ROOT}/bin/aarch64-linux-android${ANDROID_PLATFORM_LEVEL}-clang)
add_custom_target(pvg_vulkan_rs
    COMMAND ${CMAKE_COMMAND} -E env
        CARGO_TARGET_DIR=${CARGO_DIR}
        CARGO_TARGET_AARCH64_LINUX_ANDROID_LINKER=${RUST_LINKER}
        CC_aarch64_linux_android=${RUST_LINKER}
        AR_aarch64_linux_android=${CMAKE_AR}
        CARGO_PROFILE_RELEASE_LTO=thin
        CARGO_PROFILE_RELEASE_CODEGEN_UNITS=8
        ${CARGO} build --release --locked --target aarch64-linux-android
            --manifest-path ${MEDFA}/pvg-vulkan/Cargo.toml -p pvg-vulkan
            --no-default-features --features backend-vulkan
    BYPRODUCTS ${PVG_RS_LIB}
    WORKING_DIRECTORY ${MEDFA}/pvg-vulkan
    COMMENT "cargo: pvg-vulkan + metal2vulkan for aarch64-linux-android"
    USES_TERMINAL VERBATIM)
add_library(pvg_vulkan STATIC IMPORTED)
set_target_properties(pvg_vulkan PROPERTIES IMPORTED_LOCATION ${PVG_RS_LIB})

# ---- The app's library ---------------------------------------------------------
add_library(mitahoe SHARED
    ${NATIVE}/jni_bridge.c ${NATIVE}/host_probe.c ${NATIVE}/selftest.c ${NATIVE}/disk_tools.c ${NATIVE}/qcow2.c ${NATIVE}/bootrom.c
    ${NATIVE}/vk/mt_vulkan.c
    $<TARGET_OBJECTS:engine> $<TARGET_OBJECTS:selftest>
    $<TARGET_OBJECTS:r_plist> $<TARGET_OBJECTS:r_glue> $<TARGET_OBJECTS:r_usbmuxdc> $<TARGET_OBJECTS:r_imd>
    $<TARGET_OBJECTS:r_tatsu> $<TARGET_OBJECTS:r_irecv> $<TARGET_OBJECTS:r_muxd> $<TARGET_OBJECTS:r_idr>
    $<TARGET_OBJECTS:r_curl>)
target_include_directories(mitahoe PRIVATE $<TARGET_PROPERTY:engine,INTERFACE_INCLUDE_DIRECTORIES> ${NATIVE})
target_compile_definitions(mitahoe PRIVATE MITAHOE_HOSTEMU)
target_compile_options(mitahoe PRIVATE -include ${PORT}/compat/mitahoe_compat.h -fblocks -Wall)
add_dependencies(mitahoe pvg_vulkan_rs)
# Rust's std for Android needs these from the NDK (cargo --print native-static-libs).
if(HAVE_SLIRP)
    file(GLOB SLIRP_LIBS ${SLIRP}/lib/libslirp.a ${SLIRP}/lib/libglib-2.0.a ${SLIRP}/lib/libpcre2-8.a ${SLIRP}/lib/libintl.a)
    target_link_libraries(mitahoe PRIVATE ${SLIRP_LIBS})
endif()
target_link_libraries(mitahoe PRIVATE aaudio pvg_vulkan zip lzfse mbedtls_all blocksruntime ZLIB::ZLIB android log dl m unwind)
# Calls inside the library bind to it directly: no PLT stub between the JIT's assembly thunks and the engine's C code.
# A PLT stub uses x16/x17 (AAPCS IP0/IP1), which Henge's thunks expect to survive (a direct call on Darwin and in a
# static executable); the tablet's mem suite showed guest x16/x17 coming back as a GOT slot and a function address.
target_link_options(mitahoe PRIVATE -Wl,--no-undefined -Wl,-z,max-page-size=16384 -Wl,-Bsymbolic)
