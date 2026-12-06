/*
 * MiTahoe: host Vulkan (see mt_vulkan.h).
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "mt_vulkan.h"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- A small growable string for JSON ---------------------------------- */
typedef struct {
    char *s;
    size_t n, cap;
} Str;

static void sf(Str *b, const char *fmt, ...) {
    va_list ap;
    for (;;) {
        size_t room = b->cap - b->n;
        va_start(ap, fmt);
        int k = b->s ? vsnprintf(b->s + b->n, room, fmt, ap) : -1;
        va_end(ap);
        if (k >= 0 && (size_t)k < room) {
            b->n += (size_t)k;
            return;
        }
        size_t want = b->cap ? b->cap * 2 : 4096;
        while (k >= 0 && want < b->n + (size_t)k + 1) want *= 2;
        char *t = realloc(b->s, want);
        if (!t) return;
        b->s = t;
        b->cap = want;
    }
}

/* JSON string escape of a short text. */
static void sq(Str *b, const char *t) {
    sf(b, "\"");
    for (; t && *t; t++) {
        unsigned char c = (unsigned char)*t;
        if (c == '"' || c == '\\') sf(b, "\\%c", c);
        else if (c < 0x20) sf(b, "\\u%04x", c);
        else sf(b, "%c", c);
    }
    sf(b, "\"");
}

/* ---- Loading ------------------------------------------------------------ */

int mt_vk_open(MtVkLib *lib, const char *driver_path, char *err, size_t errlen) {
    memset(lib, 0, sizeof *lib);
    int custom = driver_path && *driver_path;
    const char *path = custom ? driver_path : "libvulkan.so";
    lib->handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (!lib->handle) {
        snprintf(err, errlen, "dlopen %s: %s", path, dlerror());
        return -1;
    }
    if (custom) {
        /* An ICD: the loader interface entry point first, then a plain export (Android Turnip builds have both). */
        typedef VkResult (*Negotiate)(uint32_t *);
        Negotiate neg = (Negotiate)dlsym(lib->handle, "vk_icdNegotiateLoaderICDInterfaceVersion");
        if (neg) {
            uint32_t v = 5;
            neg(&v);
        }
        lib->gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib->handle, "vk_icdGetInstanceProcAddr");
    }
    if (!lib->gipa) lib->gipa = (PFN_vkGetInstanceProcAddr)dlsym(lib->handle, "vkGetInstanceProcAddr");
    if (!lib->gipa) {
        snprintf(err, errlen, "%s exports no vkGetInstanceProcAddr", path);
        dlclose(lib->handle);
        lib->handle = NULL;
        return -1;
    }
    lib->custom = custom;
    snprintf(lib->path, sizeof lib->path, "%s", path);
    return 0;
}

void mt_vk_close(MtVkLib *lib) {
    if (lib->handle) dlclose(lib->handle);
    memset(lib, 0, sizeof *lib);
}

#define GIPA(inst, name) PFN_##name name = (PFN_##name)lib->gipa(inst, #name)

static VkInstance make_instance(MtVkLib *lib, int surface, VkResult *res) {
    GIPA(NULL, vkCreateInstance);
    GIPA(NULL, vkEnumerateInstanceVersion);
    uint32_t api = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&api);
    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO, NULL, "MiTahoe", 1, "MiTahoe vGPU", 1,
                             api >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : api >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0};
    const char *exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
                          VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME};
    VkInstanceCreateInfo ci = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = surface ? 2 : 0;
    ci.ppEnabledExtensionNames = exts;
    VkInstance inst = VK_NULL_HANDLE;
    *res = vkCreateInstance ? vkCreateInstance(&ci, NULL, &inst) : VK_ERROR_INITIALIZATION_FAILED;
    return *res == VK_SUCCESS ? inst : VK_NULL_HANDLE;
}

