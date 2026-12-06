/*
 * MiTahoe: host Vulkan, for the virtual GPU's backend and for the GPU Manager.
 * Drivers: the system's (Qualcomm's Adreno driver through libvulkan.so) or a
 * Mesa Turnip ICD the user imported (loaded directly from the app's files).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef MITAHOE_VULKAN_H
#define MITAHOE_VULKAN_H

#define VK_NO_PROTOTYPES 1
#define VK_USE_PLATFORM_ANDROID_KHR 1
#include <vulkan/vulkan.h>

#include <stddef.h>
#include <stdint.h>

typedef struct MtVkLib {
    void *handle;
    PFN_vkGetInstanceProcAddr gipa;
    int custom; /* 1: an ICD loaded directly (Turnip) */
    char path[512];
} MtVkLib;

/* driver_path NULL or "": the system's libvulkan.so. Returns 0 or -1 with err filled. */
int mt_vk_open(MtVkLib *lib, const char *driver_path, char *err, size_t errlen);
void mt_vk_close(MtVkLib *lib);

/* JSON describing every physical device: name, vendor, driver name/info, API and
   driver versions, memory heaps, the features the Metal translation relies on
   and the extensions that matter (zero-copy import, swapchain). Caller frees. */
char *mt_vk_probe_json(const char *driver_path);

/* A measured GPU workload on the transfer path (fill and copy of a 64 MB buffer,
   timed with GPU timestamps): proves the device executes work and gives GB/s.
   JSON, caller frees. */
char *mt_vk_transfer_bench_json(const char *driver_path);

/* Presentation to an ANativeWindow through a Vulkan swapchain. */
typedef struct MtVkPresenter MtVkPresenter;
struct ANativeWindow;
MtVkPresenter *mt_vk_presenter_create(const char *driver_path, struct ANativeWindow *window, int vsync, char *err,
                                      size_t errlen);
/* Copies one BGRA8 frame (width * 4 bytes per row) to the next swapchain image and presents it. */
int mt_vk_presenter_present_bgra(MtVkPresenter *p, const uint8_t *pixels, uint32_t width, uint32_t height);
uint64_t mt_vk_presenter_frames(MtVkPresenter *p);
void mt_vk_presenter_destroy(MtVkPresenter *p);

#endif
