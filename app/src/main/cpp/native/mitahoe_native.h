/*
 * MiTahoe: native services exposed to the JNI layer.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_NATIVE_H
#define MITAHOE_NATIVE_H

#include <stddef.h>
#include <stdint.h>

/* Boot ROM (bootrom.c) */
const char *mitahoe_bootrom_url(void);
uint64_t mitahoe_bootrom_block_offset(void);
uint32_t mitahoe_bootrom_block_length(void);
uint32_t mitahoe_bootrom_length(void);
int mitahoe_bootrom_genuine(const uint8_t *rom, size_t len);
int mitahoe_bootrom_unpack(const uint8_t *block, size_t block_len, uint8_t *rom_out);

/* Virtual GPU counters (pvg_medfa.c). Every value counts work that happened, never an estimate. */
typedef struct {
    int backend_built;          /* the Vulkan engine is compiled in */
    uint64_t submits;           /* Vulkan queue submits of draw batches */
    uint64_t draws;             /* Metal draws executed in them */
    uint64_t dispatches;        /* Metal compute dispatches executed */
    uint64_t shaders_compiled;  /* AIR shaders translated to SPIR-V and built into pipelines */
    uint64_t metal_translated;  /* draws + dispatches */
    uint64_t gpu_stamps;        /* GPU completions observed */
    uint64_t device_lost;
    uint64_t gpu_frames;        /* scanouts painted from the guest's GPU output */
    uint64_t irqs;              /* interrupts delivered to the guest driver */
    uint64_t scanout_failures;
    /* The guest's driver at the device: MMIO accesses to the gfx and IOSurface windows. All zero means macOS's
       AppleParavirtGPU driver never reached the device (a boot or matching problem, not a Vulkan one). */
    uint64_t gfx_reads, gfx_writes, iosfc_reads, iosfc_writes;
    uint64_t first_access_ms;   /* ms after the device was created, 0 if never */
} MitahoePvgStats;
int mitahoe_pvg_stats(MitahoePvgStats *s);

/* Host probe (host_probe.c): JSON, caller frees. */
char *mitahoe_host_probe_json(void);

/* Self-tests (selftest.c): runs Henge's instruction-level suites on this device. JSON, caller frees. */
char *mitahoe_selftest_json(const char *which);

/* Virtual disks (disk_tools.c) */
int mitahoe_disk_create_sparse(const char *path, uint64_t bytes, char *err, size_t errlen);
int mitahoe_disk_resize(const char *path, uint64_t bytes, char *err, size_t errlen);
/* Bytes actually allocated on the host for a sparse file. */
int64_t mitahoe_disk_allocated(const char *path);

/* The machine itself is driven through Henge's app bridge (ios/Henge/Native/henge-vm.h), from jni_bridge.c. */

#endif