static const char *const WANTED_EXTS[] = {
    "VK_KHR_swapchain", "VK_EXT_external_memory_host", "VK_ANDROID_external_memory_android_hardware_buffer",
    "VK_KHR_external_memory_fd", "VK_EXT_descriptor_indexing", "VK_KHR_buffer_device_address",
    "VK_KHR_timeline_semaphore", "VK_KHR_shader_float16_int8", "VK_KHR_dynamic_rendering", "VK_KHR_synchronization2",
    "VK_EXT_custom_border_color", "VK_KHR_maintenance4", "VK_EXT_extended_dynamic_state", "VK_KHR_shader_non_semantic_info",
    "VK_KHR_pipeline_library", "VK_EXT_graphics_pipeline_library", "VK_KHR_portability_subset", "VK_EXT_robustness2",
    "VK_KHR_push_descriptor", "VK_EXT_depth_clip_enable", "VK_KHR_sampler_ycbcr_conversion",
};

char *mt_vk_probe_json(const char *driver_path) {
    Str b = {0};
    MtVkLib l, *lib = &l;
    char err[600];
    if (mt_vk_open(lib, driver_path, err, sizeof err) != 0) {
        sf(&b, "{\"ok\":false,\"error\":");
        sq(&b, err);
        sf(&b, "}");
        return b.s;
    }
    VkResult r;
    VkInstance inst = make_instance(lib, 0, &r);
    if (!inst) {
        sf(&b, "{\"ok\":false,\"error\":\"vkCreateInstance failed (%d)\",\"driver\":", (int)r);
        sq(&b, lib->path);
        sf(&b, "}");
        mt_vk_close(lib);
        return b.s;
    }
    GIPA(inst, vkEnumeratePhysicalDevices);
    GIPA(inst, vkGetPhysicalDeviceProperties);
    GIPA(inst, vkGetPhysicalDeviceProperties2);
    GIPA(inst, vkGetPhysicalDeviceFeatures2);
    GIPA(inst, vkGetPhysicalDeviceMemoryProperties);
    GIPA(inst, vkEnumerateDeviceExtensionProperties);
    GIPA(inst, vkGetPhysicalDeviceQueueFamilyProperties);
    GIPA(inst, vkDestroyInstance);
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(inst, &n, NULL);
    VkPhysicalDevice pds[8];
    if (n > 8) n = 8;
    vkEnumeratePhysicalDevices(inst, &n, pds);
    sf(&b, "{\"ok\":true,\"driver_library\":");
    sq(&b, lib->path);
    sf(&b, ",\"custom_icd\":%s,\"devices\":[", lib->custom ? "true" : "false");
    for (uint32_t i = 0; i < n; i++) {
        VkPhysicalDeviceProperties p;
        vkGetPhysicalDeviceProperties(pds[i], &p);
        VkPhysicalDeviceDriverProperties drv = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
        VkPhysicalDeviceProperties2 p2 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &drv};
        int have_p2 = vkGetPhysicalDeviceProperties2 && p.apiVersion >= VK_API_VERSION_1_1;
        if (have_p2) vkGetPhysicalDeviceProperties2(pds[i], &p2);
        sf(&b, "%s{\"name\":", i ? "," : "");
        sq(&b, p.deviceName);
        sf(&b, ",\"vendor_id\":%u,\"device_id\":%u,\"api\":\"%u.%u.%u\",\"driver_version\":%u", p.vendorID, p.deviceID,
           VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion),
           p.driverVersion);
        if (have_p2) {
            sf(&b, ",\"driver_name\":");
            sq(&b, drv.driverName);
            sf(&b, ",\"driver_info\":");
            sq(&b, drv.driverInfo);
            sf(&b, ",\"driver_id\":%d", (int)drv.driverID);
        }
        sf(&b, ",\"limits\":{\"max_image_2d\":%u,\"max_storage_buffer_range\":%u,\"max_push_constants\":%u,"
               "\"max_bound_descriptor_sets\":%u,\"timestamp_period_ns\":%.3f,\"max_compute_shared_memory\":%u}",
           p.limits.maxImageDimension2D, p.limits.maxStorageBufferRange, p.limits.maxPushConstantsSize,
           p.limits.maxBoundDescriptorSets, (double)p.limits.timestampPeriod, p.limits.maxComputeSharedMemorySize);
        if (vkGetPhysicalDeviceFeatures2 && p.apiVersion >= VK_API_VERSION_1_2) {
            VkPhysicalDeviceVulkan12Features f12 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
            VkPhysicalDeviceVulkan11Features f11 = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &f12};
            VkPhysicalDeviceFeatures2 f = {VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &f11};
            vkGetPhysicalDeviceFeatures2(pds[i], &f);
            sf(&b, ",\"features\":{\"shaderFloat16\":%d,\"shaderInt8\":%d,\"storageBuffer8BitAccess\":%d,"
                   "\"storageBuffer16BitAccess\":%d,\"descriptorIndexing\":%d,\"runtimeDescriptorArray\":%d,"
                   "\"bufferDeviceAddress\":%d,\"timelineSemaphore\":%d,\"shaderInt64\":%d,\"shaderFloat64\":%d,"
                   "\"textureCompressionBC\":%d,\"textureCompressionASTC_LDR\":%d,\"independentBlend\":%d,"
                   "\"geometryShader\":%d,\"tessellationShader\":%d,\"depthClamp\":%d,\"samplerAnisotropy\":%d,"
                   "\"fragmentStoresAndAtomics\":%d,\"variablePointers\":%d}",
               f12.shaderFloat16, f12.shaderInt8, f12.storageBuffer8BitAccess, f11.storageBuffer16BitAccess,
               f12.descriptorIndexing, f12.runtimeDescriptorArray, f12.bufferDeviceAddress, f12.timelineSemaphore,
               f.features.shaderInt64, f.features.shaderFloat64, f.features.textureCompressionBC,
               f.features.textureCompressionASTC_LDR, f.features.independentBlend, f.features.geometryShader,
               f.features.tessellationShader, f.features.depthClamp, f.features.samplerAnisotropy,
               f.features.fragmentStoresAndAtomics, f11.variablePointers);
        }
        VkPhysicalDeviceMemoryProperties mp;
        vkGetPhysicalDeviceMemoryProperties(pds[i], &mp);
        sf(&b, ",\"memory_heaps\":[");
        for (uint32_t h = 0; h < mp.memoryHeapCount; h++)
            sf(&b, "%s{\"bytes\":%llu,\"device_local\":%s}", h ? "," : "", (unsigned long long)mp.memoryHeaps[h].size,
               (mp.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? "true" : "false");
        sf(&b, "]");
        uint32_t ne = 0;
        vkEnumerateDeviceExtensionProperties(pds[i], NULL, &ne, NULL);
        VkExtensionProperties *ext = calloc(ne ? ne : 1, sizeof *ext);
        if (ext) vkEnumerateDeviceExtensionProperties(pds[i], NULL, &ne, ext);
        sf(&b, ",\"extension_count\":%u,\"extensions\":{", ne);
        for (size_t w = 0; w < sizeof WANTED_EXTS / sizeof *WANTED_EXTS; w++) {
            int has = 0;
            for (uint32_t k = 0; ext && k < ne; k++)
                if (!strcmp(ext[k].extensionName, WANTED_EXTS[w])) has = 1;
            sf(&b, "%s\"%s\":%s", w ? "," : "", WANTED_EXTS[w], has ? "true" : "false");
        }
        sf(&b, "}");
        free(ext);
        uint32_t nq = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pds[i], &nq, NULL);
        sf(&b, ",\"queue_families\":%u}", nq);
    }
    sf(&b, "]}");
    vkDestroyInstance(inst, NULL);
    mt_vk_close(lib);
    return b.s;
}

