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

/* Virtual GPU counters (pvg_vulkan.c) */
typedef struct {
    uint64_t commands;
    uint64_t metal_untranslated;
    uint64_t metal_translated;
    uint64_t swaps;
    uint64_t gpu_frames;
    uint64_t by_op[256];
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