/* ---- Device setup shared by the bench and the presenter ------------------- */

typedef struct {
    MtVkLib lib;
    VkInstance inst;
    VkPhysicalDevice pd;
    VkDevice dev;
    VkQueue queue;
    uint32_t qfam;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties mem;
    PFN_vkGetDeviceProcAddr gdpa;
} Ctx;

#define D(name) PFN_##name name = (PFN_##name)c->gdpa(c->dev, #name)
#define I(name) PFN_##name name = (PFN_##name)c->lib.gipa(c->inst, #name)

static int ctx_open(Ctx *c, const char *driver_path, int surface, int swapchain, char *err, size_t errlen) {
    memset(c, 0, sizeof *c);
    if (mt_vk_open(&c->lib, driver_path, err, errlen) != 0) return -1;
    VkResult r;
    c->inst = make_instance(&c->lib, surface, &r);
    if (!c->inst) {
        snprintf(err, errlen, "vkCreateInstance: %d", (int)r);
        mt_vk_close(&c->lib);
        return -1;
    }
    I(vkEnumeratePhysicalDevices);
    I(vkGetPhysicalDeviceProperties);
    I(vkGetPhysicalDeviceMemoryProperties);
    I(vkGetPhysicalDeviceQueueFamilyProperties);
    I(vkCreateDevice);
    I(vkGetDeviceProcAddr);
    uint32_t n = 1;
    if (vkEnumeratePhysicalDevices(c->inst, &n, &c->pd) < 0 || n == 0) {
        snprintf(err, errlen, "no Vulkan device");
        return -1;
    }
    vkGetPhysicalDeviceProperties(c->pd, &c->props);
    vkGetPhysicalDeviceMemoryProperties(c->pd, &c->mem);
    uint32_t nq = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(c->pd, &nq, NULL);
    VkQueueFamilyProperties qf[16];
    if (nq > 16) nq = 16;
    vkGetPhysicalDeviceQueueFamilyProperties(c->pd, &nq, qf);
    c->qfam = ~0u;
    for (uint32_t i = 0; i < nq; i++)
        if (qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { c->qfam = i; break; }
    if (c->qfam == ~0u) {
        snprintf(err, errlen, "no graphics queue");
        return -1;
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, NULL, 0, c->qfam, 1, &prio};
    const char *dexts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = swapchain ? 1 : 0;
    dci.ppEnabledExtensionNames = dexts;
    r = vkCreateDevice(c->pd, &dci, NULL, &c->dev);
    if (r != VK_SUCCESS) {
        snprintf(err, errlen, "vkCreateDevice: %d", (int)r);
        return -1;
    }
    c->gdpa = vkGetDeviceProcAddr;
    D(vkGetDeviceQueue);
    vkGetDeviceQueue(c->dev, c->qfam, 0, &c->queue);
    return 0;
}

static void ctx_close(Ctx *c) {
    if (c->dev) {
        D(vkDestroyDevice);
        vkDestroyDevice(c->dev, NULL);
    }
    if (c->inst) {
        I(vkDestroyInstance);
        vkDestroyInstance(c->inst, NULL);
    }
    mt_vk_close(&c->lib);
}

static int32_t mem_type(Ctx *c, uint32_t bits, VkMemoryPropertyFlags want) {
    for (uint32_t i = 0; i < c->mem.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (c->mem.memoryTypes[i].propertyFlags & want) == want) return (int32_t)i;
    return -1;
}

static int make_buffer(Ctx *c, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags want, VkBuffer *buf,
                       VkDeviceMemory *mem) {
    D(vkCreateBuffer);
    D(vkGetBufferMemoryRequirements);
    D(vkAllocateMemory);
    D(vkBindBufferMemory);
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, NULL, 0, size, usage, VK_SHARING_MODE_EXCLUSIVE};
    if (vkCreateBuffer(c->dev, &bci, NULL, buf) != VK_SUCCESS) return -1;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(c->dev, *buf, &req);
    int32_t t = mem_type(c, req.memoryTypeBits, want);
    if (t < 0) return -1;
    VkMemoryAllocateInfo ai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, (uint32_t)t};
    if (vkAllocateMemory(c->dev, &ai, NULL, mem) != VK_SUCCESS) return -1;
    return vkBindBufferMemory(c->dev, *buf, *mem, 0) == VK_SUCCESS ? 0 : -1;
}

char *mt_vk_transfer_bench_json(const char *driver_path) {
    Str b = {0};
    char err[600];
    Ctx cc, *c = &cc;
    if (ctx_open(c, driver_path, 0, 0, err, sizeof err) != 0) {
        sf(&b, "{\"ok\":false,\"error\":");
        sq(&b, err);
        sf(&b, "}");
        ctx_close(c);
        return b.s;
    }
    D(vkCreateCommandPool);
    D(vkAllocateCommandBuffers);
    D(vkBeginCommandBuffer);
    D(vkEndCommandBuffer);
    D(vkCmdFillBuffer);
    D(vkCmdCopyBuffer);
    D(vkCmdWriteTimestamp);
    D(vkCmdPipelineBarrier);
    D(vkCreateQueryPool);
    D(vkGetQueryPoolResults);
    D(vkQueueSubmit);
    D(vkQueueWaitIdle);
    D(vkDestroyBuffer);
    D(vkFreeMemory);
    D(vkDestroyQueryPool);
    D(vkDestroyCommandPool);
    D(vkCmdResetQueryPool);
    const VkDeviceSize size = 64u << 20;
    VkBuffer a = 0, bb = 0;
    VkDeviceMemory am = 0, bm = 0;
    VkCommandPool pool = 0;
    VkQueryPool qp = 0;
    int ok = make_buffer(c, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &a, &am) == 0 &&
             make_buffer(c, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, &bb, &bm) == 0;
    double fill_ms = -1, copy_ms = -1;
    if (ok) {
        VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, 0, c->qfam};
        VkQueryPoolCreateInfo qci = {VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO, NULL, 0, VK_QUERY_TYPE_TIMESTAMP, 3};
        VkCommandBuffer cb;
        VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, 0, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        ok = vkCreateCommandPool(c->dev, &pci, NULL, &pool) == VK_SUCCESS && vkCreateQueryPool(c->dev, &qci, NULL, &qp) == VK_SUCCESS;
        cai.commandPool = pool;
        ok = ok && vkAllocateCommandBuffers(c->dev, &cai, &cb) == VK_SUCCESS;
        if (ok) {
            VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
            vkBeginCommandBuffer(cb, &bi);
            vkCmdResetQueryPool(cb, qp, 0, 3);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, qp, 0);
            vkCmdFillBuffer(cb, a, 0, size, 0x5a5a5a5au);
            VkMemoryBarrier mb = {VK_STRUCTURE_TYPE_MEMORY_BARRIER, NULL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT};
            vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, qp, 1);
            VkBufferCopy region = {0, 0, size};
            vkCmdCopyBuffer(cb, a, bb, 1, &region);
            vkCmdWriteTimestamp(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, qp, 2);
            vkEndCommandBuffer(cb);
            VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cb;
            ok = vkQueueSubmit(c->queue, 1, &si, VK_NULL_HANDLE) == VK_SUCCESS && vkQueueWaitIdle(c->queue) == VK_SUCCESS;
            uint64_t ts[3] = {0};
            if (ok && vkGetQueryPoolResults(c->dev, qp, 0, 3, sizeof ts, ts, 8, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS) {
                double period = c->props.limits.timestampPeriod;
                fill_ms = (double)(ts[1] - ts[0]) * period / 1e6;
                copy_ms = (double)(ts[2] - ts[1]) * period / 1e6;
            }
        }
    }
    sf(&b, "{\"ok\":%s,\"device\":", ok && fill_ms > 0 ? "true" : "false");
    sq(&b, c->props.deviceName);
    sf(&b, ",\"bytes\":%llu,\"fill_ms\":%.3f,\"copy_ms\":%.3f,\"fill_gbps\":%.2f,\"copy_gbps\":%.2f}",
       (unsigned long long)size, fill_ms, copy_ms, fill_ms > 0 ? size / (fill_ms * 1e6) : 0.0,
       copy_ms > 0 ? 2.0 * size / (copy_ms * 1e6) : 0.0);
    if (qp) vkDestroyQueryPool(c->dev, qp, NULL);
    if (pool) vkDestroyCommandPool(c->dev, pool, NULL);
    if (a) vkDestroyBuffer(c->dev, a, NULL);
    if (bb) vkDestroyBuffer(c->dev, bb, NULL);
    if (am) vkFreeMemory(c->dev, am, NULL);
    if (bm) vkFreeMemory(c->dev, bm, NULL);
    ctx_close(c);
    return b.s;
}

/* ---- Presenter ------------------------------------------------------------ */

struct MtVkPresenter {
    Ctx c;
    VkSurfaceKHR surface;
    VkSwapchainKHR swapchain;
    VkFormat format;
    VkExtent2D extent;
    uint32_t nimages;
    VkImage images[8];
    VkCommandPool pool;
    VkCommandBuffer cb;
    VkFence fence;
    VkSemaphore acquired, done;
    VkBuffer staging;
    VkDeviceMemory staging_mem;
    void *staging_ptr;
    VkDeviceSize staging_size;
    uint64_t frames;
};

MtVkPresenter *mt_vk_presenter_create(const char *driver_path, struct ANativeWindow *window, int vsync, char *err,
                                      size_t errlen) {
    MtVkPresenter *p = calloc(1, sizeof *p);
    if (!p) return NULL;
    Ctx *c = &p->c;
    if (ctx_open(c, driver_path, 1, 1, err, errlen) != 0) goto fail;
    I(vkCreateAndroidSurfaceKHR);
    I(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    I(vkGetPhysicalDeviceSurfaceFormatsKHR);
    I(vkGetPhysicalDeviceSurfacePresentModesKHR);
    VkAndroidSurfaceCreateInfoKHR sci = {VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR, NULL, 0, window};
    if (!vkCreateAndroidSurfaceKHR || vkCreateAndroidSurfaceKHR(c->inst, &sci, NULL, &p->surface) != VK_SUCCESS) {
        snprintf(err, errlen, "vkCreateAndroidSurfaceKHR failed");
        goto fail;
    }
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(c->pd, p->surface, &caps);
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) {
        snprintf(err, errlen, "swapchain images cannot be copied to on this driver");
        goto fail;
    }
    uint32_t nf = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(c->pd, p->surface, &nf, NULL);
    VkSurfaceFormatKHR fmts[32];
    if (nf > 32) nf = 32;
    vkGetPhysicalDeviceSurfaceFormatsKHR(c->pd, p->surface, &nf, fmts);
    p->format = VK_FORMAT_UNDEFINED;
    for (uint32_t i = 0; i < nf; i++)
        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM) p->format = fmts[i].format;
    for (uint32_t i = 0; i < nf && p->format == VK_FORMAT_UNDEFINED; i++)
        if (fmts[i].format == VK_FORMAT_R8G8B8A8_UNORM) p->format = fmts[i].format;
    if (p->format == VK_FORMAT_UNDEFINED) {
        snprintf(err, errlen, "no 8-bit RGBA swapchain format");
        goto fail;
    }
    uint32_t nm = 0;
    VkPresentModeKHR modes[8], mode = VK_PRESENT_MODE_FIFO_KHR;
    vkGetPhysicalDeviceSurfacePresentModesKHR(c->pd, p->surface, &nm, NULL);
    if (nm > 8) nm = 8;
    vkGetPhysicalDeviceSurfacePresentModesKHR(c->pd, p->surface, &nm, modes);
    for (uint32_t i = 0; i < nm && !vsync; i++)
        if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) mode = modes[i];
    p->extent = caps.currentExtent;
    if (p->extent.width == 0xffffffffu) p->extent = (VkExtent2D){1280, 800};
    D(vkCreateSwapchainKHR);
    D(vkGetSwapchainImagesKHR);
    VkSwapchainCreateInfoKHR sw = {VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sw.surface = p->surface;
    sw.minImageCount = caps.minImageCount + 1 <= caps.maxImageCount || !caps.maxImageCount ? caps.minImageCount + 1 : caps.minImageCount;
    sw.imageFormat = p->format;
    sw.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    sw.imageExtent = p->extent;
    sw.imageArrayLayers = 1;
    sw.imageUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sw.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sw.preTransform = caps.currentTransform;
    sw.compositeAlpha = (caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR) ? VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR
                                                                                         : VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    sw.presentMode = mode;
    sw.clipped = VK_TRUE;
    if (vkCreateSwapchainKHR(c->dev, &sw, NULL, &p->swapchain) != VK_SUCCESS) {
        snprintf(err, errlen, "vkCreateSwapchainKHR failed");
        goto fail;
    }
    p->nimages = 8;
    vkGetSwapchainImagesKHR(c->dev, p->swapchain, &p->nimages, p->images);
    D(vkCreateCommandPool);
    D(vkAllocateCommandBuffers);
    D(vkCreateFence);
    D(vkCreateSemaphore);
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, NULL, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, c->qfam};
    VkCommandBufferAllocateInfo cai = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, NULL, 0, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT};
    VkSemaphoreCreateInfo smi = {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (vkCreateCommandPool(c->dev, &pci, NULL, &p->pool) != VK_SUCCESS) goto fail;
    cai.commandPool = p->pool;
    if (vkAllocateCommandBuffers(c->dev, &cai, &p->cb) != VK_SUCCESS || vkCreateFence(c->dev, &fci, NULL, &p->fence) != VK_SUCCESS ||
        vkCreateSemaphore(c->dev, &smi, NULL, &p->acquired) != VK_SUCCESS || vkCreateSemaphore(c->dev, &smi, NULL, &p->done) != VK_SUCCESS)
        goto fail;
    return p;
fail:
    mt_vk_presenter_destroy(p);
    return NULL;
}

int mt_vk_presenter_present_bgra(MtVkPresenter *p, const uint8_t *pixels, uint32_t width, uint32_t height) {
    Ctx *c = &p->c;
    D(vkWaitForFences);
    D(vkResetFences);
    D(vkAcquireNextImageKHR);
    D(vkBeginCommandBuffer);
    D(vkEndCommandBuffer);
    D(vkCmdPipelineBarrier);
    D(vkCmdCopyBufferToImage);
    D(vkCmdClearColorImage);
    D(vkQueueSubmit);
    D(vkQueuePresentKHR);
    D(vkMapMemory);
    D(vkDestroyBuffer);
    D(vkFreeMemory);
    VkDeviceSize need = (VkDeviceSize)width * height * 4;
    if (need > p->staging_size) {
        vkWaitForFences(c->dev, 1, &p->fence, VK_TRUE, UINT64_MAX);
        if (p->staging) vkDestroyBuffer(c->dev, p->staging, NULL), vkFreeMemory(c->dev, p->staging_mem, NULL);
        p->staging = 0, p->staging_mem = 0, p->staging_size = 0;
        if (make_buffer(c, need, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, &p->staging, &p->staging_mem) != 0 ||
            vkMapMemory(c->dev, p->staging_mem, 0, need, 0, &p->staging_ptr) != VK_SUCCESS)
            return -1;
        p->staging_size = need;
    }
    vkWaitForFences(c->dev, 1, &p->fence, VK_TRUE, UINT64_MAX);
    uint32_t idx;
    VkResult r = vkAcquireNextImageKHR(c->dev, p->swapchain, UINT64_MAX, p->acquired, VK_NULL_HANDLE, &idx);
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) return -1;
    vkResetFences(c->dev, 1, &p->fence);
    if (p->format == VK_FORMAT_R8G8B8A8_UNORM) { /* swizzle on the CPU when the swapchain is RGBA */
        uint8_t *d = p->staging_ptr;
        for (VkDeviceSize k = 0; k < need; k += 4) d[k] = pixels[k + 2], d[k + 1] = pixels[k + 1], d[k + 2] = pixels[k], d[k + 3] = 255;
    } else {
        memcpy(p->staging_ptr, pixels, need);
    }
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    vkBeginCommandBuffer(p->cb, &bi);
    VkImageSubresourceRange range = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageMemoryBarrier to_dst = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, NULL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                                   VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                                   VK_QUEUE_FAMILY_IGNORED, p->images[idx], range};
    vkCmdPipelineBarrier(p->cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL, 1, &to_dst);
    VkClearColorValue black = {{0, 0, 0, 1}};
    vkCmdClearColorImage(p->cb, p->images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    uint32_t w = width < p->extent.width ? width : p->extent.width, h = height < p->extent.height ? height : p->extent.height;
    VkBufferImageCopy region = {0, width, height, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                                {(int32_t)((p->extent.width - w) / 2), (int32_t)((p->extent.height - h) / 2), 0}, {w, h, 1}};
    vkCmdCopyBufferToImage(p->cb, p->staging, p->images[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    VkImageMemoryBarrier to_present = to_dst;
    to_present.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_present.dstAccessMask = 0;
    to_present.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_present.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(p->cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, NULL, 0, NULL, 1, &to_present);
    vkEndCommandBuffer(p->cb);
    VkPipelineStageFlags wait = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO, NULL, 1, &p->acquired, &wait, 1, &p->cb, 1, &p->done};
    if (vkQueueSubmit(c->queue, 1, &si, p->fence) != VK_SUCCESS) return -1;
    VkPresentInfoKHR pi = {VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, NULL, 1, &p->done, 1, &p->swapchain, &idx, NULL};
    r = vkQueuePresentKHR(c->queue, &pi);
    if (r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR) __atomic_fetch_add(&p->frames, 1, __ATOMIC_RELAXED);
    return r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR ? 0 : -1;
}

uint64_t mt_vk_presenter_frames(MtVkPresenter *p) { return p ? __atomic_load_n(&p->frames, __ATOMIC_RELAXED) : 0; }

void mt_vk_presenter_destroy(MtVkPresenter *p) {
    if (!p) return;
    Ctx *c = &p->c;
    if (c->dev) {
        D(vkDeviceWaitIdle);
        D(vkDestroySwapchainKHR);
        D(vkDestroyCommandPool);
        D(vkDestroyFence);
        D(vkDestroySemaphore);
        D(vkDestroyBuffer);
        D(vkFreeMemory);
        vkDeviceWaitIdle(c->dev);
        if (p->staging) vkDestroyBuffer(c->dev, p->staging, NULL);
        if (p->staging_mem) vkFreeMemory(c->dev, p->staging_mem, NULL);
        if (p->fence) vkDestroyFence(c->dev, p->fence, NULL);
        if (p->acquired) vkDestroySemaphore(c->dev, p->acquired, NULL);
        if (p->done) vkDestroySemaphore(c->dev, p->done, NULL);
        if (p->pool) vkDestroyCommandPool(c->dev, p->pool, NULL);
        if (p->swapchain) vkDestroySwapchainKHR(c->dev, p->swapchain, NULL);
    }
    if (p->surface && c->inst) {
        I(vkDestroySurfaceKHR);
        vkDestroySurfaceKHR(c->inst, p->surface, NULL);
    }
    ctx_close(c);
    free(p);
}
