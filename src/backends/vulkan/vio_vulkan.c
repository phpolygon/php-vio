/*
 * php-vio - Vulkan Backend implementation
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "php.h"

#ifdef HAVE_VULKAN

#include <vulkan/vulkan.h>

#include "../../../include/vio_platform.h"
#include "vio_vulkan.h"
#include "vio_vulkan_3d.h"   /* VK3D_B_SAMPLER0: set-0 bindings before the samplers */
#include "../../vio_cubemap.h"   /* bindless cube slots */
#include "../../vio_shader_cache.h"
#include "../../vio_texture.h"
#include "../../vio_font.h"
#include "../../vio_render_target.h"
#include "../../vio_buffer.h"
#include "../../vio_shader_compiler.h"
#include "../../vio_shader_reflect.h"
#include "../../upscale/vio_upscale.h"   /* device features native upscalers use (TEMPORAL-S3) */
#include "../../../include/vio_types.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

vio_vulkan_state vio_vk = {0};

/* ── Debug messenger ─────────────────────────────────────────────── */

static VKAPI_ATTR VkBool32 VKAPI_CALL vk_debug_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT type,
    const VkDebugUtilsMessengerCallbackDataEXT *data,
    void *user_data)
{
    (void)type; (void)user_data;
    /* AMD FidelityFX FSR 3.1.4 (signed amd_fidelityfx_vk.dll, TEMPORAL-S3):
     * its accumulate shader declares the luma history image rgba8 while the
     * SDK creates it R16G16B16A16_SFLOAT (ffx_fsr3upscaler.cpp) - an SDK bug
     * inside the runtime library, reported once per dispatch. Nothing vio can
     * act on; every other message still goes out. */
    if (data && data->pMessage && strstr(data->pMessage, "variable \"rw_luma_history\"")) return VK_FALSE;
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        php_error_docref(NULL, E_NOTICE, "Vulkan: %s", data->pMessage);
    }
    return VK_FALSE;
}

/* ── Helper: find memory type ────────────────────────────────────── */

static void vulkan_release_acceleration_structures(void);   /* ray query, defined with the transient helpers */
static void vulkan_release_rt_pipelines(void);              /* ray tracing pipeline, defined after it */

static uint32_t find_memory_type(uint32_t filter, VkMemoryPropertyFlags props)
{
    VkPhysicalDeviceMemoryProperties mem_props;
    vkGetPhysicalDeviceMemoryProperties(vio_vk.physical_device, &mem_props);
    for (uint32_t i = 0; i < mem_props.memoryTypeCount; i++) {
        if ((filter & (1 << i)) && (mem_props.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    return UINT32_MAX;
}

/* ── Helper: find depth format ───────────────────────────────────── */

static VkFormat find_depth_format(void)
{
    /* Stencil-carrying formats first: every depth attachment gets 8 stencil bits
     * like the D3D24S8 attachments of the D3D backends (VIO_FEATURE_STENCIL). */
    VkFormat candidates[] = { VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT };
    for (int i = 0; i < 3; i++) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(vio_vk.physical_device, candidates[i], &props);
        if (props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            vio_vk.depth_has_stencil = candidates[i] != VK_FORMAT_D32_SFLOAT;
            return candidates[i];
        }
    }
    vio_vk.depth_has_stencil = 0;
    return VK_FORMAT_D32_SFLOAT;
}

VkFormat vio_vk_depth_format(void)
{
    return find_depth_format();
}

/* ── Instance creation ───────────────────────────────────────────── */

static int create_instance(int debug)
{
    VkApplicationInfo app_info = {0};
    app_info.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName   = "php-vio";
    app_info.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
    app_info.pEngineName        = "php-vio";
    app_info.engineVersion      = VK_MAKE_VERSION(0, 1, 0);
    /* Vulkan 1.3 when the loader offers it, else 1.2: timeline semaphores,
     * synchronization2 and dynamic rendering are required (VULKAN-MODERN-PLAN).
     * An older loader cannot run the backend. */
    uint32_t loader_version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion(&loader_version) != VK_SUCCESS) loader_version = VK_API_VERSION_1_0;
    if (loader_version < VK_API_VERSION_1_2) {
        php_error_docref(NULL, E_WARNING, "Vulkan: the loader offers Vulkan %u.%u, vio needs 1.2 or newer",
                         VK_VERSION_MAJOR(loader_version), VK_VERSION_MINOR(loader_version));
        return -1;
    }
    vio_vk.instance_api = loader_version >= VK_API_VERSION_1_3 ? VK_API_VERSION_1_3 : VK_API_VERSION_1_2;
    vio_vk.instance_api_11 = 1;
    app_info.apiVersion         = vio_vk.instance_api;

    /* Required extensions from the platform (surface) + portability */
    uint32_t glfw_ext_count = 0;
    const char **glfw_extensions = NULL;
    if (vio_plat()->vk_instance_extensions) glfw_extensions = vio_plat()->vk_instance_extensions(&glfw_ext_count);

    /* Build extension list */
    uint32_t ext_count = glfw_ext_count;
    const char *extra_exts[24];
    uint32_t extra_count = 0;

    if (debug) {
        extra_exts[extra_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
    }
    /* HDR10 colour spaces for the swapchain (Block 10d), when the loader has them.
     * Native upscalers (TEMPORAL-S4, DLSS through NGX) name instance extensions
     * they need when their runtime is present; enabled when the loader offers them. */
    vio_vk.colorspace_ext = 0;
    {
        const char *ups_exts[16];
        int ups_count = vio_upscale_vk_extensions(NULL, ups_exts, 16);
        uint32_t n = 0;
        vkEnumerateInstanceExtensionProperties(NULL, &n, NULL);
        VkExtensionProperties *props = n ? (VkExtensionProperties *)malloc(n * sizeof(VkExtensionProperties)) : NULL;
        if (props) {
            vkEnumerateInstanceExtensionProperties(NULL, &n, props);
            for (uint32_t i = 0; i < n; i++) {
                if (strcmp(props[i].extensionName, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME) == 0) vio_vk.colorspace_ext = 1;
            }
            if (vio_vk.colorspace_ext) extra_exts[extra_count++] = VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME;
            for (int u = 0; u < ups_count && extra_count < 20; u++) {
                int offered = 0, dup = 0;
                for (uint32_t i = 0; i < n; i++) if (strcmp(props[i].extensionName, ups_exts[u]) == 0) offered = 1;
                for (uint32_t i = 0; i < glfw_ext_count; i++) if (strcmp(glfw_extensions[i], ups_exts[u]) == 0) dup = 1;
                for (uint32_t i = 0; i < extra_count; i++) if (strcmp(extra_exts[i], ups_exts[u]) == 0) dup = 1;
                if (offered && !dup) extra_exts[extra_count++] = ups_exts[u];
            }
            free(props);
        }
    }
#ifdef __APPLE__
    /* MoltenVK requires the portability enumeration extension + flag */
    extra_exts[extra_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
#endif

    uint32_t total_ext_count = ext_count + extra_count;
    const char **all_extensions = malloc(total_ext_count * sizeof(const char *));
    for (uint32_t i = 0; i < glfw_ext_count; i++) all_extensions[i] = glfw_extensions[i];
    for (uint32_t i = 0; i < extra_count; i++) all_extensions[ext_count + i] = extra_exts[i];

    VkInstanceCreateInfo create_info = {0};
    create_info.sType                   = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create_info.pApplicationInfo        = &app_info;
    create_info.enabledExtensionCount   = total_ext_count;
    create_info.ppEnabledExtensionNames = all_extensions;
#ifdef __APPLE__
    create_info.flags                   = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif

    const char *validation_layer = "VK_LAYER_KHRONOS_validation";
    if (debug) {
        create_info.enabledLayerCount   = 1;
        create_info.ppEnabledLayerNames = &validation_layer;
    }

    VkResult result = vkCreateInstance(&create_info, NULL, &vio_vk.instance);
    free(all_extensions);

    if (result != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to create Vulkan instance (VkResult %d)", result);
        return -1;
    }

    /* Set up debug messenger */
    if (debug) {
        VkDebugUtilsMessengerCreateInfoEXT dbg_info = {0};
        dbg_info.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        dbg_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        dbg_info.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                   VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        dbg_info.pfnUserCallback = vk_debug_callback;

        PFN_vkCreateDebugUtilsMessengerEXT func =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(vio_vk.instance, "vkCreateDebugUtilsMessengerEXT");
        if (func) {
            func(vio_vk.instance, &dbg_info, NULL, &vio_vk.debug_messenger);
        }
        vio_vk.debug_enabled = 1;
    }

    return 0;
}

/* ── Physical device selection ───────────────────────────────────── */

static int vk_device_has_ext(VkPhysicalDevice dev, const char *name)
{
    uint32_t n = 0;
    vkEnumerateDeviceExtensionProperties(dev, NULL, &n, NULL);
    VkExtensionProperties *e = n ? (VkExtensionProperties *)malloc(n * sizeof(*e)) : NULL;
    int found = 0;
    if (e) {
        vkEnumerateDeviceExtensionProperties(dev, NULL, &n, e);
        for (uint32_t i = 0; i < n && !found; i++) found = strcmp(e[i].extensionName, name) == 0;
        free(e);
    }
    return found;
}

/* VULKAN-MODERN-PLAN: timeline semaphores (core 1.2), synchronization2 and
 * dynamic rendering (core 1.3, or the KHR extensions on 1.2). Returns 1 when
 * the 1.3 core runs them, 2 when the extensions do, 0 when the device lacks one. */
static int vk_device_modern(VkPhysicalDevice dev)
{
    VkPhysicalDeviceProperties p;
    vkGetPhysicalDeviceProperties(dev, &p);
    if (p.apiVersion < VK_API_VERSION_1_2) return 0;
    int core13 = p.apiVersion >= VK_API_VERSION_1_3 && vio_vk.instance_api >= VK_API_VERSION_1_3;
    if (!core13 && (!vk_device_has_ext(dev, "VK_KHR_dynamic_rendering") || !vk_device_has_ext(dev, "VK_KHR_synchronization2")))
        return 0;
    VkPhysicalDeviceTimelineSemaphoreFeatures tl = {0};
    tl.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    VkPhysicalDeviceSynchronization2Features s2 = {0};
    s2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
    VkPhysicalDeviceDynamicRenderingFeatures dr = {0};
    dr.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
    tl.pNext = &s2;
    s2.pNext = &dr;
    VkPhysicalDeviceFeatures2 f2 = {0};
    f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    f2.pNext = &tl;
    vkGetPhysicalDeviceFeatures2(dev, &f2);
    if (!tl.timelineSemaphore || !s2.synchronization2 || !dr.dynamicRendering) return 0;
    return core13 ? 1 : 2;
}

/* The 'adapter' option of the context being created (vulkan_init), empty = any. */
static char vk_adapter_wanted[256];

static int select_physical_device(void)
{
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(vio_vk.instance, &count, NULL);
    if (count == 0) {
        php_error_docref(NULL, E_WARNING, "No Vulkan-capable GPU found");
        return -1;
    }

    VkPhysicalDevice *devices = malloc(count * sizeof(VkPhysicalDevice));
    vkEnumeratePhysicalDevices(vio_vk.instance, &count, devices);

    /* Pick the first device with the modern core and graphics + present queues */
    int modern_seen = 0;
    for (uint32_t i = 0; i < count; i++) {
        if (vk_adapter_wanted[0]) {
            VkPhysicalDeviceProperties props;
            vkGetPhysicalDeviceProperties(devices[i], &props);
            if (!vio_adapter_name_matches(props.deviceName, vk_adapter_wanted)) continue;
        }
        int modern = vk_device_modern(devices[i]);
        if (!modern) continue;
        modern_seen = 1;
        vio_vk.core13 = modern == 1;
        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &qf_count, NULL);
        VkQueueFamilyProperties *qf_props = malloc(qf_count * sizeof(VkQueueFamilyProperties));
        vkGetPhysicalDeviceQueueFamilyProperties(devices[i], &qf_count, qf_props);

        int gfx_found = 0, present_found = 0;
        for (uint32_t j = 0; j < qf_count; j++) {
            if (qf_props[j].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
                vio_vk.graphics_family = j;
                gfx_found = 1;
            }

            VkBool32 present_support = VK_FALSE;
            if (vio_vk.surface) {
                vkGetPhysicalDeviceSurfaceSupportKHR(devices[i], j, vio_vk.surface, &present_support);
            }
            if (present_support) {
                vio_vk.present_family = j;
                present_found = 1;
            }

            if (gfx_found && present_found) break;
        }
        free(qf_props);

        if (gfx_found && present_found) {
            vio_vk.physical_device = devices[i];
            free(devices);
            return 0;
        }
    }

    free(devices);
    if (vk_adapter_wanted[0] && !modern_seen) {
        php_error_docref(NULL, E_WARNING, "Vulkan: adapter '%s' not found or not suitable", vk_adapter_wanted);
        return -1;
    }
    if (!modern_seen)
        php_error_docref(NULL, E_WARNING, "No suitable Vulkan GPU found: vio needs Vulkan 1.3, or 1.2 with "
                         "VK_KHR_dynamic_rendering and VK_KHR_synchronization2 (plus timeline semaphores)");
    else
        php_error_docref(NULL, E_WARNING, "No suitable Vulkan GPU found (need graphics + present queue)");
    return -1;
}

/* ── Logical device creation ─────────────────────────────────────── */

static int create_logical_device(void)
{
    float queue_priority = 1.0f;

    /* Unique queue families */
    uint32_t unique_families[2] = { vio_vk.graphics_family, vio_vk.present_family };
    uint32_t unique_count = (vio_vk.graphics_family == vio_vk.present_family) ? 1 : 2;

    VkDeviceQueueCreateInfo queue_infos[2] = {0};
    for (uint32_t i = 0; i < unique_count; i++) {
        queue_infos[i].sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queue_infos[i].queueFamilyIndex = unique_families[i];
        queue_infos[i].queueCount       = 1;
        queue_infos[i].pQueuePriorities = &queue_priority;
    }

    /* Device extensions: the swapchain, MoltenVK's portability subset, and
     * VK_KHR_fragment_shading_rate (+ its create_renderpass2 dependency) when the
     * device offers pipeline shading rates (Block 10c). */
    const char *device_extensions[48];
    uint32_t device_ext_count = 0;
    device_extensions[device_ext_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    /* Several features need the same extension (descriptor indexing: bindless
     * and ray query); a name must appear once in the list. */
#define VIO_VK_ADD_DEVICE_EXT(name) do { \
        const char *vio_ext_ = (name); int vio_dup_ = 0; \
        for (uint32_t vio_e_ = 0; vio_e_ < device_ext_count; vio_e_++) \
            if (strcmp(device_extensions[vio_e_], vio_ext_) == 0) vio_dup_ = 1; \
        if (!vio_dup_ && device_ext_count < (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) \
            device_extensions[device_ext_count++] = vio_ext_; \
    } while (0)

    uint32_t ext_count = 0;
    vkEnumerateDeviceExtensionProperties(vio_vk.physical_device, NULL, &ext_count, NULL);
    VkExtensionProperties *ext_props = malloc(ext_count * sizeof(VkExtensionProperties));
    vkEnumerateDeviceExtensionProperties(vio_vk.physical_device, NULL, &ext_count, ext_props);

    int has_portability = 0, has_rp2 = 0, has_vrs = 0, has_vpl = 0, has_bary = 0, has_a64 = 0;
    int has_f16 = 0, has_cd_nv = 0, has_cd_khr = 0, has_di = 0, has_m3 = 0;
    int has_as = 0, has_rq = 0, has_dho = 0, has_bda = 0, has_spv14 = 0, has_sfc = 0;
    int has_rtp = 0;
    int has_mesh = 0, has_fc = 0, has_cm = 0, has_vmm = 0, has_ssc = 0, has_lv = 0, has_ser = 0, has_omm = 0;
    int has_gmr2 = 0, has_dedicated = 0, has_amd_marker = 0, has_sep_ds = 0;   /* native upscaler runtimes (TEMPORAL-S3) */
    for (uint32_t i = 0; i < ext_count; i++) {
        if (strcmp(ext_props[i].extensionName, "VK_KHR_portability_subset") == 0) has_portability = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_create_renderpass2") == 0) has_rp2 = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_fragment_shading_rate") == 0) has_vrs = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_shader_viewport_index_layer") == 0) has_vpl = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_fragment_shader_barycentric") == 0) has_bary = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_shader_atomic_int64") == 0) has_a64 = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_shader_float16_int8") == 0) has_f16 = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_descriptor_indexing") == 0) has_di = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_maintenance3") == 0) has_m3 = 1;
        if (strcmp(ext_props[i].extensionName, "VK_NV_compute_shader_derivatives") == 0) has_cd_nv = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_compute_shader_derivatives") == 0) has_cd_khr = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_acceleration_structure") == 0) has_as = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_ray_query") == 0) has_rq = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_ray_tracing_pipeline") == 0) has_rtp = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_deferred_host_operations") == 0) has_dho = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_buffer_device_address") == 0) has_bda = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_descriptor_indexing") == 0) has_di = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_spirv_1_4") == 0) has_spv14 = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_shader_float_controls") == 0) has_sfc = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_mesh_shader") == 0) has_mesh = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_cooperative_matrix") == 0) has_cm = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_shader_long_vector") == 0) has_lv = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_ray_tracing_invocation_reorder") == 0) has_ser = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_opacity_micromap") == 0) has_omm = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_vulkan_memory_model") == 0) has_vmm = 1;
        if (strcmp(ext_props[i].extensionName, "VK_EXT_subgroup_size_control") == 0) has_ssc = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_shader_float_controls") == 0) has_fc = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_get_memory_requirements2") == 0) has_gmr2 = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_dedicated_allocation") == 0) has_dedicated = 1;
        if (strcmp(ext_props[i].extensionName, "VK_AMD_buffer_marker") == 0) has_amd_marker = 1;
        if (strcmp(ext_props[i].extensionName, "VK_KHR_separate_depth_stencil_layouts") == 0) has_sep_ds = 1;
    }
    free(ext_props);
    if (has_portability) VIO_VK_ADD_DEVICE_EXT("VK_KHR_portability_subset");
    /* gl_Layer written by the vertex stage (layered rendering without a
     * geometry stage, GEOMETRY-STAGES-PLAN 1c). */
    vio_vk.vertex_layer_supported = has_vpl;
    if (has_vpl) VIO_VK_ADD_DEVICE_EXT("VK_EXT_shader_viewport_index_layer");

    vio_vk.vrs_supported = 0;
    vio_vk.vrs_primitive = 0;
    vio_vk.vrs_rates     = 1 << VIO_SHADING_RATE_1X1;
    vio_vk.shading_rate  = VIO_SHADING_RATE_1X1;
#ifdef VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME
    /* Entry points come from the loader at runtime: import libraries / loaders older
     * than the headers lack the symbols, and the feature then simply stays off. */
    typedef VkResult (VKAPI_PTR *vio_vk_fsr_rates_fn)(VkPhysicalDevice, uint32_t *, VkPhysicalDeviceFragmentShadingRateKHR *);
    vio_vk_fsr_rates_fn get_rates = (vio_vk_fsr_rates_fn)vkGetInstanceProcAddr(vio_vk.instance, "vkGetPhysicalDeviceFragmentShadingRatesKHR");
    vio_vk.vrs_cmd_set = NULL;
    VkPhysicalDeviceFragmentShadingRateFeaturesKHR vrs_enable = {0};
    vrs_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
    if (has_vrs && has_rp2 && vio_vk.instance_api_11 && get_rates) {
        VkPhysicalDeviceProperties dprops;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &dprops);
        if (dprops.apiVersion >= VK_API_VERSION_1_1) {
            VkPhysicalDeviceFragmentShadingRateFeaturesKHR vrs_avail = {0};
            vrs_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
            VkPhysicalDeviceFeatures2 f2 = {0};
            f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            f2.pNext = &vrs_avail;
            vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
            if (vrs_avail.pipelineFragmentShadingRate) {
                uint32_t n = 0;
                get_rates(vio_vk.physical_device, &n, NULL);
                VkPhysicalDeviceFragmentShadingRateKHR *rates = n ? (VkPhysicalDeviceFragmentShadingRateKHR *)calloc(n, sizeof(*rates)) : NULL;
                if (rates) {
                    for (uint32_t i = 0; i < n; i++) rates[i].sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_KHR;
                    get_rates(vio_vk.physical_device, &n, rates);
                    for (uint32_t i = 0; i < n; i++) {
                        if (!(rates[i].sampleCounts & VK_SAMPLE_COUNT_1_BIT)) continue;
                        uint32_t fw = rates[i].fragmentSize.width, fh = rates[i].fragmentSize.height;
                        if (fw == 1 && fh == 2) vio_vk.vrs_rates |= 1 << VIO_SHADING_RATE_1X2;
                        if (fw == 2 && fh == 1) vio_vk.vrs_rates |= 1 << VIO_SHADING_RATE_2X1;
                        if (fw == 2 && fh == 2) vio_vk.vrs_rates |= 1 << VIO_SHADING_RATE_2X2;
                        if (fw == 4 && fh == 4) vio_vk.vrs_rates |= 1 << VIO_SHADING_RATE_4X4;
                    }
                    free(rates);
                }
                if (vio_vk.vrs_rates & (1 << VIO_SHADING_RATE_2X2)) {
                    vio_vk.vrs_supported = 1;
                    vrs_enable.pipelineFragmentShadingRate = VK_TRUE;
                    /* A18: a shading-rate image, combined with the set rate by MAX
                     * (non-trivial combiner ops), with a square tile the device allows. */
                    vio_vk.vrs_attachment = 0;
                    vio_vk.vrs_tile = 0;
                    if (vrs_avail.attachmentFragmentShadingRate) {
                        VkPhysicalDeviceFragmentShadingRatePropertiesKHR ap = {0};
                        ap.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR;
                        VkPhysicalDeviceProperties2 ap2 = {0};
                        ap2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                        ap2.pNext = &ap;
                        vkGetPhysicalDeviceProperties2(vio_vk.physical_device, &ap2);
                        uint32_t lo = ap.minFragmentShadingRateAttachmentTexelSize.width > ap.minFragmentShadingRateAttachmentTexelSize.height
                                    ? ap.minFragmentShadingRateAttachmentTexelSize.width : ap.minFragmentShadingRateAttachmentTexelSize.height;
                        uint32_t hi = ap.maxFragmentShadingRateAttachmentTexelSize.width < ap.maxFragmentShadingRateAttachmentTexelSize.height
                                    ? ap.maxFragmentShadingRateAttachmentTexelSize.width : ap.maxFragmentShadingRateAttachmentTexelSize.height;
                        if (ap.fragmentShadingRateNonTrivialCombinerOps && lo >= 1 && lo <= hi) {
                            vrs_enable.attachmentFragmentShadingRate = VK_TRUE;
                            vio_vk.vrs_attachment = 1;
                            vio_vk.vrs_tile = lo;
                        }
                    }
                    /* gl_PrimitiveShadingRateEXT from the vertex stage (VIO_FEATURE_SHADING_RATE_PRIMITIVE). */
                    if (vrs_avail.primitiveFragmentShadingRate) {
                        vrs_enable.primitiveFragmentShadingRate = VK_TRUE;
                        vio_vk.vrs_primitive = 1;
                        /* Without this limit a pipeline whose vertex stage writes the
                         * rate may only have one viewport (vk3d pipelines carry
                         * max_viewports otherwise). */
                        VkPhysicalDeviceFragmentShadingRatePropertiesKHR vrs_props = {0};
                        vrs_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_PROPERTIES_KHR;
                        VkPhysicalDeviceProperties2 p2 = {0};
                        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                        p2.pNext = &vrs_props;
                        vkGetPhysicalDeviceProperties2(vio_vk.physical_device, &p2);
                        vio_vk.vrs_primitive_multi_viewport = vrs_props.primitiveFragmentShadingRateWithMultipleViewports ? 1 : 0;
                    }
                    VIO_VK_ADD_DEVICE_EXT(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
                    VIO_VK_ADD_DEVICE_EXT(VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME);
                }
            }
        }
    }
#else
    (void)has_rp2; (void)has_vrs;
#endif

    /* Subgroup operations (GL_KHR_shader_subgroup_*): core 1.1 properties. Shaders
     * that use them are compiled for SPIR-V 1.3, which a 1.1 device accepts. */
    vio_vk.subgroup_supported = 0;
    if (vio_vk.instance_api_11) {
        VkPhysicalDeviceProperties dprops;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &dprops);
        if (dprops.apiVersion >= VK_API_VERSION_1_1) {
            VkPhysicalDeviceSubgroupProperties sg = {0};
            sg.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES;
            VkPhysicalDeviceProperties2 p2 = {0};
            p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            p2.pNext = &sg;
            vkGetPhysicalDeviceProperties2(vio_vk.physical_device, &p2);
            const VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
            const VkSubgroupFeatureFlags ops = VK_SUBGROUP_FEATURE_BASIC_BIT | VK_SUBGROUP_FEATURE_VOTE_BIT
                | VK_SUBGROUP_FEATURE_BALLOT_BIT | VK_SUBGROUP_FEATURE_ARITHMETIC_BIT | VK_SUBGROUP_FEATURE_SHUFFLE_BIT;
            vio_vk.subgroup_supported = (sg.supportedStages & stages) == stages
                                     && (sg.supportedOperations & ops) == ops && sg.subgroupSize > 1;
            vio_vk.subgroup_quad_supported = (sg.supportedStages & VK_SHADER_STAGE_FRAGMENT_BIT)
                                          && (sg.supportedOperations & VK_SUBGROUP_FEATURE_QUAD_BIT);
        }
    }

    /* gl_BaryCoordEXT (VK_KHR_fragment_shader_barycentric). */
    vio_vk.barycentrics_supported = 0;
#ifdef VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME
    VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR bary_enable = {0};
    bary_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR;
    if (has_bary && vio_vk.instance_api_11) {
        VkPhysicalDeviceProperties dprops;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &dprops);
        if (dprops.apiVersion >= VK_API_VERSION_1_1) {
            VkPhysicalDeviceFragmentShaderBarycentricFeaturesKHR bary_avail = {0};
            bary_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADER_BARYCENTRIC_FEATURES_KHR;
            VkPhysicalDeviceFeatures2 f2 = {0};
            f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            f2.pNext = &bary_avail;
            vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
            if (bary_avail.fragmentShaderBarycentric) {
                bary_enable.fragmentShaderBarycentric = VK_TRUE;
                VIO_VK_ADD_DEVICE_EXT(VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME);
                vio_vk.barycentrics_supported = 1;
            }
        }
    }
#else
    (void)has_bary;
#endif

    /* Enable only what we use: anisotropic filtering when the device has it
     * (vio_texture(['anisotropy' => N]) — GAP-PLAN 2.6). */
    VkPhysicalDeviceFeatures features = {0};
    {
        VkPhysicalDeviceFeatures avail = {0};
        VkPhysicalDeviceProperties props = {0};
        vkGetPhysicalDeviceFeatures(vio_vk.physical_device, &avail);
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &props);
        {
            /* Texture units (SAMPLER-LIMITS-PLAN): what one stage and one set
             * may hold of combined image samplers, minus the set-0 bindings that
             * are not samplers (the per-stage resource budget counts all). */
            const VkPhysicalDeviceLimits *lm = &props.limits;
            uint64_t img = lm->maxPerStageDescriptorSampledImages < lm->maxDescriptorSetSampledImages
                         ? lm->maxPerStageDescriptorSampledImages : lm->maxDescriptorSetSampledImages;
            uint64_t smp = lm->maxPerStageDescriptorSamplers < lm->maxDescriptorSetSamplers
                         ? lm->maxPerStageDescriptorSamplers : lm->maxDescriptorSetSamplers;
            uint64_t res = lm->maxPerStageResources > VK3D_B_SAMPLER0 + 8 ? lm->maxPerStageResources - (VK3D_B_SAMPLER0 + 8) : 16;
            if (img > INT_MAX) img = INT_MAX;
            if (smp > INT_MAX) smp = INT_MAX;
            vio_vk.tex_limit = (int)img;
            vio_vk.smp_limit = (int)smp;
            uint64_t u = img < smp ? img : smp;
            if (u > res) u = res;
            vio_vk.tex_units = u > INT_MAX ? INT_MAX : (int)(u < 1 ? 1 : u);
            vio_vk.ubo_limit = lm->maxUniformBufferRange > INT_MAX ? INT_MAX : (int)lm->maxUniformBufferRange;
        }
        if (avail.samplerAnisotropy) {
            features.samplerAnisotropy = VK_TRUE;
            vio_vk.anisotropy_supported = 1;
            vio_vk.max_anisotropy = props.limits.maxSamplerAnisotropy;
        }
        /* 3D pipeline (GAP-PHASE5 Block 10): per-attachment blend states and
         * multi-draw indirect when available (both have fallbacks). */
        if (avail.independentBlend)  { features.independentBlend = VK_TRUE;  vio_vk.independent_blend = 1; }
        vio_vk.fragment_stores = 0;
        if (avail.fragmentStoresAndAtomics) { features.fragmentStoresAndAtomics = VK_TRUE; vio_vk.fragment_stores = 1; }   /* A15 */
        if (avail.multiDrawIndirect) { features.multiDrawIndirect = VK_TRUE; vio_vk.multi_draw_indirect = 1; }
        /* Optional shader stages (vio_shader 'geometry' / 'tess_control' +
         * 'tess_eval'); PointSize in those stages when the device allows it. */
        vio_vk.geometry_supported = vio_vk.tessellation_supported = 0;
        if (avail.geometryShader)     { features.geometryShader = VK_TRUE;     vio_vk.geometry_supported = 1; }
        if (avail.tessellationShader) { features.tessellationShader = VK_TRUE; vio_vk.tessellation_supported = 1; }
        vio_vk.tess_geometry_point_size = 0;
        if (avail.shaderTessellationAndGeometryPointSize) {
            features.shaderTessellationAndGeometryPointSize = VK_TRUE;
            vio_vk.tess_geometry_point_size = 1;
        }
        /* vio_viewports: several viewports, gl_ViewportIndex picks one. */
        vio_vk.max_viewports = 1;
        if (avail.multiViewport) {
            features.multiViewport = VK_TRUE;
            vio_vk.max_viewports = props.limits.maxViewports < 16 ? props.limits.maxViewports : 16;
            if (vio_vk.max_viewports < 1) vio_vk.max_viewports = 1;
        }
        vio_vk.bc_supported = 0;
        if (avail.textureCompressionBC) { features.textureCompressionBC = VK_TRUE; vio_vk.bc_supported = 1; }   /* Block 10c */
        vio_vk.astc_supported = 0;
        if (avail.textureCompressionASTC_LDR) { features.textureCompressionASTC_LDR = VK_TRUE; vio_vk.astc_supported = 1; }   /* A20 */
    }

    /* 64-bit buffer atomics (GL_EXT_shader_atomic_int64): shaderInt64 plus
     * VK_KHR_shader_atomic_int64's shaderBufferInt64Atomics (core in 1.2; vio
     * runs a 1.1 instance, so through the extension). */
    vio_vk.atomic64_supported = 0;
    VkPhysicalDeviceShaderAtomicInt64FeaturesKHR a64_enable = {0};
    a64_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES_KHR;
    if (has_a64 && vio_vk.instance_api_11) {
        VkPhysicalDeviceFeatures base = {0};
        vkGetPhysicalDeviceFeatures(vio_vk.physical_device, &base);
        VkPhysicalDeviceShaderAtomicInt64FeaturesKHR a64_avail = {0};
        a64_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_ATOMIC_INT64_FEATURES_KHR;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &a64_avail;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        if (base.shaderInt64 && a64_avail.shaderBufferInt64Atomics) {
            features.shaderInt64 = VK_TRUE;
            a64_enable.shaderBufferInt64Atomics = VK_TRUE;
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_shader_atomic_int64");
            vio_vk.atomic64_supported = 1;
        }
    }

    /* VIO_FEATURE_SHADER_FLOAT16 / BASE_VERTEX / COMPUTE_DERIVATIVES: feature
     * structs of 1.1 core and of extensions, queried in one Features2 call. */
    vio_vk.float16_supported = vio_vk.draw_parameters_supported = vio_vk.compute_derivatives_supported = 0;
    VkPhysicalDeviceShaderFloat16Int8FeaturesKHR f16_enable = {0};
    f16_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR;
    VkPhysicalDeviceMultiviewFeatures mv_enable = {0};
    mv_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES;
    vio_vk.multiview_supported = 0;
    VkPhysicalDeviceShaderDrawParametersFeatures dp_enable = {0};
    dp_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
    VkPhysicalDeviceComputeShaderDerivativesFeaturesNV cd_enable = {0};
    cd_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_NV;
    VkPhysicalDeviceDescriptorIndexingFeaturesEXT di_enable = {0};
    di_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES_EXT;
    vio_vk.bindless_supported = 0;
    if (vio_vk.instance_api_11) {
        VkPhysicalDeviceProperties dprops;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &dprops);
        if (dprops.apiVersion >= VK_API_VERSION_1_1) {
            VkPhysicalDeviceShaderFloat16Int8FeaturesKHR f16_avail = {0};
            f16_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES_KHR;
            VkPhysicalDeviceMultiviewFeatures mv_avail = {0};
            mv_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MULTIVIEW_FEATURES;
            VkPhysicalDeviceShaderDrawParametersFeatures dp_avail = {0};
            dp_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_DRAW_PARAMETERS_FEATURES;
            VkPhysicalDeviceComputeShaderDerivativesFeaturesNV cd_avail = {0};
            cd_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COMPUTE_SHADER_DERIVATIVES_FEATURES_NV;
            dp_avail.pNext = has_f16 ? (void *)&f16_avail : NULL;
            f16_avail.pNext = (has_cd_nv || has_cd_khr) ? (void *)&cd_avail : NULL;
            if (!has_f16) dp_avail.pNext = (has_cd_nv || has_cd_khr) ? (void *)&cd_avail : NULL;
            VkPhysicalDeviceDescriptorIndexingFeaturesEXT di_avail = {0};
            di_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES_EXT;
            VkPhysicalDeviceFeatures2 f2 = {0};
            f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            mv_avail.pNext = &dp_avail;
            di_avail.pNext = &mv_avail;
            f2.pNext = (has_di && has_m3) ? (void *)&di_avail : (void *)&mv_avail;
            vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
            /* Bindless table (BINDLESS-PLAN.md): a runtime-sized, non-uniformly
             * indexed, partially bound sampled-image array updated after bind. */
            if (has_di && has_m3 && di_avail.runtimeDescriptorArray && di_avail.shaderSampledImageArrayNonUniformIndexing
                && di_avail.descriptorBindingPartiallyBound && di_avail.descriptorBindingSampledImageUpdateAfterBind) {
                di_enable.runtimeDescriptorArray                       = VK_TRUE;
                di_enable.shaderSampledImageArrayNonUniformIndexing    = VK_TRUE;
                di_enable.descriptorBindingPartiallyBound              = VK_TRUE;
                di_enable.descriptorBindingSampledImageUpdateAfterBind = VK_TRUE;
                VIO_VK_ADD_DEVICE_EXT("VK_KHR_maintenance3");
                VIO_VK_ADD_DEVICE_EXT("VK_EXT_descriptor_indexing");
                vio_vk.bindless_supported = 1;
            }
            if (mv_avail.multiview) {
                mv_enable.multiview = VK_TRUE;
                vio_vk.multiview_supported = 1;
                /* gl_ViewIndex in geometry / tessellation stages (OPEN-ITEMS-PLAN A27). */
                if (mv_avail.multiviewGeometryShader && vio_vk.geometry_supported) {
                    mv_enable.multiviewGeometryShader = VK_TRUE;
                    vio_vk.multiview_geometry = 1;
                }
                if (mv_avail.multiviewTessellationShader && vio_vk.tessellation_supported) {
                    mv_enable.multiviewTessellationShader = VK_TRUE;
                    vio_vk.multiview_tessellation = 1;
                }
            }
            if (has_f16 && f16_avail.shaderFloat16) {
                f16_enable.shaderFloat16 = VK_TRUE;
                VIO_VK_ADD_DEVICE_EXT("VK_KHR_shader_float16_int8");
                vio_vk.float16_supported = 1;
            }
            /* gl_BaseInstance only means something for indirect draws when
             * firstInstance may be non-zero there. */
            if (dp_avail.shaderDrawParameters && f2.features.drawIndirectFirstInstance) {
                dp_enable.shaderDrawParameters = VK_TRUE;
                features.drawIndirectFirstInstance = VK_TRUE;
                vio_vk.draw_parameters_supported = 1;
            }
            if ((has_cd_nv || has_cd_khr) && cd_avail.computeDerivativeGroupQuads) {
                cd_enable.computeDerivativeGroupQuads = VK_TRUE;
                cd_enable.computeDerivativeGroupLinear = cd_avail.computeDerivativeGroupLinear;
                VIO_VK_ADD_DEVICE_EXT(has_cd_nv ? "VK_NV_compute_shader_derivatives" : "VK_KHR_compute_shader_derivatives");
                vio_vk.compute_derivatives_supported = 1;
            }
        }
    }

    /* VIO_FEATURE_MESH_SHADER: VK_EXT_mesh_shader with mesh AND task stages.
     * GL_EXT_mesh_shader compiles to SPIR-V 1.4, which a 1.1 instance only
     * accepts through VK_KHR_spirv_1_4 (+ its dependency float_controls). */
    vio_vk.mesh_supported = 0;
    vio_vk.mesh_cmd_draw = vio_vk.mesh_cmd_draw_indirect = NULL;
#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
    VkPhysicalDeviceMeshShaderFeaturesEXT mesh_enable = {0};
    mesh_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
    if (has_mesh && has_spv14 && has_fc && vio_vk.instance_api_11 && device_ext_count + 3 <= (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) {
        VkPhysicalDeviceMeshShaderFeaturesEXT mesh_avail = {0};
        mesh_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MESH_SHADER_FEATURES_EXT;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &mesh_avail;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        if (mesh_avail.meshShader && mesh_avail.taskShader) {
            mesh_enable.meshShader = VK_TRUE;
            mesh_enable.taskShader = VK_TRUE;
            VIO_VK_ADD_DEVICE_EXT("VK_EXT_mesh_shader");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_spirv_1_4");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_shader_float_controls");
            vio_vk.mesh_supported = 1;
        }
    }
#else
    (void)has_mesh; (void)has_spv14; (void)has_fc;
#endif
    /* Inline ray tracing (GL_EXT_ray_query): VK_KHR_acceleration_structure needs
     * deferred host operations, buffer device addresses and descriptor indexing;
     * VK_KHR_ray_query needs SPIR-V 1.4 (+ float controls). The instance runs 1.1,
     * so all of them are enabled as extensions even where a 1.2 device has them
     * in core. */
    vio_vk.ray_query_supported = 0;
    VkPhysicalDeviceAccelerationStructureFeaturesKHR as_enable = {0};
    as_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
    VkPhysicalDeviceRayQueryFeaturesKHR rq_enable = {0};
    rq_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR bda_enable = {0};
    bda_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;
    /* lavapipe on aarch64 (Mesa 25.2) crashes in its JIT-compiled BVH build
     * (a store through an out-of-range address on the first
     * vkCmdBuildAccelerationStructuresKHR); the same build runs on x86_64.
     * Report no ray query there instead of taking the process down;
     * VIO_VK_FORCE_RAY_QUERY=1 re-enables it to check a newer Mesa. */
    int rq_driver_ok = 1;
#if defined(__aarch64__)
    {
        VkPhysicalDeviceProperties pp;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &pp);
        const char *force = getenv("VIO_VK_FORCE_RAY_QUERY");
        if (strncmp(pp.deviceName, "llvmpipe", 8) == 0 && !(force && force[0] == '1')) rq_driver_ok = 0;
    }
#endif
    /* The ray tracing pipeline (VIO_FEATURE_RAYTRACING) builds on the same set. */
    vio_vk.rt_pipeline_supported = 0;
    VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtp_enable = {0};
    rtp_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
    if (rq_driver_ok && has_as && has_rq && has_dho && has_bda && has_di && has_spv14 && has_sfc && vio_vk.instance_api_11) {
        VkPhysicalDeviceAccelerationStructureFeaturesKHR as_avail = {0};
        as_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR;
        VkPhysicalDeviceRayQueryFeaturesKHR rq_avail = {0};
        rq_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR;
        VkPhysicalDeviceBufferDeviceAddressFeaturesKHR bda_avail = {0};
        bda_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;
        VkPhysicalDeviceRayTracingPipelineFeaturesKHR rtp_avail = {0};
        rtp_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_FEATURES_KHR;
        as_avail.pNext = &rq_avail;
        rq_avail.pNext = &bda_avail;
        if (has_rtp) bda_avail.pNext = &rtp_avail;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &as_avail;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        if (as_avail.accelerationStructure && rq_avail.rayQuery && bda_avail.bufferDeviceAddress
            && device_ext_count + 8 <= (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) {
            as_enable.accelerationStructure = VK_TRUE;
            rq_enable.rayQuery = VK_TRUE;
            bda_enable.bufferDeviceAddress = VK_TRUE;
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_acceleration_structure");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_ray_query");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_deferred_host_operations");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_buffer_device_address");
            VIO_VK_ADD_DEVICE_EXT("VK_EXT_descriptor_indexing");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_spirv_1_4");
            VIO_VK_ADD_DEVICE_EXT("VK_KHR_shader_float_controls");
            vio_vk.ray_query_supported = 1;
            if (has_rtp && rtp_avail.rayTracingPipeline) {
                rtp_enable.rayTracingPipeline = VK_TRUE;
                VIO_VK_ADD_DEVICE_EXT("VK_KHR_ray_tracing_pipeline");
                vio_vk.rt_pipeline_supported = 1;
            }
        }
    }

    /* VIO_FEATURE_COOPERATIVE_MATRIX: VK_KHR_cooperative_matrix. GL_KHR_cooperative_matrix
     * kernels run on the Vulkan memory model (GL_KHR_memory_scope_semantics), and
     * float16 tiles load from 16-bit storage buffers. Only subgroup-scope shapes
     * of float16 / float32 components are offered - the integer and bfloat16
     * shapes would need 8-bit storage / int8 / bfloat16 features as well. */
    vio_vk.coopmat_shape_count = 0;
    int coopmat_f16 = 0;
#ifdef VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME
    VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm_enable = {0};
    cm_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR;
    VkPhysicalDeviceVulkanMemoryModelFeaturesKHR vmm_enable = {0};
    vmm_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES_KHR;
    VkPhysicalDevice16BitStorageFeatures s16_enable = {0};
    s16_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
    VkPhysicalDeviceSubgroupSizeControlFeaturesEXT ssc_enable = {0};
    ssc_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT;
    vio_vk.full_subgroups = 0;
    vio_vk.max_subgroup_size = 0;
    if (has_cm && has_vmm && vio_vk.instance_api_11
        && device_ext_count + 3 <= (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) {
        VkPhysicalDeviceProperties dprops;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &dprops);
        PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR get_props = (PFN_vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR)
            vkGetInstanceProcAddr(vio_vk.instance, "vkGetPhysicalDeviceCooperativeMatrixPropertiesKHR");
        VkPhysicalDeviceCooperativeMatrixFeaturesKHR cm_avail = {0};
        cm_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_COOPERATIVE_MATRIX_FEATURES_KHR;
        VkPhysicalDeviceVulkanMemoryModelFeaturesKHR vmm_avail = {0};
        vmm_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_MEMORY_MODEL_FEATURES_KHR;
        VkPhysicalDevice16BitStorageFeatures s16_avail = {0};
        s16_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
        VkPhysicalDeviceSubgroupSizeControlFeaturesEXT ssc_avail = {0};
        ssc_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT;
        cm_avail.pNext = &vmm_avail;
        vmm_avail.pNext = &s16_avail;
        if (has_ssc) s16_avail.pNext = &ssc_avail;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &cm_avail;
        if (dprops.apiVersion >= VK_API_VERSION_1_1 && get_props) {
            vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        }
        /* Cooperative-matrix kernels need REQUIRE_FULL_SUBGROUPS (SPIR-V < 1.6). */
        if (ssc_avail.computeFullSubgroups) {
            VkPhysicalDeviceSubgroupSizeControlPropertiesEXT ssc_props = {0};
            ssc_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES_EXT;
            VkPhysicalDeviceProperties2 p2 = {0};
            p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
            p2.pNext = &ssc_props;
            vkGetPhysicalDeviceProperties2(vio_vk.physical_device, &p2);
            vio_vk.max_subgroup_size = ssc_props.maxSubgroupSize;
        }
        if (cm_avail.cooperativeMatrix && vmm_avail.vulkanMemoryModel) {
            coopmat_f16 = vio_vk.float16_supported && s16_avail.storageBuffer16BitAccess;
            uint32_t count = 0;
            get_props(vio_vk.physical_device, &count, NULL);
            VkCooperativeMatrixPropertiesKHR *props = count ? calloc(count, sizeof(*props)) : NULL;
            if (props) {
                for (uint32_t i = 0; i < count; i++) props[i].sType = VK_STRUCTURE_TYPE_COOPERATIVE_MATRIX_PROPERTIES_KHR;
                get_props(vio_vk.physical_device, &count, props);
                for (uint32_t i = 0; i < count && vio_vk.coopmat_shape_count < VIO_COOPMAT_MAX_SHAPES; i++) {
                    const VkCooperativeMatrixPropertiesKHR *p = &props[i];
                    VkComponentTypeKHR t[4] = { p->AType, p->BType, p->CType, p->ResultType };
                    int ok = p->scope == VK_SCOPE_SUBGROUP_KHR;
                    for (int j = 0; j < 4 && ok; j++) {
                        ok = t[j] == VK_COMPONENT_TYPE_FLOAT32_KHR || (t[j] == VK_COMPONENT_TYPE_FLOAT16_KHR && coopmat_f16);
                    }
                    if (!ok) continue;
                    vio_coopmat_shape *s = &vio_vk.coopmat_shapes[vio_vk.coopmat_shape_count++];
                    s->m = (int)p->MSize; s->n = (int)p->NSize; s->k = (int)p->KSize;
                    s->a = t[0] == VK_COMPONENT_TYPE_FLOAT16_KHR ? VIO_COOPMAT_FLOAT16 : VIO_COOPMAT_FLOAT32;
                    s->b = t[1] == VK_COMPONENT_TYPE_FLOAT16_KHR ? VIO_COOPMAT_FLOAT16 : VIO_COOPMAT_FLOAT32;
                    s->c = t[2] == VK_COMPONENT_TYPE_FLOAT16_KHR ? VIO_COOPMAT_FLOAT16 : VIO_COOPMAT_FLOAT32;
                    s->result = t[3] == VK_COMPONENT_TYPE_FLOAT16_KHR ? VIO_COOPMAT_FLOAT16 : VIO_COOPMAT_FLOAT32;
                }
                free(props);
            }
            if (vio_vk.coopmat_shape_count > 0) {
                cm_enable.cooperativeMatrix = VK_TRUE;
                vmm_enable.vulkanMemoryModel = VK_TRUE;
                /* With the memory model on, every Device-scope atomic or barrier
                 * (the default scope of GLSL atomics, test 154) needs this too. */
                vmm_enable.vulkanMemoryModelDeviceScope = vmm_avail.vulkanMemoryModelDeviceScope;
                if (coopmat_f16) s16_enable.storageBuffer16BitAccess = VK_TRUE;
                VIO_VK_ADD_DEVICE_EXT("VK_KHR_cooperative_matrix");
                VIO_VK_ADD_DEVICE_EXT("VK_KHR_vulkan_memory_model");
                if (vio_vk.max_subgroup_size) {
                    ssc_enable.computeFullSubgroups = VK_TRUE;
                    vio_vk.full_subgroups = 1;
                    VIO_VK_ADD_DEVICE_EXT("VK_EXT_subgroup_size_control");
                }
            }
        }
    }
#else
    (void)has_cm; (void)has_vmm;
#endif

    /* VIO_FEATURE_SHADER_EXECUTION_REORDER: VK_EXT_ray_tracing_invocation_reorder on top of
     * the ray tracing pipeline (GL_EXT_shader_invocation_reorder: hitObjectEXT, reorderThreadEXT). */
    vio_vk.ser_supported = 0;
#ifdef VK_EXT_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME
    VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT ser_enable = {0};
    ser_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT;
    if (has_ser && vio_vk.rt_pipeline_supported && device_ext_count < (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) {
        VkPhysicalDeviceRayTracingInvocationReorderFeaturesEXT ser_avail = {0};
        ser_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_INVOCATION_REORDER_FEATURES_EXT;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &ser_avail;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        if (ser_avail.rayTracingInvocationReorder) {
            ser_enable.rayTracingInvocationReorder = VK_TRUE;
            vio_vk.ser_supported = 1;
            VIO_VK_ADD_DEVICE_EXT("VK_EXT_ray_tracing_invocation_reorder");
        }
    }
#else
    (void)has_ser;
#endif

    /* VIO_FEATURE_OPACITY_MICROMAP: VK_EXT_opacity_micromap on top of the ray tracing pipeline. */
    vio_vk.omm_supported = 0;
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
    VkPhysicalDeviceOpacityMicromapFeaturesEXT omm_enable = {0};
    omm_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT;
    if (has_omm && vio_vk.rt_pipeline_supported && device_ext_count < (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) {
        VkPhysicalDeviceOpacityMicromapFeaturesEXT omm_avail = {0};
        omm_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_OPACITY_MICROMAP_FEATURES_EXT;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &omm_avail;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        if (omm_avail.micromap) {
            omm_enable.micromap = VK_TRUE;
            vio_vk.omm_supported = 1;
            VIO_VK_ADD_DEVICE_EXT("VK_EXT_opacity_micromap");
        }
    }
#else
    (void)has_omm;
#endif

    /* VIO_FEATURE_LONG_VECTOR: VK_EXT_shader_long_vector (GL_EXT_long_vector kernels). */
    vio_vk.long_vector_supported = 0;
#ifdef VK_EXT_SHADER_LONG_VECTOR_EXTENSION_NAME
    VkPhysicalDeviceShaderLongVectorFeaturesEXT lv_enable = {0};
    lv_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_LONG_VECTOR_FEATURES_EXT;
    if (has_lv && vio_vk.instance_api_11 && device_ext_count < (uint32_t)(sizeof(device_extensions) / sizeof(device_extensions[0]))) {
        VkPhysicalDeviceShaderLongVectorFeaturesEXT lv_avail = {0};
        lv_avail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_LONG_VECTOR_FEATURES_EXT;
        VkPhysicalDeviceFeatures2 f2 = {0};
        f2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        f2.pNext = &lv_avail;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &f2);
        if (lv_avail.longVector) {
            lv_enable.longVector = VK_TRUE;
            vio_vk.long_vector_supported = 1;
            VIO_VK_ADD_DEVICE_EXT("VK_EXT_shader_long_vector");
        }
    }
#else
    (void)has_lv;
#endif

    /* Native upscalers (TEMPORAL-S3): the FidelityFX Vulkan runtime picks wave64
     * (subgroup size control), FP16 / int16 shader variants and calls the
     * KHR / AMD entry points of extensions it finds in the device's OFFER - not
     * in what was enabled (a NULL vkGetBufferMemoryRequirements2KHR crashed its
     * context creation). With its library present, enable what it may use. */
    vio_vk.upscale_features = 0;
    unsigned ups_need = vio_upscale_vk_device_needs((void *)vio_vk.physical_device);
    VkPhysicalDeviceSubgroupSizeControlFeaturesEXT ups_ssc = {0};
    ups_ssc.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT;
    VkPhysicalDevice16BitStorageFeatures ups_s16 = {0};
    ups_s16.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
    VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures ups_sep = {0};
    ups_sep.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES;
    int ups_ssc_chain = 0, ups_s16_chain = 0, ups_sep_chain = 0;
    if (ups_need && vio_vk.instance_api_11) {
        VkPhysicalDeviceProperties uprops;
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &uprops);
        VkPhysicalDeviceSubgroupSizeControlFeaturesEXT ssc_a = {0};
        ssc_a.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES_EXT;
        VkPhysicalDevice16BitStorageFeatures s16_a = {0};
        s16_a.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_16BIT_STORAGE_FEATURES;
        VkPhysicalDeviceSeparateDepthStencilLayoutsFeatures sep_a = {0};
        sep_a.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SEPARATE_DEPTH_STENCIL_LAYOUTS_FEATURES;
        int sep_core = uprops.apiVersion >= VK_API_VERSION_1_2;
        void *chain = &s16_a;
        if (has_ssc) { ssc_a.pNext = chain; chain = &ssc_a; }
        if (sep_core || has_sep_ds) { sep_a.pNext = chain; chain = &sep_a; }
        VkPhysicalDeviceFeatures2 uf2 = {0};
        uf2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        uf2.pNext = chain;
        vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &uf2);
        if ((ups_need & VIO_UPSCALE_VK_SUBGROUP_SIZE_CONTROL) && has_ssc && ssc_a.subgroupSizeControl) {
#ifdef VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME
            if (vio_vk.coopmat_shape_count > 0 && vio_vk.full_subgroups) ssc_enable.subgroupSizeControl = VK_TRUE;   /* chained there */
            else
#endif
            {
                ups_ssc.subgroupSizeControl = VK_TRUE;
                ups_ssc.computeFullSubgroups = ssc_a.computeFullSubgroups;
                ups_ssc_chain = 1;
            }
            VIO_VK_ADD_DEVICE_EXT("VK_EXT_subgroup_size_control");
            vio_vk.upscale_features |= VIO_UPSCALE_VK_SUBGROUP_SIZE_CONTROL;
        }
        if ((ups_need & VIO_UPSCALE_VK_FLOAT16) && vio_vk.float16_supported) vio_vk.upscale_features |= VIO_UPSCALE_VK_FLOAT16;
        if ((ups_need & VIO_UPSCALE_VK_INT16) && uf2.features.shaderInt16) {
            features.shaderInt16 = VK_TRUE;
            vio_vk.upscale_features |= VIO_UPSCALE_VK_INT16;
        }
        if ((ups_need & VIO_UPSCALE_VK_STORAGE16) && (s16_a.storageBuffer16BitAccess || s16_a.uniformAndStorageBuffer16BitAccess)) {
#ifdef VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME
            if (vio_vk.coopmat_shape_count > 0 && coopmat_f16) {   /* chained there */
                s16_enable.storageBuffer16BitAccess = s16_a.storageBuffer16BitAccess;
                s16_enable.uniformAndStorageBuffer16BitAccess = s16_a.uniformAndStorageBuffer16BitAccess;
            } else
#endif
            {
                ups_s16.storageBuffer16BitAccess = s16_a.storageBuffer16BitAccess;
                ups_s16.uniformAndStorageBuffer16BitAccess = s16_a.uniformAndStorageBuffer16BitAccess;
                ups_s16_chain = 1;
            }
            vio_vk.upscale_features |= VIO_UPSCALE_VK_STORAGE16;
        }
        if ((ups_need & VIO_UPSCALE_VK_SEPARATE_DEPTH_STENCIL) && sep_a.separateDepthStencilLayouts && sep_core) {
            ups_sep.separateDepthStencilLayouts = VK_TRUE;
            ups_sep_chain = 1;
            vio_vk.upscale_features |= VIO_UPSCALE_VK_SEPARATE_DEPTH_STENCIL;
        }
        if (has_gmr2) VIO_VK_ADD_DEVICE_EXT("VK_KHR_get_memory_requirements2");
        if (has_gmr2 && has_dedicated) VIO_VK_ADD_DEVICE_EXT("VK_KHR_dedicated_allocation");
        if (has_amd_marker) VIO_VK_ADD_DEVICE_EXT("VK_AMD_buffer_marker");
    }

    /* Native upscalers by extension name (TEMPORAL-S4, DLSS through NGX:
     * VK_NVX_binary_import, VK_NVX_image_view_handle, VK_KHR_push_descriptor and
     * buffer device addresses), when their runtime is present and the device
     * offers them. VK_EXT_ and VK_KHR_buffer_device_address exclude each other:
     * the KHR one (core in 1.2) is used - already on with ray query, else enabled
     * here with its feature; the EXT one only where KHR is not offered. */
    vio_vk.upscale_extensions[0] = '\0';
    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR ups_bda = {0};
    ups_bda.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;
    int ups_bda_chain = 0;
    {
        const char *ups_dev[16];
        int ups_n = vio_upscale_vk_extensions((void *)vio_vk.physical_device, ups_dev, 16);
        if (ups_n > 0) {
            uint32_t on = 0;
            vkEnumerateDeviceExtensionProperties(vio_vk.physical_device, NULL, &on, NULL);
            VkExtensionProperties *offer = on ? (VkExtensionProperties *)malloc(on * sizeof(VkExtensionProperties)) : NULL;
            if (offer) vkEnumerateDeviceExtensionProperties(vio_vk.physical_device, NULL, &on, offer);
            size_t ul = 0;
            for (int u = 0; u < ups_n && offer; u++) {
                const char *name = ups_dev[u];
                int is_bda = strcmp(name, "VK_EXT_buffer_device_address") == 0 || strcmp(name, "VK_KHR_buffer_device_address") == 0;
                const char *use = name;
                if (is_bda) {
                    if (vio_vk.ray_query_supported) use = "VK_KHR_buffer_device_address";   /* enabled with its feature */
                    else if (has_bda) use = "VK_KHR_buffer_device_address";
                    else use = "VK_EXT_buffer_device_address";
                }
                int offered = 0;
                for (uint32_t i = 0; i < on; i++) if (strcmp(offer[i].extensionName, use) == 0) offered = 1;
                if (!offered) continue;
                if (is_bda && !vio_vk.ray_query_supported && !ups_bda_chain) {
                    VkPhysicalDeviceBufferDeviceAddressFeaturesKHR bda_a = {0};
                    bda_a.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_KHR;   /* EXT shares the layout */
                    VkPhysicalDeviceFeatures2 bf2 = {0};
                    bf2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
                    bf2.pNext = &bda_a;
                    vkGetPhysicalDeviceFeatures2(vio_vk.physical_device, &bf2);
                    if (!bda_a.bufferDeviceAddress) continue;
                    ups_bda.bufferDeviceAddress = VK_TRUE;
                    if (strcmp(use, "VK_EXT_buffer_device_address") == 0) {
                        ups_bda.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES_EXT;
                    }
                    ups_bda_chain = 1;
                }
                VIO_VK_ADD_DEVICE_EXT(use);
                int w = snprintf(vio_vk.upscale_extensions + ul, sizeof(vio_vk.upscale_extensions) - ul, "%s%s", ul ? "," : "", use);
                if (w > 0 && (size_t)w < sizeof(vio_vk.upscale_extensions) - ul) ul += (size_t)w;
            }
            free(offer);
        }
    }

    VkDeviceCreateInfo create_info = {0};
    create_info.sType                   = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create_info.queueCreateInfoCount    = unique_count;
    create_info.pQueueCreateInfos       = queue_infos;
    create_info.enabledExtensionCount   = device_ext_count;
    create_info.ppEnabledExtensionNames = device_extensions;
    create_info.pEnabledFeatures        = &features;
    /* Feature structs of the enabled extensions, chained through pNext. */
    void *feature_chain = NULL;
#ifdef VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME
    if (vio_vk.vrs_supported) { vrs_enable.pNext = feature_chain; feature_chain = &vrs_enable; }
#endif
#ifdef VK_KHR_FRAGMENT_SHADER_BARYCENTRIC_EXTENSION_NAME
    if (vio_vk.barycentrics_supported) { bary_enable.pNext = feature_chain; feature_chain = &bary_enable; }
#endif
    if (vio_vk.atomic64_supported) { a64_enable.pNext = feature_chain; feature_chain = &a64_enable; }
    if (vio_vk.float16_supported) { f16_enable.pNext = feature_chain; feature_chain = &f16_enable; }
    if (vio_vk.draw_parameters_supported) { dp_enable.pNext = feature_chain; feature_chain = &dp_enable; }
    if (vio_vk.compute_derivatives_supported) { cd_enable.pNext = feature_chain; feature_chain = &cd_enable; }
    if (vio_vk.multiview_supported) { mv_enable.pNext = feature_chain; feature_chain = &mv_enable; }
#ifdef VK_EXT_MESH_SHADER_EXTENSION_NAME
    if (vio_vk.mesh_supported) { mesh_enable.pNext = feature_chain; feature_chain = &mesh_enable; }
#endif
    if (vio_vk.ray_query_supported) {
        bda_enable.pNext = feature_chain;
        if (vio_vk.rt_pipeline_supported) { rtp_enable.pNext = feature_chain; bda_enable.pNext = &rtp_enable; }
        rq_enable.pNext = &bda_enable;
        as_enable.pNext = &rq_enable;
        feature_chain = &as_enable;
    }
    if (vio_vk.bindless_supported) { di_enable.pNext = feature_chain; feature_chain = &di_enable; }
#ifdef VK_KHR_COOPERATIVE_MATRIX_EXTENSION_NAME
    if (vio_vk.coopmat_shape_count > 0) {
        cm_enable.pNext = feature_chain;
        vmm_enable.pNext = &cm_enable;
        feature_chain = &vmm_enable;
        if (coopmat_f16) { s16_enable.pNext = feature_chain; feature_chain = &s16_enable; }
        if (vio_vk.full_subgroups) { ssc_enable.pNext = feature_chain; feature_chain = &ssc_enable; }
    }
#endif
    (void)coopmat_f16;
#ifdef VK_EXT_SHADER_LONG_VECTOR_EXTENSION_NAME
    if (vio_vk.long_vector_supported) { lv_enable.pNext = feature_chain; feature_chain = &lv_enable; }
#endif
#ifdef VK_EXT_RAY_TRACING_INVOCATION_REORDER_EXTENSION_NAME
    if (vio_vk.ser_supported) { ser_enable.pNext = feature_chain; feature_chain = &ser_enable; }
#endif
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
    if (vio_vk.omm_supported) { omm_enable.pNext = feature_chain; feature_chain = &omm_enable; }
#endif
    if (ups_ssc_chain) { ups_ssc.pNext = feature_chain; feature_chain = &ups_ssc; }
    if (ups_s16_chain) { ups_s16.pNext = feature_chain; feature_chain = &ups_s16; }
    if (ups_sep_chain) { ups_sep.pNext = feature_chain; feature_chain = &ups_sep; }
    if (ups_bda_chain) { ups_bda.pNext = feature_chain; feature_chain = &ups_bda; }
    /* VULKAN-MODERN-PLAN: the three required features (checked at selection). */
    VkPhysicalDeviceTimelineSemaphoreFeatures tl_enable = {0};
    tl_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES;
    tl_enable.timelineSemaphore = VK_TRUE;
    VkPhysicalDeviceSynchronization2Features s2_enable = {0};
    s2_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SYNCHRONIZATION_2_FEATURES;
    s2_enable.synchronization2 = VK_TRUE;
    VkPhysicalDeviceDynamicRenderingFeatures dr_enable = {0};
    dr_enable.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES;
    dr_enable.dynamicRendering = VK_TRUE;
    tl_enable.pNext = feature_chain;
    s2_enable.pNext = &tl_enable;
    dr_enable.pNext = &s2_enable;
    feature_chain = &dr_enable;
    if (!vio_vk.core13) {
        VIO_VK_ADD_DEVICE_EXT("VK_KHR_dynamic_rendering");
        VIO_VK_ADD_DEVICE_EXT("VK_KHR_synchronization2");
        create_info.enabledExtensionCount = device_ext_count;
    }
    create_info.pNext = feature_chain;

    VkResult result = vkCreateDevice(vio_vk.physical_device, &create_info, NULL, &vio_vk.device);
    if (result != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to create Vulkan logical device (VkResult %d)", result);
        return -1;
    }

    vkGetDeviceQueue(vio_vk.device, vio_vk.graphics_family, 0, &vio_vk.graphics_queue);
    {
        /* core names on a 1.3 device (1.2 for the timeline), KHR names otherwise */
        const char *names[6][2] = {
            { "vkCmdBeginRendering", "vkCmdBeginRenderingKHR" }, { "vkCmdEndRendering", "vkCmdEndRenderingKHR" },
            { "vkCmdPipelineBarrier2", "vkCmdPipelineBarrier2KHR" }, { "vkQueueSubmit2", "vkQueueSubmit2KHR" },
            { "vkWaitSemaphores", "vkWaitSemaphoresKHR" }, { "vkGetSemaphoreCounterValue", "vkGetSemaphoreCounterValueKHR" } };
        void **slots[6] = { &vio_vk.fn_begin_rendering, &vio_vk.fn_end_rendering, &vio_vk.fn_barrier2,
                            &vio_vk.fn_submit2, &vio_vk.fn_wait_semaphores, &vio_vk.fn_counter_value };
        for (int i = 0; i < 6; i++) {
            int core = i >= 4 || vio_vk.core13;
            *slots[i] = (void *)vkGetDeviceProcAddr(vio_vk.device, names[i][core ? 0 : 1]);
            if (!*slots[i]) *slots[i] = (void *)vkGetDeviceProcAddr(vio_vk.device, names[i][core ? 1 : 0]);
            if (!*slots[i]) {
                php_error_docref(NULL, E_WARNING, "Vulkan: %s is missing", names[i][0]);
                vkDestroyDevice(vio_vk.device, NULL);
                vio_vk.device = VK_NULL_HANDLE;
                return -1;
            }
        }
    }
    if (vio_vk.vrs_supported) {
        vio_vk.vrs_cmd_set = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCmdSetFragmentShadingRateKHR");
        if (!vio_vk.vrs_cmd_set) vio_vk.vrs_supported = 0;   /* pipelines are only built with the dynamic state when this is set */
    }
    if (vio_vk.mesh_supported) {
        vio_vk.mesh_cmd_draw = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCmdDrawMeshTasksEXT");
        vio_vk.mesh_cmd_draw_indirect = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCmdDrawMeshTasksIndirectEXT");
        if (!vio_vk.mesh_cmd_draw || !vio_vk.mesh_cmd_draw_indirect) vio_vk.mesh_supported = 0;
    }
    vkGetDeviceQueue(vio_vk.device, vio_vk.present_family, 0, &vio_vk.present_queue);
    if (vio_vk.ray_query_supported) {
        vio_vk.fn_get_as_build_sizes = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkGetAccelerationStructureBuildSizesKHR");
        vio_vk.fn_create_as          = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCreateAccelerationStructureKHR");
        vio_vk.fn_destroy_as         = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkDestroyAccelerationStructureKHR");
        vio_vk.fn_cmd_build_as       = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCmdBuildAccelerationStructuresKHR");
        vio_vk.fn_get_as_address     = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkGetAccelerationStructureDeviceAddressKHR");
        vio_vk.fn_get_buffer_address = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkGetBufferDeviceAddressKHR");
        if (!vio_vk.fn_get_as_build_sizes || !vio_vk.fn_create_as || !vio_vk.fn_destroy_as || !vio_vk.fn_cmd_build_as
            || !vio_vk.fn_get_as_address || !vio_vk.fn_get_buffer_address) vio_vk.ray_query_supported = 0;
    }
    if (!vio_vk.ray_query_supported) vio_vk.rt_pipeline_supported = 0;
    if (vio_vk.rt_pipeline_supported) {
        vio_vk.fn_create_rt_pipelines  = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCreateRayTracingPipelinesKHR");
        vio_vk.fn_get_rt_group_handles = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkGetRayTracingShaderGroupHandlesKHR");
        vio_vk.fn_cmd_trace_rays       = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCmdTraceRaysKHR");
        VkPhysicalDeviceRayTracingPipelinePropertiesKHR rtp_props = {0};
        rtp_props.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR;
        VkPhysicalDeviceProperties2 p2 = {0};
        p2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        p2.pNext = &rtp_props;
        vkGetPhysicalDeviceProperties2(vio_vk.physical_device, &p2);
        vio_vk.rt_handle_size      = rtp_props.shaderGroupHandleSize;
        vio_vk.rt_handle_alignment = rtp_props.shaderGroupHandleAlignment ? rtp_props.shaderGroupHandleAlignment : 1;
        vio_vk.rt_base_alignment   = rtp_props.shaderGroupBaseAlignment ? rtp_props.shaderGroupBaseAlignment : 64;
        vio_vk.rt_max_recursion    = rtp_props.maxRayRecursionDepth;
        if (!vio_vk.fn_create_rt_pipelines || !vio_vk.fn_get_rt_group_handles || !vio_vk.fn_cmd_trace_rays
            || vio_vk.rt_handle_size == 0 || vio_vk.rt_max_recursion == 0) vio_vk.rt_pipeline_supported = 0;
    }
    if (vio_vk.omm_supported) {
        vio_vk.fn_create_micromap     = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCreateMicromapEXT");
        vio_vk.fn_destroy_micromap    = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkDestroyMicromapEXT");
        vio_vk.fn_cmd_build_micromaps = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkCmdBuildMicromapsEXT");
        vio_vk.fn_get_micromap_sizes  = (void *)vkGetDeviceProcAddr(vio_vk.device, "vkGetMicromapBuildSizesEXT");
        if (!vio_vk.fn_create_micromap || !vio_vk.fn_destroy_micromap || !vio_vk.fn_cmd_build_micromaps
            || !vio_vk.fn_get_micromap_sizes || !vio_vk.rt_pipeline_supported) vio_vk.omm_supported = 0;
    }

    /* On-disk pipeline cache (GAP-PHASE5 Block 4): keyed by the device so a
     * blob from another GPU / driver is never fed back (Vulkan validates the
     * header too, but a fresh cache is cheaper than a rejected one). */
    vio_vk.pipeline_cache = VK_NULL_HANDLE;
    if (vio_shader_cache_dir()) {
        VkPhysicalDeviceProperties dp = {0};
        vkGetPhysicalDeviceProperties(vio_vk.physical_device, &dp);
        uint64_t key = vio_shader_cache_hash("vk-pipeline-cache", dp.deviceName, strlen(dp.deviceName));
        key = vio_shader_cache_hash_more(key, &dp.driverVersion, sizeof(dp.driverVersion));
        key = vio_shader_cache_hash_more(key, dp.pipelineCacheUUID, sizeof(dp.pipelineCacheUUID));
        vio_vk.pipeline_cache_key = key;
        size_t len = 0;
        void *data = vio_shader_cache_load(key, "vkpc", &len);
        VkPipelineCacheCreateInfo pci = {0};
        pci.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        pci.initialDataSize = data ? len : 0;
        pci.pInitialData = data;
        if (vkCreatePipelineCache(vio_vk.device, &pci, NULL, &vio_vk.pipeline_cache) != VK_SUCCESS) {
            vio_vk.pipeline_cache = VK_NULL_HANDLE;
            if (data) {   /* corrupt blob? retry empty */
                pci.initialDataSize = 0; pci.pInitialData = NULL;
                if (vkCreatePipelineCache(vio_vk.device, &pci, NULL, &vio_vk.pipeline_cache) != VK_SUCCESS)
                    vio_vk.pipeline_cache = VK_NULL_HANDLE;
            }
        }
        if (data) free(data);
    }

    /* GPU timestamps (GAP-PHASE5 Block 3): only when the graphics family stamps
     * with a non-zero valid-bit count. */
    vio_vk.last_gpu_ms = -1.0;
    vio_vk.ts_result_valid = 0;
    memset(vio_vk.ts_marks, 0, sizeof(vio_vk.ts_marks));
    {
        uint32_t qf_count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(vio_vk.physical_device, &qf_count, NULL);
        VkQueueFamilyProperties *qf = qf_count ? calloc(qf_count, sizeof(VkQueueFamilyProperties)) : NULL;
        if (qf) {
            vkGetPhysicalDeviceQueueFamilyProperties(vio_vk.physical_device, &qf_count, qf);
            if (vio_vk.graphics_family < qf_count && qf[vio_vk.graphics_family].timestampValidBits > 0) {
                VkPhysicalDeviceProperties props = {0};
                vkGetPhysicalDeviceProperties(vio_vk.physical_device, &props);
                VkQueryPoolCreateInfo qp = {0};
                qp.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
                qp.queryType = VK_QUERY_TYPE_TIMESTAMP;
                qp.queryCount = VIO_GPU_TS_PER_FRAME * VIO_VK_MAX_FRAMES_IN_FLIGHT;
                if (vkCreateQueryPool(vio_vk.device, &qp, NULL, &vio_vk.ts_pool) == VK_SUCCESS) {
                    vio_vk.ts_period = props.limits.timestampPeriod;
                } else {
                    vio_vk.ts_pool = VK_NULL_HANDLE;
                }
            }
            free(qf);
        }
    }

    return 0;
}

/* ── Swapchain creation ──────────────────────────────────────────── */

static void cleanup_swapchain(void)
{
    /* render_finished semaphores are per swapchain image; tear them down with
     * the rest of the swapchain. Callers (vio_vulkan_recreate_swapchain and
     * vulkan_shutdown) vkDeviceWaitIdle first, so none is in use by a pending
     * submit or present here. */
    /* All per-image arrays below are calloc'd in create_swapchain, so a
     * partially-built swapchain (cleanup_swapchain called from a create_swapchain
     * failure path, M2) has VK_NULL_HANDLE in the not-yet-created slots; each
     * destroy is guarded on non-NULL and vkDestroy* on NULL is a safe no-op, so
     * this is correct whether the swapchain is fully or partially built. */
    if (vio_vk.render_finished_per_image) {
        for (uint32_t i = 0; i < vio_vk.swapchain_image_count; i++) {
            if (vio_vk.render_finished_per_image[i]) {
                vkDestroySemaphore(vio_vk.device, vio_vk.render_finished_per_image[i], NULL);
            }
        }
        free(vio_vk.render_finished_per_image);
        vio_vk.render_finished_per_image = NULL;
    }

    if (vio_vk.depth_view) { vkDestroyImageView(vio_vk.device, vio_vk.depth_view, NULL); vio_vk.depth_view = VK_NULL_HANDLE; }
    if (vio_vk.depth_image) {
        if (vio_vk.vma_allocator) {
            /* depth_memory is used as VMA allocation handle */
            vio_vma_destroy_image(vio_vk.vma_allocator, vio_vk.depth_image, vio_vk.depth_memory);
        }
        vio_vk.depth_image = VK_NULL_HANDLE;
        vio_vk.depth_memory = VK_NULL_HANDLE;
    }


    if (vio_vk.swapchain_image_views) {
        for (uint32_t i = 0; i < vio_vk.swapchain_image_count; i++) {
            if (vio_vk.swapchain_image_views[i]) {
                vkDestroyImageView(vio_vk.device, vio_vk.swapchain_image_views[i], NULL);
            }
        }
        free(vio_vk.swapchain_image_views);
        vio_vk.swapchain_image_views = NULL;
    }

    free(vio_vk.swapchain_images);
    vio_vk.swapchain_images = NULL;

    if (vio_vk.swapchain) {
        vkDestroySwapchainKHR(vio_vk.device, vio_vk.swapchain, NULL);
        vio_vk.swapchain = VK_NULL_HANDLE;
    }

    /* All per-image arrays are freed and the count's slots no longer exist;
     * zero it so a later cleanup (e.g. shutdown after a failed create) does not
     * iterate a stale count over NULL/freed arrays. create_swapchain re-derives
     * the count via vkGetSwapchainImagesKHR. */
    vio_vk.swapchain_image_count = 0;
}

/* Surface format (Block 10d). SDR: B8G8R8A8_UNORM / sRGB non-linear, so vertex
 * colours land exactly as on the other backends. hdr_output => 1 takes a 10-bit
 * format in HDR10 ST 2084 when the surface offers it; => 2 forces a 10-bit
 * format (ST 2084 preferred, otherwise sRGB-interpreted) so the PQ path runs on
 * an SDR desktop too. Deterministic, so the render pass created at setup and
 * every swapchain recreation agree. */
static int vk_is_10bit(VkFormat f)
{
    return f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 || f == VK_FORMAT_A2R10G10B10_UNORM_PACK32;
}

static VkSurfaceFormatKHR vk_choose_surface_format(void)
{
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vio_vk.physical_device, vio_vk.surface, &n, NULL);
    VkSurfaceFormatKHR *formats = n ? (VkSurfaceFormatKHR *)malloc(n * sizeof(VkSurfaceFormatKHR)) : NULL;
    VkSurfaceFormatKHR chosen = { VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR };
    if (!formats) return chosen;
    vkGetPhysicalDeviceSurfaceFormatsKHR(vio_vk.physical_device, vio_vk.surface, &n, formats);
    int sdr = -1, hdr10 = -1, forced = -1;
    for (uint32_t i = 0; i < n; i++) {
        if (sdr < 0 && formats[i].format == VK_FORMAT_B8G8R8A8_UNORM && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) sdr = (int)i;
        if (!vk_is_10bit(formats[i].format)) continue;
        if (hdr10 < 0 && formats[i].colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) hdr10 = (int)i;
        if (forced < 0 && formats[i].colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) forced = (int)i;
    }
    vio_vk.hdr10_capable = hdr10 >= 0 || forced >= 0;
    vio_vk.hdr_output = 0;
    int pick = sdr >= 0 ? sdr : 0;
    if (vio_vk.hdr_request >= 1 && hdr10 >= 0) {
        pick = hdr10;
        vio_vk.hdr_output = 1;
    } else if (vio_vk.hdr_request == 2 && forced >= 0) {
        pick = forced;
        vio_vk.hdr_output = 1;
    }
    chosen = formats[pick];
    free(formats);
    return chosen;
}

/* Swapchain pixel (4 bytes as stored) to RGBA8. */
static void vk_swapchain_pixel_to_rgba8(const unsigned char *p, unsigned char *d)
{
    VkFormat f = vio_vk.swapchain_format;
    if (vk_is_10bit(f)) {
        uint32_t v = (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        uint32_t lo = v & 0x3FFu, mid = (v >> 10) & 0x3FFu, hi = (v >> 20) & 0x3FFu, a = (v >> 30) & 3u;
        uint32_t r = f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? lo : hi;
        uint32_t b = f == VK_FORMAT_A2B10G10R10_UNORM_PACK32 ? hi : lo;
        d[0] = (unsigned char)(r >> 2);     /* same expansion as vio_rt_rgb10a2_to_rgba8_inplace (D3D) */
        d[1] = (unsigned char)(mid >> 2);
        d[2] = (unsigned char)(b >> 2);
        d[3] = (unsigned char)(a * 85u);
        return;
    }
    int bgra = f == VK_FORMAT_B8G8R8A8_UNORM || f == VK_FORMAT_B8G8R8A8_SRGB;
    d[0] = bgra ? p[2] : p[0];
    d[1] = p[1];
    d[2] = bgra ? p[0] : p[2];
    d[3] = p[3];
}

/* vio_gpu_info: the physical device's name; dedicated memory = the
 * device-local heaps of a discrete GPU (an integrated GPU's device-local heap
 * is system memory, reported as 0 like D3D's DedicatedVideoMemory). */
static void vulkan_gpu_info(const char **name, uint64_t *vram_bytes)
{
    static char gpu_name[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE];
    if (!vio_vk.initialized || !vio_vk.physical_device) return;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(vio_vk.physical_device, &props);
    memcpy(gpu_name, props.deviceName, sizeof(gpu_name));
    gpu_name[sizeof(gpu_name) - 1] = '\0';
    uint64_t vram = 0;
    if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
        VkPhysicalDeviceMemoryProperties mem;
        vkGetPhysicalDeviceMemoryProperties(vio_vk.physical_device, &mem);
        for (uint32_t i = 0; i < mem.memoryHeapCount; i++)
            if (mem.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) vram += mem.memoryHeaps[i].size;
    }
    *name = gpu_name;
    *vram_bytes = vram;
}

static int vulkan_supports_feature(vio_feature feature);

/* SPIR-V version a Vulkan API version consumes, as major * 10 + minor. */
static int vulkan_spirv_for_api(uint32_t api)
{
    uint32_t mn = VK_VERSION_MINOR(api);
    return mn >= 3 ? 16 : mn == 2 ? 15 : mn == 1 ? 13 : 10;
}

/* vio_backend_info (A4): API versions, SPIR-V in use / accepted, adapter
 * identity and the optional features. driverVersion is vendor-encoded. */
static int vulkan_describe(vio_backend_description *out)
{
    static char api[32], driver[32], device[VK_MAX_PHYSICAL_DEVICE_NAME_SIZE], core[16];
    if (!vio_vk.initialized || !vio_vk.physical_device || !out) return -1;
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(vio_vk.physical_device, &props);
    uint32_t inst = vio_vk.instance_api;
    uint32_t used = props.apiVersion < inst ? props.apiVersion : inst;
    snprintf(api, sizeof(api), "Vulkan %u.%u", VK_VERSION_MAJOR(used), VK_VERSION_MINOR(used));
    snprintf(core, sizeof(core), "core_%u_%u", VK_VERSION_MAJOR(props.apiVersion), VK_VERSION_MINOR(props.apiVersion));
    memcpy(device, props.deviceName, sizeof(device));
    device[sizeof(device) - 1] = '\0';
    uint32_t v = props.driverVersion;
    if (props.vendorID == 0x10DE)
        snprintf(driver, sizeof(driver), "%u.%u", (v >> 22) & 0x3FF, (v >> 14) & 0xFF);
#ifdef _WIN32
    else if (props.vendorID == 0x8086)
        snprintf(driver, sizeof(driver), "%u.%u", v >> 14, v & 0x3FFF);
#endif
    else
        snprintf(driver, sizeof(driver), "%u.%u.%u", VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v), VK_VERSION_PATCH(v));
    out->api = api;
    out->device = device;
    out->shading_language = "SPIR-V";
    out->shading_language_version = vulkan_spirv_for_api(used);
    out->shading_language_max = vulkan_spirv_for_api(props.apiVersion);
    out->family_count = 0;
    out->families[out->family_count++] = core;
    out->cap_count = 0;
    vio_describe_feature_caps(out, vulkan_supports_feature);
    /* VULKAN-MODERN-PLAN: required at device selection, so always on here. */
    static const char *modern[] = { "dynamic_rendering", "synchronization2", "timeline_semaphore" };
    for (int i = 0; i < 3 && out->cap_count < VIO_BACKEND_INFO_MAX_CAPS; i++) {
        out->cap_names[out->cap_count] = modern[i];
        out->cap_values[out->cap_count++] = 1;
    }
    out->vendor_id = props.vendorID;
    out->driver = driver;
    switch (props.deviceType) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU:   out->device_type = "discrete"; break;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: out->device_type = "integrated"; break;
    case VK_PHYSICAL_DEVICE_TYPE_CPU:            out->device_type = "software"; break;
    default:                                     out->device_type = NULL; break;
    }
    const char *name = NULL;
    vulkan_gpu_info(&name, &out->vram_bytes);
    return 0;
}

static int vulkan_has_device_ext(VkExtensionProperties *ext, uint32_t n, const char *name)
{
    for (uint32_t i = 0; i < n; i++) if (strcmp(ext[i].extensionName, name) == 0) return 1;
    return 0;
}

static int vulkan_device_type_rank(VkPhysicalDeviceType t)
{
    return t == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 0 : t == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 1
         : t == VK_PHYSICAL_DEVICE_TYPE_CPU ? 3 : 2;
}

/* vio_adapters (A6): a throwaway instance lists the physical devices with
 * their core features and extensions; discrete devices first. */
static int vulkan_enumerate_adapters(vio_adapter_info *out, int max)
{
    VkApplicationInfo app = { VK_STRUCTURE_TYPE_APPLICATION_INFO };
    VkInstanceCreateInfo ci = { VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO };
    VkInstance inst = VK_NULL_HANDLE;
    uint32_t loader = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion(&loader) != VK_SUCCESS) loader = VK_API_VERSION_1_0;
    app.pApplicationName = "vio_adapters";
    app.apiVersion = loader >= VK_API_VERSION_1_1 ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
    ci.pApplicationInfo = &app;
#ifdef __APPLE__
    /* MoltenVK devices are only listed when the portability enumeration is on,
     * exactly as in vulkan_create_instance. */
    const char *portability = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    ci.enabledExtensionCount   = 1;
    ci.ppEnabledExtensionNames = &portability;
    ci.flags                   = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
#endif
    if (vkCreateInstance(&ci, NULL, &inst) != VK_SUCCESS) return 0;
    uint32_t count = 0;
    vkEnumeratePhysicalDevices(inst, &count, NULL);
    VkPhysicalDevice *pds = count ? (VkPhysicalDevice *)calloc(count, sizeof(*pds)) : NULL;
    if (pds) vkEnumeratePhysicalDevices(inst, &count, pds);
    else count = 0;
    int n = 0;
    for (int rank = 0; rank < 4; rank++) {
        for (uint32_t i = 0; i < count && n < max; i++) {
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(pds[i], &p);
            if (vulkan_device_type_rank(p.deviceType) != rank) continue;
            vio_adapter_info *a = &out[n++];
            memset(a, 0, sizeof(*a));
            snprintf(a->name, sizeof(a->name), "%s", p.deviceName);
            a->vendor_id = p.vendorID;
            a->device_id = p.deviceID;
            uint32_t v = p.driverVersion;
            if (p.vendorID == 0x10DE)
                snprintf(a->driver, sizeof(a->driver), "%u.%u", (v >> 22) & 0x3FF, (v >> 14) & 0xFF);
#ifdef _WIN32
            else if (p.vendorID == 0x8086)
                snprintf(a->driver, sizeof(a->driver), "%u.%u", v >> 14, v & 0x3FFF);
#endif
            else
                snprintf(a->driver, sizeof(a->driver), "%u.%u.%u", VK_VERSION_MAJOR(v), VK_VERSION_MINOR(v), VK_VERSION_PATCH(v));
            a->device_type = rank == 0 ? "discrete" : rank == 1 ? "integrated" : rank == 3 ? "software" : NULL;
            if (rank == 0) {
                VkPhysicalDeviceMemoryProperties mem;
                vkGetPhysicalDeviceMemoryProperties(pds[i], &mem);
                for (uint32_t h = 0; h < mem.memoryHeapCount; h++)
                    if (mem.memoryHeaps[h].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) a->vram_bytes += mem.memoryHeaps[h].size;
            }
            VkPhysicalDeviceFeatures f;
            vkGetPhysicalDeviceFeatures(pds[i], &f);
            memset(&a->features, 0, sizeof(a->features));
            vio_featset_add(&a->features, VIO_FEATURE_COMPUTE);
            vio_featset_add(&a->features, VIO_FEATURE_3D_PIPELINE);
            vio_featset_add(&a->features, VIO_FEATURE_INDIRECT_DRAW);
            if (f.geometryShader)       vio_featset_add(&a->features, VIO_FEATURE_GEOMETRY);
            if (f.tessellationShader)   vio_featset_add(&a->features, VIO_FEATURE_TESSELLATION);
            if (f.multiViewport)        vio_featset_add(&a->features, VIO_FEATURE_MULTI_VIEWPORT);
            if (f.textureCompressionBC) vio_featset_add(&a->features, VIO_FEATURE_TEXTURE_COMPRESSION_BC);
            if (f.textureCompressionASTC_LDR) vio_featset_add(&a->features, VIO_FEATURE_TEXTURE_COMPRESSION_ASTC);
            if (p.apiVersion >= VK_API_VERSION_1_1) vio_featset_add(&a->features, VIO_FEATURE_MULTIVIEW);
            uint32_t ne = 0;
            vkEnumerateDeviceExtensionProperties(pds[i], NULL, &ne, NULL);
            VkExtensionProperties *ext = ne ? (VkExtensionProperties *)calloc(ne, sizeof(*ext)) : NULL;
            if (ext && vkEnumerateDeviceExtensionProperties(pds[i], NULL, &ne, ext) == VK_SUCCESS) {
                if (vulkan_has_device_ext(ext, ne, "VK_KHR_ray_query")) vio_featset_add(&a->features, VIO_FEATURE_RAY_QUERY);
                if (vulkan_has_device_ext(ext, ne, "VK_KHR_ray_tracing_pipeline")) vio_featset_add(&a->features, VIO_FEATURE_RAYTRACING);
                if (vulkan_has_device_ext(ext, ne, "VK_EXT_mesh_shader")) vio_featset_add(&a->features, VIO_FEATURE_MESH_SHADER);
                if (vulkan_has_device_ext(ext, ne, "VK_KHR_fragment_shading_rate")) vio_featset_add(&a->features, VIO_FEATURE_SHADING_RATE);
                if (vulkan_has_device_ext(ext, ne, "VK_KHR_fragment_shader_barycentric")) vio_featset_add(&a->features, VIO_FEATURE_BARYCENTRICS);
                if (vulkan_has_device_ext(ext, ne, "VK_KHR_cooperative_matrix")) vio_featset_add(&a->features, VIO_FEATURE_COOPERATIVE_MATRIX);
                if (p.apiVersion >= VK_API_VERSION_1_2 || vulkan_has_device_ext(ext, ne, "VK_EXT_descriptor_indexing"))
                    vio_featset_add(&a->features, VIO_FEATURE_BINDLESS);
            }
            free(ext);
            if (p.apiVersion >= VK_API_VERSION_1_1) vio_featset_add(&a->features, VIO_FEATURE_SUBGROUP);
        }
    }
    free(pds);
    vkDestroyInstance(inst, NULL);
    return n;
}

static int vulkan_update_texture(void *tex_obj, const void *pixels, int x, int y, int w, int h);

/* Glyph atlas filled on demand (A33): the atlas is an R8 texture from
 * create_texture (single_channel); the sub-region upload is update_texture's. */
static int vulkan_update_font_atlas(void *font_obj, const unsigned char *r8, int x, int y, int w, int h)
{
    vio_font_object *font = (vio_font_object *)font_obj;
    vio_texture_object shim;
    if (!font || !font->atlas_backend_texture || !r8) return -1;
    memset(&shim, 0, sizeof(shim));
    shim.backend_texture = font->atlas_backend_texture;
    shim.channels = 1;
    shim.width = font->atlas_w;
    shim.height = font->atlas_h;
    return vulkan_update_texture(&shim, r8, x, y, w, h);
}

static void vulkan_swapchain_info(vio_swapchain_info *out)
{
    out->buffer_count  = (int)vio_vk.swapchain_image_count;
    out->frame_latency = 0;
    out->waitable      = 0;
    out->hdr_output    = vio_vk.hdr_output;
    out->format        = vk_is_10bit(vio_vk.swapchain_format) ? VIO_FORMAT_RGB10A2 : VIO_FORMAT_RGBA8;
    out->shader_model  = 0;
}

static int create_swapchain(void)
{
    VkSurfaceCapabilitiesKHR caps;
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(vio_vk.physical_device, vio_vk.surface, &caps);

    /* Choose format (SDR B8G8R8A8, or 10-bit for hdr_output, Block 10d) */
    VkSurfaceFormatKHR chosen_format = vk_choose_surface_format();

    /* Choose present mode */
    uint32_t pm_count;
    vkGetPhysicalDeviceSurfacePresentModesKHR(vio_vk.physical_device, vio_vk.surface, &pm_count, NULL);
    VkPresentModeKHR *modes = malloc(pm_count * sizeof(VkPresentModeKHR));
    vkGetPhysicalDeviceSurfacePresentModesKHR(vio_vk.physical_device, vio_vk.surface, &pm_count, modes);

    /* FIFO is the only mode the spec guarantees and is real vsync. With
     * vsync off, IMMEDIATE gives the uncapped frame rate D3D/GL deliver
     * (vio_create(['vsync' => false]) used to leave Vulkan refresh-capped on
     * MAILBOX); MAILBOX is the fallback when IMMEDIATE is absent (GAP-PLAN 2.7). */
    VkPresentModeKHR chosen_mode = VK_PRESENT_MODE_FIFO_KHR; /* vsync, always available */
    if (!vio_vk.vsync) {
        int has_immediate = 0, has_mailbox = 0;
        for (uint32_t i = 0; i < pm_count; i++) {
            if (modes[i] == VK_PRESENT_MODE_IMMEDIATE_KHR) has_immediate = 1;
            if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR)   has_mailbox = 1;
        }
        if (has_immediate)    chosen_mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else if (has_mailbox) chosen_mode = VK_PRESENT_MODE_MAILBOX_KHR;
    }
    free(modes);

    /* Choose extent */
    VkExtent2D extent;
    if (caps.currentExtent.width != UINT32_MAX) {
        extent = caps.currentExtent;
    } else {
        extent.width  = (uint32_t)vio_vk.framebuffer_width;
        extent.height = (uint32_t)vio_vk.framebuffer_height;
        if (extent.width < caps.minImageExtent.width) extent.width = caps.minImageExtent.width;
        if (extent.width > caps.maxImageExtent.width) extent.width = caps.maxImageExtent.width;
        if (extent.height < caps.minImageExtent.height) extent.height = caps.minImageExtent.height;
        if (extent.height > caps.maxImageExtent.height) extent.height = caps.maxImageExtent.height;
    }

    uint32_t image_count = caps.minImageCount + 1;
    if (caps.maxImageCount > 0 && image_count > caps.maxImageCount) {
        image_count = caps.maxImageCount;
    }

    VkSwapchainCreateInfoKHR sc_info = {0};
    sc_info.sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sc_info.surface          = vio_vk.surface;
    sc_info.minImageCount    = image_count;
    sc_info.imageFormat      = chosen_format.format;
    sc_info.imageColorSpace  = chosen_format.colorSpace;
    sc_info.imageExtent      = extent;
    sc_info.imageArrayLayers = 1;
    /* COLOR_ATTACHMENT for rendering; TRANSFER_SRC so vio_read_pixels can
     * vkCmdCopyImageToBuffer the last-rendered swapchain image (Phase 5).
     * imageUsage must be a subset of caps.supportedUsageFlags (Vulkan spec
     * §"Swapchain"); TRANSFER_SRC is virtually universal on desktop, but guard
     * it so creation never fails on an exotic surface — read_pixels just
     * degrades to unsupported there (and warns at copy time). */
    sc_info.imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    vio_vk.swapchain_transfer_src = 0;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) {
        sc_info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        vio_vk.swapchain_transfer_src = 1;
    }
    sc_info.preTransform     = caps.currentTransform;
    sc_info.compositeAlpha   = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sc_info.presentMode      = chosen_mode;
    sc_info.clipped          = VK_TRUE;

    uint32_t queue_families[] = { vio_vk.graphics_family, vio_vk.present_family };
    if (vio_vk.graphics_family != vio_vk.present_family) {
        sc_info.imageSharingMode      = VK_SHARING_MODE_CONCURRENT;
        sc_info.queueFamilyIndexCount = 2;
        sc_info.pQueueFamilyIndices   = queue_families;
    } else {
        sc_info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    }

    VkResult result = vkCreateSwapchainKHR(vio_vk.device, &sc_info, NULL, &vio_vk.swapchain);
    if (result != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to create Vulkan swapchain (VkResult %d)", result);
        return -1;
    }

    vio_vk.swapchain_format = chosen_format.format;
    vio_vk.swapchain_extent = extent;

    /* Get swapchain images */
    vkGetSwapchainImagesKHR(vio_vk.device, vio_vk.swapchain, &vio_vk.swapchain_image_count, NULL);
    vio_vk.swapchain_images = malloc(vio_vk.swapchain_image_count * sizeof(VkImage));
    vkGetSwapchainImagesKHR(vio_vk.device, vio_vk.swapchain, &vio_vk.swapchain_image_count, vio_vk.swapchain_images);

    /* Create image views. calloc so a partial loop leaves VK_NULL_HANDLE in the
     * not-yet-created slots, making cleanup_swapchain() safe on a failure path
     * (M2 — all-or-nothing creation). */
    vio_vk.swapchain_image_views = calloc(vio_vk.swapchain_image_count, sizeof(VkImageView));
    for (uint32_t i = 0; i < vio_vk.swapchain_image_count; i++) {
        VkImageViewCreateInfo iv_info = {0};
        iv_info.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        iv_info.image    = vio_vk.swapchain_images[i];
        iv_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        iv_info.format   = vio_vk.swapchain_format;
        iv_info.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT;
        iv_info.subresourceRange.baseMipLevel   = 0;
        iv_info.subresourceRange.levelCount     = 1;
        iv_info.subresourceRange.baseArrayLayer = 0;
        iv_info.subresourceRange.layerCount     = 1;

        if (vkCreateImageView(vio_vk.device, &iv_info, NULL, &vio_vk.swapchain_image_views[i]) != VK_SUCCESS) {
            php_error_docref(NULL, E_WARNING, "Failed to create swapchain image view %u", i);
            goto fail_cleanup;
        }
    }

    /* Create depth buffer */
    VkFormat depth_format = find_depth_format();
    VkImageCreateInfo depth_img_info = {0};
    depth_img_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    depth_img_info.imageType     = VK_IMAGE_TYPE_2D;
    depth_img_info.format        = depth_format;
    depth_img_info.extent.width  = extent.width;
    depth_img_info.extent.height = extent.height;
    depth_img_info.extent.depth  = 1;
    depth_img_info.mipLevels     = 1;
    depth_img_info.arrayLayers   = 1;
    depth_img_info.samples       = VK_SAMPLE_COUNT_1_BIT;
    depth_img_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
    depth_img_info.usage         = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;

    void *depth_alloc = NULL;
    if (vio_vma_create_image(vio_vk.vma_allocator, &depth_img_info,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                              &vio_vk.depth_image, &depth_alloc) != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to create depth image");
        goto fail_cleanup;
    }
    vio_vk.depth_memory = (VkDeviceMemory)depth_alloc; /* Stores VMA allocation handle */

    VkImageViewCreateInfo depth_view_info = {0};
    depth_view_info.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    depth_view_info.image    = vio_vk.depth_image;
    depth_view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    depth_view_info.format   = depth_format;
    depth_view_info.subresourceRange.aspectMask     = VK_IMAGE_ASPECT_DEPTH_BIT;
    depth_view_info.subresourceRange.baseMipLevel   = 0;
    depth_view_info.subresourceRange.levelCount     = 1;
    depth_view_info.subresourceRange.baseArrayLayer = 0;
    depth_view_info.subresourceRange.layerCount     = 1;

    if (vkCreateImageView(vio_vk.device, &depth_view_info, NULL, &vio_vk.depth_view) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to create depth image view");
        goto fail_cleanup;
    }

    /* Create one render_finished semaphore PER SWAPCHAIN IMAGE (see the field
     * comment in vio_vulkan.h). Sized to swapchain_image_count, which may differ
     * across recreates — cleanup_swapchain() destroys these, so the count is
     * always re-derived here. */
    vio_vk.render_finished_per_image =
        calloc(vio_vk.swapchain_image_count, sizeof(VkSemaphore));
    for (uint32_t i = 0; i < vio_vk.swapchain_image_count; i++) {
        VkSemaphoreCreateInfo sem_info = {0};
        sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (vkCreateSemaphore(vio_vk.device, &sem_info, NULL,
                              &vio_vk.render_finished_per_image[i]) != VK_SUCCESS) {
            php_error_docref(NULL, E_WARNING, "Failed to create render_finished semaphore %u", i);
            goto fail_cleanup;
        }
    }

    return 0;

fail_cleanup:
    /* M2 — all-or-nothing: tear down everything this call created so far so a
     * partial swapchain is never left behind. cleanup_swapchain() guards every
     * handle on non-NULL and the per-image arrays are calloc'd, so it correctly
     * frees only what was created (including the just-created swapchain handle,
     * image-view/framebuffer/semaphore arrays at whatever fill level, and the
     * depth image/view). Callers (setup_context / recreate) see the -1 and do
     * not proceed with half-built state. */
    cleanup_swapchain();
    return -1;
}

/* ── Per-frame resources ─────────────────────────────────────────── */

/* The timeline semaphore every submission signals (created on first use, so
 * uploads before the frame resources exist work too). */
static int vk_ensure_timeline(void)
{
    if (vio_vk.timeline) return 0;
    if (!vio_vk.device) return -1;
    VkSemaphoreTypeCreateInfo type = {0};
    type.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
    type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    type.initialValue  = 0;
    VkSemaphoreCreateInfo tci = {0};
    tci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    tci.pNext = &type;
    if (vkCreateSemaphore(vio_vk.device, &tci, NULL, &vio_vk.timeline) != VK_SUCCESS) {
        vio_vk.timeline = VK_NULL_HANDLE;
        return -1;
    }
    vio_vk.timeline_value = 0;
    return 0;
}

static int create_frame_resources(void)
{
    for (int i = 0; i < VIO_VK_MAX_FRAMES_IN_FLIGHT; i++) {
        vio_vk_frame *f = &vio_vk.frames[i];

        VkCommandPoolCreateInfo pool_info = {0};
        pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool_info.queueFamilyIndex = vio_vk.graphics_family;

        if (vkCreateCommandPool(vio_vk.device, &pool_info, NULL, &f->cmd_pool) != VK_SUCCESS) {
            return -1;
        }

        VkCommandBufferAllocateInfo alloc_info = {0};
        alloc_info.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc_info.commandPool        = f->cmd_pool;
        alloc_info.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc_info.commandBufferCount = 1;

        if (vkAllocateCommandBuffers(vio_vk.device, &alloc_info, &f->cmd_buf) != VK_SUCCESS) {
            return -1;
        }

        /* image_available stays per frame-in-flight: it is signalled by
         * vkAcquireNextImageKHR and waited by this frame's submit, so it is
         * never reused across an in-flight present (unlike render_finished,
         * which lives per swapchain image in vio_vk.render_finished_per_image). */
        VkSemaphoreCreateInfo sem_info = {0};
        sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        vkCreateSemaphore(vio_vk.device, &sem_info, NULL, &f->image_available);
        f->value = 0;
    }

    return vk_ensure_timeline();
}

uint64_t vio_vk_submit(VkCommandBuffer cmd, VkSemaphore wait_bin, VkPipelineStageFlags2 wait_stage, VkSemaphore signal_bin)
{
    if (vk_ensure_timeline() != 0 || !vio_vk.fn_submit2) return 0;
    uint64_t value = vio_vk.timeline_value + 1;
    VkSemaphoreSubmitInfo wait = {0};
    wait.sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    wait.semaphore = wait_bin;
    wait.stageMask = wait_stage;
    VkSemaphoreSubmitInfo sig[2];
    memset(sig, 0, sizeof(sig));
    sig[0].sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    sig[0].semaphore = vio_vk.timeline;
    sig[0].value     = value;
    sig[0].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    sig[1].sType     = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
    sig[1].semaphore = signal_bin;
    sig[1].stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkCommandBufferSubmitInfo cb = {0};
    cb.sType         = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cb.commandBuffer = cmd;
    VkSubmitInfo2 si = {0};
    si.sType                    = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
    si.waitSemaphoreInfoCount   = wait_bin ? 1 : 0;
    si.pWaitSemaphoreInfos      = wait_bin ? &wait : NULL;
    si.commandBufferInfoCount   = cmd ? 1 : 0;
    si.pCommandBufferInfos      = cmd ? &cb : NULL;
    si.signalSemaphoreInfoCount = signal_bin ? 2 : 1;
    si.pSignalSemaphoreInfos    = sig;
    if (((PFN_vkQueueSubmit2)vio_vk.fn_submit2)(vio_vk.graphics_queue, 1, &si, VK_NULL_HANDLE) != VK_SUCCESS) return 0;
    vio_vk.timeline_value = value;
    return value;
}

void vio_vk_wait_value(uint64_t value)
{
    if (!value || !vio_vk.timeline || !vio_vk.fn_wait_semaphores) return;
    VkSemaphoreWaitInfo wi = {0};
    wi.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    wi.semaphoreCount = 1;
    wi.pSemaphores    = &vio_vk.timeline;
    wi.pValues        = &value;
    ((PFN_vkWaitSemaphores)vio_vk.fn_wait_semaphores)(vio_vk.device, &wi, UINT64_MAX);
}

int vio_vk_value_reached(uint64_t value)
{
    if (!value || !vio_vk.timeline || !vio_vk.fn_wait_semaphores) return 1;
    VkSemaphoreWaitInfo wi = {0};
    wi.sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO;
    wi.semaphoreCount = 1;
    wi.pSemaphores    = &vio_vk.timeline;
    wi.pValues        = &value;
    return ((PFN_vkWaitSemaphores)vio_vk.fn_wait_semaphores)(vio_vk.device, &wi, 0) == VK_SUCCESS;
}

static void destroy_frame_resources(void)
{
    if (vio_vk.ts_pool) {
        vkDestroyQueryPool(vio_vk.device, vio_vk.ts_pool, NULL);
        vio_vk.ts_pool = VK_NULL_HANDLE;
    }
    for (int i = 0; i < VIO_VK_MAX_FRAMES_IN_FLIGHT; i++) {
        vio_vk_frame *f = &vio_vk.frames[i];
        if (f->image_available) vkDestroySemaphore(vio_vk.device, f->image_available, NULL);
        if (f->cmd_pool) vkDestroyCommandPool(vio_vk.device, f->cmd_pool, NULL);
        f->value = 0;
    }
    if (vio_vk.timeline) { vkDestroySemaphore(vio_vk.device, vio_vk.timeline, NULL); vio_vk.timeline = VK_NULL_HANDLE; }
    vio_vk.capture_value = 0;
}

/* ── Swapchain recreation ────────────────────────────────────────── */

int vio_vulkan_recreate_swapchain(void)
{
    if (vio_vk.platform_window) {
        int w = 0, h = 0;
        vio_plat()->get_framebuffer_size(vio_vk.platform_window, &w, &h);
        while (w == 0 || h == 0) {   /* minimised: wait until there is something to present into */
            vio_plat()->get_framebuffer_size(vio_vk.platform_window, &w, &h);
            vio_plat()->wait_events(-1.0);
        }
        vio_vk.framebuffer_width  = w;
        vio_vk.framebuffer_height = h;
    }

    vkDeviceWaitIdle(vio_vk.device);
    cleanup_swapchain();
    return create_swapchain();
}

/* ── Further windows (DESKTOP-APP-PLAN Phase 4) ──────────────────────
 * The surface / swapchain fields of vio_vk, one record per window. Frame slots,
 * command buffers, acquire semaphores and the timeline stay per device: a slot's
 * acquire semaphore is waited by the submit of the frame that acquired with it,
 * whichever swapchain that was. set_swapchain stores the active window's fields
 * and loads the other's; everything else keeps reading vio_vk. */
typedef struct _vio_vk_swapchain {
    VkSurfaceKHR    surface;
    VkSwapchainKHR  swapchain;
    VkFormat        swapchain_format;
    VkExtent2D      swapchain_extent;
    VkImage        *swapchain_images;
    VkImageView    *swapchain_image_views;
    uint32_t        swapchain_image_count;
    VkSemaphore    *render_finished_per_image;
    VkImage         depth_image;
    VkDeviceMemory  depth_memory;
    VkImageView     depth_view;
    uint32_t        current_image_index;
    int             swapchain_needs_recreate, vsync, headless, swapchain_transfer_src;
    int             hdr_request, hdr_output, hdr10_capable;
    VkBuffer        capture_buf;
    void           *capture_alloc;
    VkDeviceSize    capture_size;
    uint32_t        capture_w, capture_h;
    int             capture_valid;
    uint64_t        capture_value;
    void           *platform_window;
    int             framebuffer_width, framebuffer_height;
} vio_vk_swapchain;

static vio_vk_swapchain  vk_main_sc;
static vio_vk_swapchain *vk_cur_sc;   /* NULL: the main window's fields are loaded */

#define VK_SC_FIELDS(X) \
    X(surface) X(swapchain) X(swapchain_format) X(swapchain_extent) X(swapchain_images) \
    X(swapchain_image_views) X(swapchain_image_count) X(render_finished_per_image) X(depth_image) \
    X(depth_memory) X(depth_view) X(current_image_index) X(swapchain_needs_recreate) X(vsync) X(headless) \
    X(swapchain_transfer_src) X(hdr_request) X(hdr_output) X(hdr10_capable) X(capture_buf) X(capture_alloc) \
    X(capture_size) X(capture_w) X(capture_h) X(capture_valid) X(capture_value) X(platform_window) \
    X(framebuffer_width) X(framebuffer_height)

static void vk_sc_store(vio_vk_swapchain *r)
{
#define X(f) r->f = vio_vk.f;
    VK_SC_FIELDS(X)
#undef X
}

static void vk_sc_load(const vio_vk_swapchain *r)
{
#define X(f) vio_vk.f = r->f;
    VK_SC_FIELDS(X)
#undef X
}

static void vulkan_set_swapchain(void *swapchain)
{
    vio_vk_swapchain *target = swapchain ? (vio_vk_swapchain *)swapchain : &vk_main_sc;
    vio_vk_swapchain *cur = vk_cur_sc ? vk_cur_sc : &vk_main_sc;
    if (target == cur) return;
    vk_sc_store(cur);
    vk_sc_load(target);
    vk_cur_sc = target == &vk_main_sc ? NULL : target;
}

/* Tear down the loaded window's swapchain, capture buffer and surface. */
static void vk_sc_destroy_loaded(void)
{
    cleanup_swapchain();
    if (vio_vk.capture_buf && vio_vk.vma_allocator)
        vio_vma_destroy_buffer(vio_vk.vma_allocator, vio_vk.capture_buf, vio_vk.capture_alloc);
    vio_vk.capture_buf = VK_NULL_HANDLE;
    vio_vk.capture_alloc = NULL;
    if (vio_vk.surface) vkDestroySurfaceKHR(vio_vk.instance, vio_vk.surface, NULL);
    vio_vk.surface = VK_NULL_HANDLE;
}

static void *vulkan_create_swapchain(void *platform_window, const vio_config *cfg)
{
    if (!vio_vk.initialized || !vio_vk.device || !platform_window || !vio_plat()->vk_create_surface) return NULL;
    vio_vk_swapchain *rec = (vio_vk_swapchain *)calloc(1, sizeof(*rec));
    if (!rec) return NULL;
    vio_vk_swapchain *prev = vk_cur_sc ? vk_cur_sc : &vk_main_sc;
    vk_sc_store(prev);
    VkFormat main_format = vk_main_sc.swapchain_format;   /* stored just above when the main one is loaded */

    vio_vk_swapchain blank;
    memset(&blank, 0, sizeof(blank));
    blank.platform_window = platform_window;
    blank.vsync = cfg->vsync;
    blank.headless = cfg->headless;
    blank.hdr_request = prev->hdr_request;
    vk_sc_load(&blank);

    int ok = 0;
    if (vio_plat()->vk_create_surface(platform_window, (void *)vio_vk.instance, (void *)&vio_vk.surface) == VK_SUCCESS) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(vio_vk.physical_device, vio_vk.present_family, vio_vk.surface, &present);
        vio_plat()->get_framebuffer_size(platform_window, &vio_vk.framebuffer_width, &vio_vk.framebuffer_height);
        /* the 2D pipelines are built for the main swapchain's format */
        ok = present && create_swapchain() == 0 && vio_vk.swapchain_format == main_format;
    }
    if (!ok) {
        vk_sc_destroy_loaded();
        vk_sc_load(prev);
        free(rec);
        return NULL;
    }
    vk_sc_store(rec);
    vk_sc_load(prev);
    return rec;
}

static void vulkan_destroy_swapchain(void *swapchain)
{
    vio_vk_swapchain *rec = (vio_vk_swapchain *)swapchain;
    if (!rec) return;
    if (vk_cur_sc == rec) vulkan_set_swapchain(NULL);
    vio_vk_swapchain *cur = vk_cur_sc ? vk_cur_sc : &vk_main_sc;
    vkDeviceWaitIdle(vio_vk.device);   /* a frame in flight may still present or copy it */
    vk_sc_store(cur);
    vk_sc_load(rec);
    vk_sc_destroy_loaded();
    vk_sc_load(cur);
    free(rec);
}

/* ── Full Vulkan setup ───────────────────────────────────────────── */

int vio_vulkan_setup_context(void *platform_window, vio_config *cfg)
{
    memset(&vio_vk, 0, sizeof(vio_vk));
    vio_vk.platform_window = platform_window;
    vio_vk.clear_r = 0.1f;
    vio_vk.clear_g = 0.1f;
    vio_vk.clear_b = 0.1f;
    vio_vk.clear_a = 1.0f;
    vio_vk.vsync   = cfg->vsync;   /* read by create_swapchain (present mode) */
    vio_vk.headless = cfg->headless;
    vio_vk.hdr_request = cfg->hdr_output;
    vio_vk.hdr_paper_white = cfg->hdr_paper_white > 0.0f ? cfg->hdr_paper_white : 200.0f;

    /* 1. Instance */
    if (create_instance(cfg->debug) != 0) return -1;

    /* 2. Surface (from the platform window) */
    if (!vio_plat()->vk_create_surface
        || vio_plat()->vk_create_surface(platform_window, (void *)vio_vk.instance, (void *)&vio_vk.surface) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Failed to create Vulkan window surface");
        return -1;
    }

    vio_plat()->get_framebuffer_size(platform_window, &vio_vk.framebuffer_width, &vio_vk.framebuffer_height);

    /* 3. Physical device */
    if (select_physical_device() != 0) return -1;

    /* 4. Logical device */
    if (create_logical_device() != 0) return -1;

    /* 5. VMA allocator */
    if (vio_vma_create(vio_vk.instance, vio_vk.physical_device, vio_vk.device, &vio_vk.vma_allocator) != 0) {
        php_error_docref(NULL, E_WARNING, "Failed to create VMA allocator");
        return -1;
    }

    /* 6. Depth format (sets depth_has_stencil); passes are dynamic rendering
     * (VULKAN-MODERN-PLAN phase 4), there is no render-pass object. */
    (void)find_depth_format();

    /* 7. Swapchain */
    if (create_swapchain() != 0) return -1;

    /* 8. Per-frame resources */
    if (create_frame_resources() != 0) return -1;

    vio_vk.initialized = 1;
    return 0;
}

/* ── Backend vtable implementation ───────────────────────────────── */

/* Forward decl: defined with the texture code below, used by vulkan_shutdown's
 * live-texture sweep above it. */
static void vulkan_release_texture_gpu(vio_vulkan_texture *tex, int wait);

/* Forward decls: the compute GPU-release helpers, defined far below, are needed
 * by vulkan_shutdown's pre-vkDestroyDevice sweep of live compute buffers/
 * pipelines. They unlink the node + free its GPU objects but NOT the heap struct
 * (the owning PHP object's free handler does that — see the texture pattern), so
 * the sweep and PHP GC never double-free. The list-node types are file-local, so
 * the forward decls use the concrete struct types declared just below. */
struct _vio_vulkan_compute_buffer;
struct _vio_vulkan_compute_pipeline;
static void vulkan_release_compute_buffer_gpu(struct _vio_vulkan_compute_buffer *cb);
static void vulkan_release_compute_pipeline_gpu(struct _vio_vulkan_compute_pipeline *cp);
/* Compute descriptor pools and async bookkeeping (defined with the compute primitive). */
static void vkc_pools_reset(int slot);
static void vkc_pools_destroy(void);
static void vkc_frame_submitted(void);

static int vulkan_init(vio_config *cfg)
{
    snprintf(vk_adapter_wanted, sizeof(vk_adapter_wanted), "%s", cfg ? cfg->adapter_name : "");
    /* Actual init happens in vio_vulkan_setup_context after window creation */
    return 0;
}

/* ── Bindless table (vio_texture_index, BINDLESS-PLAN.md) ─────────────── */

VkDescriptorSetLayout vio_vk_bindless_layout(void)
{
    if (!vio_vk.device || !vio_vk.bindless_supported) return VK_NULL_HANDLE;
    if (vio_vk.bindless_layout) return vio_vk.bindless_layout;
    VkSamplerCreateInfo sci = {0};
    sci.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter    = VK_FILTER_LINEAR;
    sci.minFilter    = VK_FILTER_LINEAR;
    sci.mipmapMode   = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    sci.maxLod       = VK_LOD_CLAMP_NONE;
    if (vkCreateSampler(vio_vk.device, &sci, NULL, &vio_vk.bindless_sampler) != VK_SUCCESS) return VK_NULL_HANDLE;
    /* Bindings 2..4: vio_sampler_nearest, vio_sampler_clamp, vio_sampler_nearest_clamp. */
    for (int v = 0; v < 3; v++) {
        int nearest = (v + 1) & 1, clamp = (v + 1) & 2;
        VkSamplerCreateInfo vi = sci;
        vi.magFilter = vi.minFilter = nearest ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
        vi.mipmapMode = nearest ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
        vi.addressModeU = vi.addressModeV = vi.addressModeW = clamp ? VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_REPEAT;
        if (vkCreateSampler(vio_vk.device, &vi, NULL, &vio_vk.bindless_sampler_variants[v]) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    /* Binding 7: vio_sampler_aniso - linear, repeat, up to 16x anisotropic (the
     * device limit; plain linear where the device has no anisotropy). */
    {
        VkSamplerCreateInfo ai = sci;
        if (vio_vk.anisotropy_supported) {
            ai.anisotropyEnable = VK_TRUE;
            ai.maxAnisotropy = vio_vk.max_anisotropy < 16.0f ? vio_vk.max_anisotropy : 16.0f;
        }
        if (vkCreateSampler(vio_vk.device, &ai, NULL, &vio_vk.bindless_sampler_variants[3]) != VK_SUCCESS) return VK_NULL_HANDLE;
        /* Binding 8: vio_sampler_aniso_clamp - the same, clamped to the edge. */
        ai.addressModeU = ai.addressModeV = ai.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        if (vkCreateSampler(vio_vk.device, &ai, NULL, &vio_vk.bindless_sampler_variants[4]) != VK_SUCCESS) return VK_NULL_HANDLE;
    }
    VkDescriptorSetLayoutBinding b[9];
    memset(b, 0, sizeof(b));
    b[0].binding            = 0;
    b[0].descriptorType     = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    b[0].descriptorCount    = VIO_BINDLESS_MAX;
    b[0].stageFlags         = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    b[1].binding            = 1;
    b[1].descriptorType     = VK_DESCRIPTOR_TYPE_SAMPLER;
    b[1].descriptorCount    = 1;
    b[1].stageFlags         = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT;
    b[1].pImmutableSamplers = &vio_vk.bindless_sampler;
    for (int v = 0; v < 3; v++) {
        b[2 + v] = b[1];
        b[2 + v].binding = 2 + (uint32_t)v;
        b[2 + v].pImmutableSamplers = &vio_vk.bindless_sampler_variants[v];
    }
    /* Bindings 5 / 6: vio_cubes[], vio_texture_arrays[] (BINDLESS-PLAN 4b). */
    b[5] = b[0];
    b[5].binding = 5;
    b[6] = b[0];
    b[6].binding = 6;
    b[7] = b[1];
    b[7].binding = 7;
    b[7].pImmutableSamplers = &vio_vk.bindless_sampler_variants[3];
    b[8] = b[1];
    b[8].binding = 8;
    b[8].pImmutableSamplers = &vio_vk.bindless_sampler_variants[4];
    VkDescriptorBindingFlagsEXT flags[9] = {
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT_EXT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT_EXT, 0, 0, 0, 0,
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT_EXT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT_EXT,
        VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT_EXT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT_EXT, 0, 0 };
    VkDescriptorSetLayoutBindingFlagsCreateInfoEXT bf = {0};
    bf.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO_EXT;
    bf.bindingCount  = 9;
    bf.pBindingFlags = flags;
    VkDescriptorSetLayoutCreateInfo li = {0};
    li.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    li.pNext        = &bf;
    li.flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT_EXT;
    li.bindingCount = 9;
    li.pBindings    = b;
    if (vkCreateDescriptorSetLayout(vio_vk.device, &li, NULL, &vio_vk.bindless_layout) != VK_SUCCESS) {
        vio_vk.bindless_layout = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    VkDescriptorPoolSize ps[2] = { { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 3 * VIO_BINDLESS_MAX }, { VK_DESCRIPTOR_TYPE_SAMPLER, 6 } };
    VkDescriptorPoolCreateInfo pi = {0};
    pi.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    pi.flags         = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT_EXT;
    pi.maxSets       = 1;
    pi.poolSizeCount = 2;
    pi.pPoolSizes    = ps;
    if (vkCreateDescriptorPool(vio_vk.device, &pi, NULL, &vio_vk.bindless_pool) != VK_SUCCESS) {
        vio_vk.bindless_pool = VK_NULL_HANDLE;
        return vio_vk.bindless_layout;
    }
    VkDescriptorSetAllocateInfo ai = {0};
    ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool     = vio_vk.bindless_pool;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts        = &vio_vk.bindless_layout;
    if (vkAllocateDescriptorSets(vio_vk.device, &ai, &vio_vk.bindless_set) != VK_SUCCESS) vio_vk.bindless_set = VK_NULL_HANDLE;
    return vio_vk.bindless_layout;
}

static int vulkan_bindless_set(int slot, void *backend_texture, int kind)
{
    vio_vulkan_texture *t = (vio_vulkan_texture *)backend_texture;
    if (t && kind == VIO_BINDLESS_KIND_CUBE) t = (vio_vulkan_texture *)((vio_cubemap_object *)backend_texture)->vulkan_texture;
    else if (!t && backend_texture) return -1;
    if (backend_texture && !t) return -1;
    /* Released: point the slot at the 1x1 dummy of its kind, so it never names a destroyed view. */
    VkImageView view = t ? t->view : vio_vk3d_dummy_view(kind);
    if (!view || (t && t->depth > 0) || slot < 0 || slot >= VIO_BINDLESS_MAX) return -1;
    if (!vio_vk_bindless_layout() || !vio_vk.bindless_set) return -1;
    VkDescriptorImageInfo ii = {0};
    ii.imageView   = view;
    ii.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet w = {0};
    w.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet          = vio_vk.bindless_set;
    w.dstBinding      = kind == VIO_BINDLESS_KIND_CUBE ? 5u : kind == VIO_BINDLESS_KIND_ARRAY ? 6u : 0u;
    w.dstArrayElement = (uint32_t)slot;
    w.descriptorCount = 1;
    w.descriptorType  = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    w.pImageInfo      = &ii;
    /* UPDATE_AFTER_BIND: legal while earlier frames that bound the set still run. */
    vkUpdateDescriptorSets(vio_vk.device, 1, &w, 0, NULL);
    return 0;
}

static void vulkan_shutdown(void)
{
    /* M1 — handle-based teardown, NOT gated on vio_vk.initialized.
     *
     * vio_vk.initialized is set ONLY at the very end of vio_vulkan_setup_context,
     * so a mid-setup failure (e.g. device/VMA/render-pass/swapchain creation
     * fails) returns -1 with initialized==0 while the instance/surface/device/
     * VMA/render-pass it DID create are still live. php_vio.c then calls
     * backend->shutdown() to unwind — if this early-returned on !initialized,
     * all of those would leak (and the validation layers would flag the leaked
     * VkInstance/VkDevice at process exit). Instead we destroy whatever handles
     * are non-NULL, in the correct reverse-dependency order. Every step below is
     * individually guarded, so this is correct for BOTH a fully-initialized
     * teardown and a partial-setup unwind, and is idempotent (memset at the end
     * + the setup_context memset at the start guarantee NULL handles on a second
     * call). If nothing was ever created this is a no-op. */
    if (!vio_vk.instance && !vio_vk.device) return;

    /* Only touch the device/queues if a device exists. */
    if (vio_vk.device) {
        vulkan_upscale_device_wait();
        vkDeviceWaitIdle(vio_vk.device);
        /* Upscaler providers keep per-device state (DLSS: the NGX instance). */
        vulkan_upscale_device_release();
    }
    vio_vk3d_shutdown();
    vio_vk_depth_mip_shutdown();
    if (vio_vk.capture_buf && vio_vk.vma_allocator) {
        vio_vma_destroy_buffer(vio_vk.vma_allocator, vio_vk.capture_buf, vio_vk.capture_alloc);
        vio_vk.capture_buf = VK_NULL_HANDLE;
    }
    /* the shading-rate image (A18) */
    if (vio_vk.vrs_image_view && vio_vk.device) vkDestroyImageView(vio_vk.device, vio_vk.vrs_image_view, NULL);
    if (vio_vk.vrs_image && vio_vk.vma_allocator) vio_vma_destroy_image(vio_vk.vma_allocator, vio_vk.vrs_image, vio_vk.vrs_image_alloc);
    vio_vk.vrs_image_view = VK_NULL_HANDLE;
    vio_vk.vrs_image = VK_NULL_HANDLE;
    vio_vk.vrs_image_alloc = NULL;
    vio_vk.vrs_image_active = 0;

    /* Sweep any backend textures whose owning PHP object outlived vio_destroy()
     * (the Zend free handlers run during request shutdown, AFTER this). Without
     * this their VkImage/VkImageView/VkSampler would still be alive at
     * vkDestroyDevice — a VUID-vkDestroyDevice-device-05137 validation error.
     * The GPU is already idle, so pass wait=0. The free handlers null their own
     * backend_texture pointers afterwards, but since the device is gone by then
     * GPU objects are gone, so the later vulkan_destroy_texture only frees the
     * heap struct (its release step is a no-op on the now-NULL device).
     * (On a partial-setup unwind these lists are empty — no textures/RTs can
     * have been created before setup completed — but the sweeps are safe.) */
    while (vio_vk.live_textures) {
        vulkan_release_texture_gpu(vio_vk.live_textures, 0);
    }

    /* Sweep any offscreen render targets whose PHP object outlived vio_destroy()
     * for the same reason (see vio_vk.live_render_targets). The device is still
     * alive here, so vulkan_destroy_render_target frees their GPU objects;
     * swap-remove keeps shrinking the list, so destroy index 0 until empty. The
     * later RT free handler then no-ops (device gone) and just frees the cached
     * wrapper struct. */
    while (vio_vk.live_rt_count > 0) {
        vulkan_destroy_render_target(vio_vk.live_render_targets[0]);
    }
    if (vio_vk.live_render_targets) {
        free(vio_vk.live_render_targets);
        vio_vk.live_render_targets = NULL;
        vio_vk.live_rt_count = 0;
        vio_vk.live_rt_capacity = 0;
    }

    /* Sweep any compute pipelines / storage buffers whose PHP object outlived
     * vio_destroy() (their Zend free handlers run at request shutdown, after
     * this). The device + VMA are still alive here, so each destroy frees the
     * real GPU objects; the destroy also unlinks the node, so the loops shrink to
     * empty. The later free handler then no-ops (backend_pipeline/backend_buffer
     * already NULL on the PHP object, or the node already gone). Pipelines first
     * (they own descriptor pools/sets that reference nothing of the buffers, but
     * order does not matter — both are fully fenced and independent). */
    while (vio_vk.live_compute_pipelines) {
        vulkan_release_compute_pipeline_gpu(
            (struct _vio_vulkan_compute_pipeline *)vio_vk.live_compute_pipelines);
    }
    while (vio_vk.live_compute_buffers) {
        vulkan_release_compute_buffer_gpu(
            (struct _vio_vulkan_compute_buffer *)vio_vk.live_compute_buffers);
    }
    vkc_pools_destroy();

    /* Frame resources, swapchain, render passes all require the device. On a
     * partial unwind where device creation failed, these were never created
     * (their handles are NULL) and these calls are guarded no-ops. */
    if (vio_vk.device) {
        destroy_frame_resources();
        cleanup_swapchain();


    }
    if (vio_vk.device) {
        /* Bindless table (the pool frees its set). */
        if (vio_vk.bindless_pool)    { vkDestroyDescriptorPool(vio_vk.device, vio_vk.bindless_pool, NULL); vio_vk.bindless_pool = VK_NULL_HANDLE; }
        if (vio_vk.bindless_layout)  { vkDestroyDescriptorSetLayout(vio_vk.device, vio_vk.bindless_layout, NULL); vio_vk.bindless_layout = VK_NULL_HANDLE; }
        if (vio_vk.bindless_sampler) { vkDestroySampler(vio_vk.device, vio_vk.bindless_sampler, NULL); vio_vk.bindless_sampler = VK_NULL_HANDLE; }
        for (int v = 0; v < 5; v++) {
            if (vio_vk.bindless_sampler_variants[v]) { vkDestroySampler(vio_vk.device, vio_vk.bindless_sampler_variants[v], NULL); vio_vk.bindless_sampler_variants[v] = VK_NULL_HANDLE; }
        }
        vio_vk.bindless_set = VK_NULL_HANDLE;
    }
    if (vio_vk.vma_allocator) { vio_vma_destroy(vio_vk.vma_allocator); vio_vk.vma_allocator = NULL; }
    vulkan_release_rt_pipelines();
    vulkan_release_acceleration_structures();
    if (vio_vk.device && vio_vk.transient_pool)  { vkDestroyCommandPool(vio_vk.device, vio_vk.transient_pool, NULL); vio_vk.transient_pool = VK_NULL_HANDLE; }
    if (vio_vk.device && vio_vk.pipeline_cache) {
        /* Persist the pipeline cache for the next run, then drop it. */
        size_t len = 0;
        if (vkGetPipelineCacheData(vio_vk.device, vio_vk.pipeline_cache, &len, NULL) == VK_SUCCESS && len > 0) {
            void *buf = malloc(len);
            if (buf && vkGetPipelineCacheData(vio_vk.device, vio_vk.pipeline_cache, &len, buf) == VK_SUCCESS) {
                vio_shader_cache_store(vio_vk.pipeline_cache_key, "vkpc", buf, len);
            }
            free(buf);
        }
        vkDestroyPipelineCache(vio_vk.device, vio_vk.pipeline_cache, NULL);
        vio_vk.pipeline_cache = VK_NULL_HANDLE;
    }
    if (vio_vk.device) { vkDestroyDevice(vio_vk.device, NULL); vio_vk.device = VK_NULL_HANDLE; }
    if (vio_vk.surface) { vkDestroySurfaceKHR(vio_vk.instance, vio_vk.surface, NULL); vio_vk.surface = VK_NULL_HANDLE; }

    if (vio_vk.debug_messenger) {
        PFN_vkDestroyDebugUtilsMessengerEXT func =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(vio_vk.instance, "vkDestroyDebugUtilsMessengerEXT");
        if (func) func(vio_vk.instance, vio_vk.debug_messenger, NULL);
    }

    if (vio_vk.instance) vkDestroyInstance(vio_vk.instance, NULL);

    memset(&vk_main_sc, 0, sizeof(vk_main_sc));
    vk_cur_sc = NULL;
    memset(&vio_vk, 0, sizeof(vio_vk));
}

static void *vulkan_create_surface(vio_config *cfg) { (void)cfg; return NULL; }
static void vulkan_destroy_surface(void *s) { (void)s; }

static void vulkan_resize(int width, int height)
{
    (void)width; (void)height;
    vio_vk.swapchain_needs_recreate = 1;
}


/* ── Compute storage buffer (VIO_BUFFER_STORAGE) ──────────────────────
 *
 * The compute primitive's only buffer type. Backs vio_storage_buffer(): an
 * input buffer carries `data` (the packed box floats), an output buffer is
 * sized-and-zeroed for the dispatch to write + read back. Both are HOST_VISIBLE
 * | HOST_COHERENT VkBuffers with STORAGE_BUFFER usage (+ TRANSFER_DST so the
 * initial seed/zero is a valid copy target conceptually; we seed by map, but
 * keeping TRANSFER_SRC/DST makes a future staging path drop-in). Host-coherent
 * means no manual flush/invalidate is needed: the GPU sees the seeded input and
 * the host sees the dispatch's writes once the dispatch fence is signalled.
 *
 * vulkan_create_buffer below also creates vertex and index buffers for the 3D
 * pipeline; uniform buffers stay NULL (shader cbuffers go through the frame
 * ring per draw). */
/* vio_vulkan_compute_buffer: see vio_vulkan.h */

static void *vulkan_create_buffer(vio_buffer_desc *desc)
{
    /* Storage (compute / vertex-stage / indirect arguments), vertex and index
     * buffers. Uniform buffers stay NULL: the 3D pipeline uploads the shader
     * cbuffers per draw into the frame ring (push_cbuffers). */
    if (!desc || (desc->type != VIO_BUFFER_STORAGE && desc->type != VIO_BUFFER_VERTEX && desc->type != VIO_BUFFER_INDEX)) return NULL;
    if (!vio_vk.initialized || !vio_vk.vma_allocator || desc->size == 0) return NULL;

    vio_vulkan_compute_buffer *buf = calloc(1, sizeof(vio_vulkan_compute_buffer));
    if (!buf) return NULL;
    buf->size   = (VkDeviceSize)desc->size;
    buf->stride = desc->stride;

    VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    if (desc->type == VIO_BUFFER_VERTEX)     usage |= VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    else if (desc->type == VIO_BUFFER_INDEX) usage |= VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    else usage |= VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT;
    if (vio_vma_create_buffer(vio_vk.vma_allocator, buf->size, usage,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              &buf->buffer, &buf->allocation) != 0 || !buf->buffer) {
        php_error_docref(NULL, E_WARNING, "Vulkan: storage buffer allocation failed");
        free(buf);
        return NULL;
    }

    /* Seed input buffers with `data`; zero output buffers (NULL data) so a cell
     * that is never written keeps a deterministic 0 rather than garbage. The
     * memory is HOST_VISIBLE|HOST_COHERENT, so a plain memcpy after map is
     * visible to the GPU at submit with no explicit flush. */
    void *mapped = vio_vma_map(vio_vk.vma_allocator, buf->allocation);
    if (mapped) {
        if (desc->data) {
            memcpy(mapped, desc->data, (size_t)buf->size);
        } else {
            memset(mapped, 0, (size_t)buf->size);
        }
        vio_vma_unmap(vio_vk.vma_allocator, buf->allocation);
    } else {
        php_error_docref(NULL, E_WARNING, "Vulkan: storage buffer map (seed) failed");
        vio_vma_destroy_buffer(vio_vk.vma_allocator, buf->buffer, buf->allocation);
        free(buf);
        return NULL;
    }

    /* Link into the live-compute-buffers list (head insert) so vulkan_shutdown
     * can free it before vkDestroyDevice if the PHP object outlives vio_destroy(). */
    buf->prev = NULL;
    buf->next = (vio_vulkan_compute_buffer *)vio_vk.live_compute_buffers;
    if (buf->next) buf->next->prev = buf;
    vio_vk.live_compute_buffers = buf;

    return buf;
}

static void vulkan_update_buffer(void *buf, const void *data, size_t size, size_t offset)
{
    vio_vulkan_compute_buffer *b = (vio_vulkan_compute_buffer *)buf;
    if (!b || !b->buffer || !data || !size || !vio_vk.vma_allocator || offset >= (size_t)b->size) return;
    void *mapped = vio_vma_map(vio_vk.vma_allocator, b->allocation);
    if (!mapped) return;
    size_t room = (size_t)b->size - offset;
    memcpy((char *)mapped + offset, data, size < room ? size : room);
    vio_vma_unmap(vio_vk.vma_allocator, b->allocation);
}

/* Release a storage buffer's GPU object + unlink from the live list, zeroing the
 * handle so this is idempotent. Does NOT free the struct (mirrors
 * vulkan_release_texture_gpu): only the owning PHP VioBuffer's free handler frees
 * the heap struct, so the shutdown sweep and the PHP GC — in either order — never
 * double-free. No-op on a NULL device/allocator (handles already gone). */
static void vulkan_release_compute_buffer_gpu(vio_vulkan_compute_buffer *cb)
{
    if (!cb) return;
    if (cb->prev) cb->prev->next = cb->next;
    else if (vio_vk.live_compute_buffers == cb) vio_vk.live_compute_buffers = cb->next;
    if (cb->next) cb->next->prev = cb->prev;
    cb->prev = cb->next = NULL;

    if (cb->buffer && vio_vk.vma_allocator) {
        vio_vma_destroy_buffer(vio_vk.vma_allocator, cb->buffer, cb->allocation);
    }
    cb->buffer     = VK_NULL_HANDLE;
    cb->allocation = NULL;
}

/* Opaque-handle destroy path (parallel to destroy_texture). Releases GPU objects
 * then frees the struct. Called by the shutdown sweep? NO — the sweep uses
 * vulkan_release_compute_buffer_gpu (no struct free). This is called only when
 * the struct itself should die (the VioBuffer free handler). */
static void vulkan_destroy_buffer(void *buf)
{
    vio_vulkan_compute_buffer *cb = (vio_vulkan_compute_buffer *)buf;
    if (!cb) return;
    vio_vk3d_forget_buffer(cb);
    if (vio_vk.device && cb->buffer) {
        /* Mesh and storage draws of the recording frame, or of a submitted one
         * still in flight, may read it: destroyed once that work is done. */
        vio_vk_retire(VIO_VK_GRAVE_BUFFER, (uint64_t)cb->buffer, cb->allocation);
        cb->buffer = VK_NULL_HANDLE;
        cb->allocation = NULL;
    }
    vulkan_release_compute_buffer_gpu(cb);   /* unlinks it from the live list */
    free(cb);
}

/* VioBuffer free-handler path: free the backend storage buffer behind
 * buf_obj->backend_buffer (mirrors opengl_destroy_buffer_obj). */
static void vulkan_destroy_buffer_obj(void *buf_obj)
{
    vio_buffer_object *bo = (vio_buffer_object *)buf_obj;
    if (!bo || !bo->backend_buffer) return;
    vulkan_destroy_buffer(bo->backend_buffer);
    bo->backend_buffer = NULL;
}

/* ── Transient one-time-submit command helpers ───────────────────────
 *
 * N1/N4 — factored out of vulkan_create_texture's two near-identical upload
 * blocks. vulkan_begin_transient_commands creates a TRANSIENT command pool +
 * primary command buffer and begins it ONE_TIME_SUBMIT; the caller records its
 * (block-specific) barriers/copies; vulkan_submit_transient_commands ends,
 * submits on a transfer fence, BLOCKS until complete, then destroys the fence
 * and pool (which frees the command buffer). Every VkResult is checked (N4) so
 * a host-OOM cannot silently submit a never-begun / never-ended command buffer.
 *
 * On a begin failure the pool (if any) is destroyed and *out_cmd is NULL. On a
 * submit failure the device is drained (best-effort) and the pool destroyed so
 * nothing is leaked. Both return 0 on success, -1 on failure.
 *
 * Used at vio_texture()/vio_font() time, which is OUTSIDE any frame (no
 * swapchain command buffer is recording), so a full queue stall on the fence is
 * acceptable and keeps lifetimes simple — the upload never touches the per-frame
 * command buffer, so there is no cross-frame hazard. */
/* Persistent transient pool + fence (GAP-PLAN 4.4): created on first use,
 * reset per upload / dispatch instead of being created and destroyed every
 * time. Both live until vulkan_shutdown, which destroys them before the
 * device. */
static int vulkan_ensure_transient_pool(void)
{
    if (!vio_vk.device) return -1;
    if (!vio_vk.transient_pool) {
        VkCommandPoolCreateInfo pool_info = {0};
        pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pool_info.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool_info.queueFamilyIndex = vio_vk.graphics_family;
        if (vkCreateCommandPool(vio_vk.device, &pool_info, NULL, &vio_vk.transient_pool) != VK_SUCCESS) {
            vio_vk.transient_pool = VK_NULL_HANDLE;
            php_error_docref(NULL, E_WARNING, "Vulkan: failed to create transient command pool");
            return -1;
        }
    }
    return 0;

}

static int vulkan_begin_transient_commands(VkCommandPool *out_pool, VkCommandBuffer *out_cmd)
{
    *out_pool = VK_NULL_HANDLE;
    *out_cmd  = VK_NULL_HANDLE;
    if (vulkan_ensure_transient_pool() != 0) return -1;

    /* Every previous transient submission was fenced to completion, so the
     * pool's buffers are free to recycle. */
    vkResetCommandPool(vio_vk.device, vio_vk.transient_pool, 0);

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cmd_alloc = {0};
    cmd_alloc.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_alloc.commandPool        = vio_vk.transient_pool;
    cmd_alloc.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_alloc.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(vio_vk.device, &cmd_alloc, &cmd) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to allocate transient command buffer");
        return -1;
    }

    VkCommandBufferBeginInfo begin = {0};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(cmd, &begin) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to begin transient command buffer");
        vkFreeCommandBuffers(vio_vk.device, vio_vk.transient_pool, 1, &cmd);
        return -1;
    }

    *out_pool = vio_vk.transient_pool;
    *out_cmd  = cmd;
    return 0;
}

static int vulkan_submit_transient_commands(VkCommandPool pool, VkCommandBuffer cmd)
{
    int rc = 0;
    (void)pool;   /* always the persistent transient pool */

    if (vkEndCommandBuffer(cmd) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to end transient command buffer");
        vkFreeCommandBuffers(vio_vk.device, vio_vk.transient_pool, 1, &cmd);
        return -1;
    }

    uint64_t value = vio_vk_submit(cmd, VK_NULL_HANDLE, 0, VK_NULL_HANDLE);
    if (!value) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to submit transient commands");
        /* The submit did not take; best-effort drain so the cmd buffer is not in flight. */
        vkDeviceWaitIdle(vio_vk.device);
        rc = -1;
    } else {
        vio_vk_wait_value(value);
    }
    vkFreeCommandBuffers(vio_vk.device, vio_vk.transient_pool, 1, &cmd);
    return rc;
}

int vio_vk_transient_begin(VkCommandBuffer *out_cmd)
{
    VkCommandPool pool;
    return vulkan_begin_transient_commands(&pool, out_cmd);
}

int vio_vk_transient_submit(VkCommandBuffer cmd)
{
    return vulkan_submit_transient_commands(vio_vk.transient_pool, cmd);
}

/* ── Inline ray tracing (VIO_FEATURE_RAY_QUERY) ─────────────────────
 * VK_KHR_acceleration_structure, built synchronously in a transient command
 * buffer: one bottom-level structure per geometry, one top-level structure.
 * Buffers that need device addresses are allocated directly (the VMA allocator
 * is created without the device-address flag). Live structures are listed so
 * vulkan_shutdown can free their GPU objects before the device; a structure
 * PHP frees afterwards only releases its memory. */
typedef struct _vio_vk_as_buf {
    VkBuffer       buf;
    VkDeviceMemory mem;
} vio_vk_as_buf;

typedef struct _vio_vk_as {
    VkAccelerationStructureKHR  tlas;
    vio_vk_as_buf               tlas_buf;
    VkAccelerationStructureKHR *blas;
    vio_vk_as_buf              *blas_buf;
    int                         blas_count;
    /* Kept for vio_acceleration_structure_update (A14): the top level is built
     * with ALLOW_UPDATE, its scratch and instance buffer stay. */
    VkDeviceSize                tlas_size, scratch_size;
    vio_vk_as_buf               tlas_scratch;
    vio_vk_as_buf               instances;      /* host visible, instance_cap records */
    int                         instance_cap, instance_count;
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
    /* Opacity micromaps (SM69-PLAN Phase 4): the micromap a bottom level links
     * (kept as long as the level) and which levels are non-opaque OMM geometry. */
    VkMicromapEXT              *omm;
    vio_vk_as_buf              *omm_buf;
#endif
    int                        *blas_omm;
    int                         dead;
    struct _vio_vk_as          *next, *prev;
} vio_vk_as;

static vio_vk_as *vk_live_as = NULL;

static int vk_as_buffer(VkDeviceSize size, VkBufferUsageFlags usage, int host_visible, vio_vk_as_buf *out)
{
    memset(out, 0, sizeof(*out));
    VkBufferCreateInfo bi = {0};
    bi.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size = size > 0 ? size : 256;
    bi.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vio_vk.device, &bi, NULL, &out->buf) != VK_SUCCESS) return -1;
    VkMemoryRequirements req;
    vkGetBufferMemoryRequirements(vio_vk.device, out->buf, &req);
    VkMemoryAllocateFlagsInfo flags = {0};
    flags.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO;
    flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
    VkMemoryAllocateInfo ai = {0};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.pNext = &flags;
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = find_memory_type(req.memoryTypeBits, host_visible
        ? (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)
        : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (ai.memoryTypeIndex == UINT32_MAX || vkAllocateMemory(vio_vk.device, &ai, NULL, &out->mem) != VK_SUCCESS) {
        vkDestroyBuffer(vio_vk.device, out->buf, NULL);
        out->buf = VK_NULL_HANDLE;
        return -1;
    }
    vkBindBufferMemory(vio_vk.device, out->buf, out->mem, 0);
    return 0;
}

static void vk_as_buffer_free(vio_vk_as_buf *b)
{
    if (b->buf) vkDestroyBuffer(vio_vk.device, b->buf, NULL);
    if (b->mem) vkFreeMemory(vio_vk.device, b->mem, NULL);
    b->buf = VK_NULL_HANDLE;
    b->mem = VK_NULL_HANDLE;
}

static int vk_as_upload(const void *data, size_t size, VkBufferUsageFlags usage, vio_vk_as_buf *out)
{
    if (vk_as_buffer((VkDeviceSize)size, usage, 1, out) != 0) return -1;
    void *p = NULL;
    if (vkMapMemory(vio_vk.device, out->mem, 0, VK_WHOLE_SIZE, 0, &p) != VK_SUCCESS || !p) { vk_as_buffer_free(out); return -1; }
    memcpy(p, data, size);
    vkUnmapMemory(vio_vk.device, out->mem);
    return 0;
}

static VkDeviceAddress vk_buffer_address(VkBuffer buf)
{
    VkBufferDeviceAddressInfo info = {0};
    info.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO;
    info.buffer = buf;
    return ((PFN_vkGetBufferDeviceAddressKHR)vio_vk.fn_get_buffer_address)(vio_vk.device, &info);
}

/* Create the structure object over a fresh buffer of the build's size. */
static int vk_as_create(VkAccelerationStructureTypeKHR type, VkDeviceSize size, VkAccelerationStructureKHR *as, vio_vk_as_buf *buf)
{
    if (vk_as_buffer(size, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, 0, buf) != 0) return -1;
    VkAccelerationStructureCreateInfoKHR ci = {0};
    ci.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR;
    ci.buffer = buf->buf;
    ci.size = size;
    ci.type = type;
    if (((PFN_vkCreateAccelerationStructureKHR)vio_vk.fn_create_as)(vio_vk.device, &ci, NULL, as) != VK_SUCCESS) {
        vk_as_buffer_free(buf);
        return -1;
    }
    return 0;
}

static void vk_as_release_gpu(vio_vk_as *as)
{
    if (!as || as->dead || !vio_vk.device) return;
    PFN_vkDestroyAccelerationStructureKHR destroy = (PFN_vkDestroyAccelerationStructureKHR)vio_vk.fn_destroy_as;
    if (as->tlas && destroy) destroy(vio_vk.device, as->tlas, NULL);
    vk_as_buffer_free(&as->tlas_buf);
    vk_as_buffer_free(&as->tlas_scratch);
    vk_as_buffer_free(&as->instances);
    for (int i = 0; i < as->blas_count; i++) {
        if (as->blas[i] && destroy) destroy(vio_vk.device, as->blas[i], NULL);
        vk_as_buffer_free(&as->blas_buf[i]);
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
        if (as->omm && as->omm[i] && vio_vk.fn_destroy_micromap)
            ((PFN_vkDestroyMicromapEXT)vio_vk.fn_destroy_micromap)(vio_vk.device, as->omm[i], NULL);
        if (as->omm_buf) vk_as_buffer_free(&as->omm_buf[i]);
#endif
    }
    as->dead = 1;
}

static void vk_as_unlink(vio_vk_as *as)
{
    if (as->prev) as->prev->next = as->next; else if (vk_live_as == as) vk_live_as = as->next;
    if (as->next) as->next->prev = as->prev;
    as->next = as->prev = NULL;
}

/* Record the top-level build over `count` instances (A14). Built with
 * ALLOW_UPDATE: refit = 1 (same count and geometries) updates it in place, a
 * rebuild reuses the structure / scratch while they are big enough. The GPU must
 * not be using it (create, or after a drain). */
static int vk_as_record_tlas(VkCommandBuffer cmd, vio_vk_as *as, const vio_as_instance *inst, int count, int refit)
{
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes_fn = (PFN_vkGetAccelerationStructureBuildSizesKHR)vio_vk.fn_get_as_build_sizes;
    PFN_vkCmdBuildAccelerationStructuresKHR build_fn = (PFN_vkCmdBuildAccelerationStructuresKHR)vio_vk.fn_cmd_build_as;
    PFN_vkGetAccelerationStructureDeviceAddressKHR addr_fn = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vio_vk.fn_get_as_address;
    PFN_vkDestroyAccelerationStructureKHR destroy = (PFN_vkDestroyAccelerationStructureKHR)vio_vk.fn_destroy_as;
    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    if (count > as->instance_cap) {
        vk_as_buffer_free(&as->instances);
        as->instance_cap = 0;
        if (vk_as_buffer(sizeof(VkAccelerationStructureInstanceKHR) * (VkDeviceSize)count, input, 1, &as->instances) != 0) return -1;
        as->instance_cap = count;
    }
    VkAccelerationStructureInstanceKHR *ins = NULL;
    if (vkMapMemory(vio_vk.device, as->instances.mem, 0, VK_WHOLE_SIZE, 0, (void **)&ins) != VK_SUCCESS || !ins) return -1;
    for (int i = 0; i < count; i++) {
        const vio_as_instance *src = &inst[i];
        if (src->geometry < 0 || src->geometry >= as->blas_count) { vkUnmapMemory(vio_vk.device, as->instances.mem); return -1; }
        memset(&ins[i], 0, sizeof(ins[i]));
        memcpy(ins[i].transform.matrix, src->transform, sizeof(float) * 12);   /* row-major 3x4 */
        ins[i].instanceCustomIndex = (uint32_t)i;
        ins[i].mask = (uint32_t)(src->mask & 0xFF);
        ins[i].instanceShaderBindingTableRecordOffset = (uint32_t)src->hit_group;
        /* OMM geometry decides per micro-triangle; everything else stays opaque. */
        ins[i].flags = (as->blas_omm && as->blas_omm[src->geometry]) ? 0 : VK_GEOMETRY_INSTANCE_FORCE_OPAQUE_BIT_KHR;
        VkAccelerationStructureDeviceAddressInfoKHR ai = {0};
        ai.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR;
        ai.accelerationStructure = as->blas[src->geometry];
        ins[i].accelerationStructureReference = addr_fn(vio_vk.device, &ai);
    }
    vkUnmapMemory(vio_vk.device, as->instances.mem);

    VkAccelerationStructureGeometryKHR gm = {0};
    gm.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
    gm.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
    gm.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    gm.geometry.instances.arrayOfPointers = VK_FALSE;
    gm.geometry.instances.data.deviceAddress = vk_buffer_address(as->instances.buf);
    VkAccelerationStructureBuildGeometryInfoKHR bg = {0};
    bg.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
    bg.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
    bg.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR | VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
    bg.mode = refit ? VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR : VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    bg.geometryCount = 1;
    bg.pGeometries = &gm;
    uint32_t n = (uint32_t)count;
    VkAccelerationStructureBuildSizesInfoKHR sz = {0};
    sz.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
    sizes_fn(vio_vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bg, &n, &sz);
    VkDeviceSize scratch = refit ? sz.updateScratchSize : sz.buildScratchSize;
    if (refit && !as->tlas) return -1;
    if (!refit && (!as->tlas || sz.accelerationStructureSize > as->tlas_size)) {
        VkAccelerationStructureKHR old = as->tlas;
        if (old && destroy) destroy(vio_vk.device, old, NULL);
        vk_as_buffer_free(&as->tlas_buf);
        as->tlas = VK_NULL_HANDLE;
        as->tlas_size = 0;
        if (vk_as_create(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, sz.accelerationStructureSize, &as->tlas, &as->tlas_buf) != 0) {
            if (old && vio_vk.bound_accel == (uint64_t)old) vio_vk.bound_accel = 0;
            return -1;
        }
        as->tlas_size = sz.accelerationStructureSize;
        /* A bound structure keeps its binding across the new handle. */
        if (old && vio_vk.bound_accel == (uint64_t)old) vio_vk.bound_accel = (uint64_t)as->tlas;
    }
    if (!as->tlas_scratch.buf || scratch > as->scratch_size) {
        vk_as_buffer_free(&as->tlas_scratch);
        as->scratch_size = 0;
        if (vk_as_buffer(scratch, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, &as->tlas_scratch) != 0) return -1;
        as->scratch_size = scratch;
    }
    bg.dstAccelerationStructure = as->tlas;
    if (refit) bg.srcAccelerationStructure = as->tlas;
    bg.scratchData.deviceAddress = vk_buffer_address(as->tlas_scratch.buf);
    VkAccelerationStructureBuildRangeInfoKHR range = { n, 0, 0, 0 };
    const VkAccelerationStructureBuildRangeInfoKHR *ranges[1] = { &range };
    build_fn(cmd, 1, &bg, ranges);
    as->instance_count = count;
    return 0;
}

static void *vulkan_create_acceleration_structure(const vio_as_desc *desc)
{
    if (!desc || desc->geometry_count < 1 || desc->instance_count < 1 || !vio_vk.ray_query_supported) return NULL;
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes_fn = (PFN_vkGetAccelerationStructureBuildSizesKHR)vio_vk.fn_get_as_build_sizes;
    PFN_vkCmdBuildAccelerationStructuresKHR build_fn = (PFN_vkCmdBuildAccelerationStructuresKHR)vio_vk.fn_cmd_build_as;
    PFN_vkGetAccelerationStructureDeviceAddressKHR addr_fn = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vio_vk.fn_get_as_address;
    vio_vk_as *as = calloc(1, sizeof(vio_vk_as));
    int temps_cap = desc->geometry_count * 7 + 4, temps_n = 0;
    vio_vk_as_buf *temps = calloc((size_t)temps_cap, sizeof(vio_vk_as_buf));
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (!as || !temps) goto fail;
    as->blas = calloc((size_t)desc->geometry_count, sizeof(VkAccelerationStructureKHR));
    as->blas_buf = calloc((size_t)desc->geometry_count, sizeof(vio_vk_as_buf));
    as->blas_omm = calloc((size_t)desc->geometry_count, sizeof(int));
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
    as->omm = calloc((size_t)desc->geometry_count, sizeof(VkMicromapEXT));
    as->omm_buf = calloc((size_t)desc->geometry_count, sizeof(vio_vk_as_buf));
    if (!as->omm || !as->omm_buf) goto fail;
#endif
    if (!as->blas || !as->blas_buf || !as->blas_omm) goto fail;
    if (vulkan_begin_transient_commands(&pool, &cmd) != 0) goto fail;

    const VkBufferUsageFlags input = VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    for (int g = 0; g < desc->geometry_count; g++) {
        const vio_as_geometry *geo = &desc->geometries[g];
        vio_vk_as_buf *vb = &temps[temps_n++];
        if (vk_as_upload(geo->positions, (size_t)geo->vertex_count * 12, input, vb) != 0) goto fail_cmd;
        VkAccelerationStructureGeometryKHR gm = {0};
        gm.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR;
        gm.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
        gm.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        gm.geometry.triangles.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
        gm.geometry.triangles.vertexFormat = VK_FORMAT_R32G32B32_SFLOAT;
        gm.geometry.triangles.vertexData.deviceAddress = vk_buffer_address(vb->buf);
        gm.geometry.triangles.vertexStride = 12;
        gm.geometry.triangles.maxVertex = (uint32_t)(geo->vertex_count - 1);
        uint32_t prims;
        if (geo->indices && geo->index_count >= 3) {
            vio_vk_as_buf *ib = &temps[temps_n++];
            if (vk_as_upload(geo->indices, (size_t)geo->index_count * 4, input, ib) != 0) goto fail_cmd;
            gm.geometry.triangles.indexType = VK_INDEX_TYPE_UINT32;
            gm.geometry.triangles.indexData.deviceAddress = vk_buffer_address(ib->buf);
            prims = (uint32_t)geo->index_count / 3;
        } else {
            gm.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
            prims = (uint32_t)geo->vertex_count / 3;
        }
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
        /* One micromap entry per triangle (index buffer 0..n-1), built first; the
         * triangles link it through pNext and the geometry turns non-opaque. */
        VkMicromapUsageEXT omm_usage;
        VkAccelerationStructureTrianglesOpacityMicromapEXT omm_link;
        if (geo->omm_format && geo->omm_data && geo->omm_count > 0 && vio_vk.omm_supported) {
            size_t n = (size_t)geo->omm_count;
            VkOpacityMicromapFormatEXT fmt = geo->omm_format == 4 ? VK_OPACITY_MICROMAP_FORMAT_4_STATE_EXT : VK_OPACITY_MICROMAP_FORMAT_2_STATE_EXT;
            VkMicromapTriangleEXT *tri = calloc(n, sizeof(*tri));
            uint32_t *ommi = calloc(n, sizeof(uint32_t));
            if (!tri || !ommi) { free(tri); free(ommi); goto fail_cmd; }
            for (size_t k = 0; k < n; k++) {
                tri[k].dataOffset = (uint32_t)(k * (size_t)geo->omm_bytes);
                tri[k].subdivisionLevel = (uint16_t)geo->omm_subdivision;
                tri[k].format = (uint16_t)fmt;
                ommi[k] = (uint32_t)k;
            }
            const VkBufferUsageFlags minput = VK_BUFFER_USAGE_MICROMAP_BUILD_INPUT_READ_ONLY_BIT_EXT;
            vio_vk_as_buf *odata = &temps[temps_n++], *otri = &temps[temps_n++], *oidx = &temps[temps_n++];
            int up = vk_as_upload(geo->omm_data, n * (size_t)geo->omm_bytes, minput, odata) == 0
                  && vk_as_upload(tri, n * sizeof(*tri), minput, otri) == 0
                  && vk_as_upload(ommi, n * sizeof(uint32_t), input, oidx) == 0;
            free(tri); free(ommi);
            if (!up) goto fail_cmd;
            omm_usage.count = (uint32_t)n;
            omm_usage.subdivisionLevel = (uint32_t)geo->omm_subdivision;
            omm_usage.format = (uint32_t)fmt;
            VkMicromapBuildInfoEXT mb = {0};
            mb.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_INFO_EXT;
            mb.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
            mb.flags = VK_BUILD_MICROMAP_PREFER_FAST_TRACE_BIT_EXT;
            mb.mode = VK_BUILD_MICROMAP_MODE_BUILD_EXT;
            mb.usageCountsCount = 1;
            mb.pUsageCounts = &omm_usage;
            mb.data.deviceAddress = vk_buffer_address(odata->buf);
            mb.triangleArray.deviceAddress = vk_buffer_address(otri->buf);
            mb.triangleArrayStride = sizeof(VkMicromapTriangleEXT);
            VkMicromapBuildSizesInfoEXT msz = {0};
            msz.sType = VK_STRUCTURE_TYPE_MICROMAP_BUILD_SIZES_INFO_EXT;
            ((PFN_vkGetMicromapBuildSizesEXT)vio_vk.fn_get_micromap_sizes)(vio_vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &mb, &msz);
            if (vk_as_buffer(msz.micromapSize, VK_BUFFER_USAGE_MICROMAP_STORAGE_BIT_EXT, 0, &as->omm_buf[g]) != 0) goto fail_cmd;
            VkMicromapCreateInfoEXT mci = {0};
            mci.sType = VK_STRUCTURE_TYPE_MICROMAP_CREATE_INFO_EXT;
            mci.buffer = as->omm_buf[g].buf;
            mci.size = msz.micromapSize;
            mci.type = VK_MICROMAP_TYPE_OPACITY_MICROMAP_EXT;
            if (((PFN_vkCreateMicromapEXT)vio_vk.fn_create_micromap)(vio_vk.device, &mci, NULL, &as->omm[g]) != VK_SUCCESS) goto fail_cmd;
            vio_vk_as_buf *oscratch = &temps[temps_n++];
            if (vk_as_buffer(msz.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, oscratch) != 0) goto fail_cmd;
            mb.dstMicromap = as->omm[g];
            mb.scratchData.deviceAddress = vk_buffer_address(oscratch->buf);
            ((PFN_vkCmdBuildMicromapsEXT)vio_vk.fn_cmd_build_micromaps)(cmd, 1, &mb);
            /* the bottom-level build reads the finished micromap (micromap stages are sync2 only) */
            VkMemoryBarrier2 mbar = {0};
            mbar.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2;
            mbar.srcStageMask = VK_PIPELINE_STAGE_2_MICROMAP_BUILD_BIT_EXT;
            mbar.srcAccessMask = VK_ACCESS_2_MICROMAP_WRITE_BIT_EXT;
            mbar.dstStageMask = VK_PIPELINE_STAGE_2_ACCELERATION_STRUCTURE_BUILD_BIT_KHR;
            mbar.dstAccessMask = VK_ACCESS_2_MICROMAP_READ_BIT_EXT;
            VkDependencyInfo dep = {0};
            dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
            dep.memoryBarrierCount = 1;
            dep.pMemoryBarriers = &mbar;
            vkCmdPipelineBarrier2(cmd, &dep);

            memset(&omm_link, 0, sizeof(omm_link));
            omm_link.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_TRIANGLES_OPACITY_MICROMAP_EXT;
            omm_link.indexType = VK_INDEX_TYPE_UINT32;
            omm_link.indexBuffer.deviceAddress = vk_buffer_address(oidx->buf);
            omm_link.indexStride = sizeof(uint32_t);
            omm_link.baseTriangle = 0;
            omm_link.usageCountsCount = 1;
            omm_link.pUsageCounts = &omm_usage;
            omm_link.micromap = as->omm[g];
            gm.geometry.triangles.pNext = &omm_link;
            gm.flags = 0;
            as->blas_omm[g] = 1;
        }
#endif
        VkAccelerationStructureBuildGeometryInfoKHR bg = {0};
        bg.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR;
        bg.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        bg.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        bg.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        bg.geometryCount = 1;
        bg.pGeometries = &gm;
        VkAccelerationStructureBuildSizesInfoKHR sz = {0};
        sz.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR;
        sizes_fn(vio_vk.device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &bg, &prims, &sz);
        if (vk_as_create(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, sz.accelerationStructureSize,
                         &as->blas[g], &as->blas_buf[g]) != 0) goto fail_cmd;
        as->blas_count = g + 1;
        vio_vk_as_buf *scratch = &temps[temps_n++];
        if (vk_as_buffer(sz.buildScratchSize, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, 0, scratch) != 0) goto fail_cmd;
        bg.dstAccelerationStructure = as->blas[g];
        bg.scratchData.deviceAddress = vk_buffer_address(scratch->buf);
        VkAccelerationStructureBuildRangeInfoKHR range = { prims, 0, 0, 0 };
        const VkAccelerationStructureBuildRangeInfoKHR *ranges[1] = { &range };
        build_fn(cmd, 1, &bg, ranges);
    }
    /* The top level reads the finished bottom levels. */
    {
        VkMemoryBarrier mb = {0};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    if (vk_as_record_tlas(cmd, as, desc->instances, desc->instance_count, 0) != 0) goto fail_cmd;
    /* Shaders of later submissions read the structure. */
    {
        VkMemoryBarrier mb = {0};
        mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    }
    if (vulkan_submit_transient_commands(pool, cmd) != 0) { cmd = VK_NULL_HANDLE; goto fail; }
    for (int i = 0; i < temps_n; i++) vk_as_buffer_free(&temps[i]);
    free(temps);
    as->next = vk_live_as;
    if (vk_live_as) vk_live_as->prev = as;
    vk_live_as = as;
    return as;

fail_cmd:
    if (cmd) {
        vkEndCommandBuffer(cmd);
        vkFreeCommandBuffers(vio_vk.device, vio_vk.transient_pool, 1, &cmd);
    }
fail:
    php_error_docref(NULL, E_WARNING, "Vulkan: acceleration structure build failed");
    if (temps) { for (int i = 0; i < temps_n; i++) vk_as_buffer_free(&temps[i]); free(temps); }
    if (as) {
        vk_as_release_gpu(as);
        free(as->blas);
        free(as->blas_buf);
        free(as->blas_omm);
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
        free(as->omm);
        free(as->omm_buf);
#endif
        free(as);
    }
    return NULL;
}

static int vulkan_update_acceleration_structure(void *ptr, const vio_as_instance *inst, int count, int refit)
{
    vio_vk_as *as = (vio_vk_as *)ptr;
    if (!as || as->dead || !inst || count < 1 || !vio_vk.device || vio_vk.in_frame) return -1;
    if (refit && count != as->instance_count) return -1;
    /* Frames in flight may still read the structure and its instance buffer. */
    vkDeviceWaitIdle(vio_vk.device);
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vulkan_begin_transient_commands(&pool, &cmd) != 0) return -1;
    if (vk_as_record_tlas(cmd, as, inst, count, refit) != 0) {
        vkEndCommandBuffer(cmd);
        vkFreeCommandBuffers(vio_vk.device, vio_vk.transient_pool, 1, &cmd);
        return -1;
    }
    VkMemoryBarrier mb = {0};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR,
                         VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    return vulkan_submit_transient_commands(pool, cmd) == 0 ? 0 : -1;
}

static void vulkan_destroy_acceleration_structure(void *ptr)
{
    vio_vk_as *as = (vio_vk_as *)ptr;
    if (!as) return;
    if (!as->dead) {
        if (vio_vk.bound_accel == (uint64_t)as->tlas) vio_vk.bound_accel = 0;
        /* A frame in flight may still read it: drain first (rare). */
        if (vio_vk.device) vkDeviceWaitIdle(vio_vk.device);
        vk_as_release_gpu(as);
        vk_as_unlink(as);
    }
    free(as->blas);
    free(as->blas_buf);
    free(as->blas_omm);
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
    free(as->omm);
    free(as->omm_buf);
#endif
    free(as);
}

static void vulkan_bind_acceleration_structure(void *ptr, int binding)
{
    vio_vk_as *as = (vio_vk_as *)ptr;
    vio_vk.bound_accel = (as && !as->dead) ? (uint64_t)as->tlas : 0;
    vio_vk.bound_accel_binding = binding;
}

/* vulkan_shutdown: GPU objects of every live structure go before the device. */
static void vulkan_release_acceleration_structures(void)
{
    while (vk_live_as) {
        vio_vk_as *as = vk_live_as;
        vk_as_release_gpu(as);
        vk_as_unlink(as);
    }
    vio_vk.bound_accel = 0;
}

/* ── Ray tracing pipeline (VIO_FEATURE_RAYTRACING) ──────────────────
 * VK_KHR_ray_tracing_pipeline: groups 0 raygen, 1 miss, 2 triangle hit group
 * (closest hit + optional any hit). The descriptor set 0 layout comes from
 * the stages' own bindings (acceleration structures and storage buffers, see
 * vk_rt_scan); one set per pipeline, rewritten by every (synchronous) trace.
 * The shader binding table is one host-visible buffer, each region aligned to
 * shaderGroupBaseAlignment. */
#define VK_RT_MAX_BINDINGS 16

typedef struct _vio_vk_rtp {
    VkPipeline            pipeline;
    VkPipelineLayout      layout;
    VkDescriptorSetLayout set_layout;
    VkDescriptorPool      pool;
    VkDescriptorSet       set;
    vio_vk_as_buf         sbt;
    VkStridedDeviceAddressRegionKHR rgen, miss, hit, call;
    VkDescriptorSetLayoutBinding bindings[VK_RT_MAX_BINDINGS];
    int                   binding_count;
    int                   used_in_frame;   /* traced into a frame command buffer: drain before freeing */
    int                   dead;
    struct _vio_vk_rtp    *next, *prev;
} vio_vk_rtp;

/* Frame-recorded traces (A13) take their sets from the compute pools and flag
 * themselves like async dispatches (defined with the compute primitive). */
static VkDescriptorSet vkc_alloc_set(int slot, VkDescriptorSetLayout layout);
static int vkc_async_open;

static vio_vk_rtp *vk_live_rtp = NULL;

/* The set-0 resources one stage declares: OpVariable in StorageBuffer (12)
 * -> storage buffer, in UniformConstant (0) pointing at an
 * OpTypeAccelerationStructureKHR -> acceleration structure. Anything else
 * with a binding is outside the contract (-1). */
static int vk_rt_scan(const uint32_t *spv, size_t bytes, VkShaderStageFlags stage, vio_vk_rtp *rt)
{
    size_t words = bytes / 4;
    if (words < 5 || spv[0] != 0x07230203u) return -1;
    uint32_t bound = spv[3];
    if (bound == 0 || bound > (1u << 22)) return -1;
    int32_t *binding = malloc(sizeof(int32_t) * bound);
    int32_t *set = malloc(sizeof(int32_t) * bound);
    uint32_t *ptr_type = calloc(bound, sizeof(uint32_t));
    unsigned char *is_as = calloc(bound, 1);
    unsigned char *is_img = calloc(bound, 1);   /* OpTypeSampledImage: a combined sampler (A13) */
    if (!binding || !set || !ptr_type || !is_as || !is_img) {
        free(binding); free(set); free(ptr_type); free(is_as); free(is_img);
        return -1;
    }
    for (uint32_t i = 0; i < bound; i++) { binding[i] = -1; set[i] = 0; }
    /* Pass 1: decorations and types. */
    for (size_t i = 5; i < words;) {
        uint32_t op = spv[i] & 0xFFFF, n = spv[i] >> 16;
        if (n == 0 || i + n > words) break;
        if (op == 71 && n >= 4 && spv[i + 1] < bound) {                 /* OpDecorate */
            if (spv[i + 2] == 33) binding[spv[i + 1]] = (int32_t)spv[i + 3];
            if (spv[i + 2] == 34) set[spv[i + 1]] = (int32_t)spv[i + 3];
        } else if (op == 32 && n >= 4 && spv[i + 1] < bound) {          /* OpTypePointer */
            ptr_type[spv[i + 1]] = spv[i + 3];
        } else if (op == 5341 && n >= 2 && spv[i + 1] < bound) {        /* OpTypeAccelerationStructureKHR */
            is_as[spv[i + 1]] = 1;
        } else if (op == 27 && n >= 2 && spv[i + 1] < bound) {          /* OpTypeSampledImage */
            is_img[spv[i + 1]] = 1;
        }
        i += n;
    }
    int rc = 0;
    /* Pass 2: variables. */
    for (size_t i = 5; i < words; i += (spv[i] >> 16)) {
        uint32_t op = spv[i] & 0xFFFF, n = spv[i] >> 16;
        if (n == 0 || i + n > words) break;
        if (op != 59 || n < 4 || spv[i + 1] >= bound || spv[i + 2] >= bound) continue;   /* OpVariable */
        uint32_t id = spv[i + 2], cls = spv[i + 3];
        if (binding[id] < 0) continue;
        VkDescriptorType type;
        uint32_t pointee = ptr_type[spv[i + 1]];
        if (cls == 12) type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        else if (cls == 0 && pointee < bound && is_as[pointee]) type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        else if (cls == 0 && pointee < bound && is_img[pointee]) type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        else { rc = -1; continue; }
        if (set[id] != 0) { rc = -1; continue; }
        int k;
        for (k = 0; k < rt->binding_count; k++) if (rt->bindings[k].binding == (uint32_t)binding[id]) break;
        if (k == rt->binding_count) {
            if (k >= VK_RT_MAX_BINDINGS) { rc = -1; continue; }
            memset(&rt->bindings[k], 0, sizeof(rt->bindings[k]));
            rt->bindings[k].binding = (uint32_t)binding[id];
            rt->bindings[k].descriptorType = type;
            rt->bindings[k].descriptorCount = 1;
            rt->binding_count++;
        } else if (rt->bindings[k].descriptorType != type) {
            rc = -1;
        }
        rt->bindings[k].stageFlags |= stage;
    }
    free(binding); free(set); free(ptr_type); free(is_as); free(is_img);
    return rc;
}

static void vk_rt_release_gpu(vio_vk_rtp *rt)
{
    if (!rt || rt->dead || !vio_vk.device) return;
    if (rt->pipeline) vkDestroyPipeline(vio_vk.device, rt->pipeline, NULL);
    if (rt->layout) vkDestroyPipelineLayout(vio_vk.device, rt->layout, NULL);
    if (rt->pool) vkDestroyDescriptorPool(vio_vk.device, rt->pool, NULL);
    if (rt->set_layout) vkDestroyDescriptorSetLayout(vio_vk.device, rt->set_layout, NULL);
    vk_as_buffer_free(&rt->sbt);
    rt->dead = 1;
}

static void vk_rt_unlink(vio_vk_rtp *rt)
{
    if (rt->prev) rt->prev->next = rt->next; else if (vk_live_rtp == rt) vk_live_rtp = rt->next;
    if (rt->next) rt->next->prev = rt->prev;
    rt->next = rt->prev = NULL;
}

static VkDeviceSize vk_align_up(VkDeviceSize v, VkDeviceSize a) { return (v + a - 1) / a * a; }

/* One stage of the pipeline: scan its bindings, make the module. Its index in si[], or -1. */
static int vk_rt_add_stage(vio_vk_rtp *rt, const uint32_t *spv, size_t size, VkShaderStageFlagBits stage, const char *label,
                           VkShaderModule *mods, VkPipelineShaderStageCreateInfo *si, uint32_t *count)
{
    if (vk_rt_scan(spv, size, stage, rt) != 0) {
        php_error_docref(NULL, E_WARNING, "Vulkan: ray tracing %s stage: only acceleration structures, storage buffers "
                         "and sampler2D in set 0 are supported (at most %d bindings)", label, VK_RT_MAX_BINDINGS);
        return -1;
    }
    VkShaderModuleCreateInfo mi = {0};
    mi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    mi.codeSize = size;
    mi.pCode = spv;
    if (vkCreateShaderModule(vio_vk.device, &mi, NULL, &mods[*count]) != VK_SUCCESS) return -1;
    memset(&si[*count], 0, sizeof(si[0]));
    si[*count].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    si[*count].stage = stage;
    si[*count].module = mods[*count];
    si[*count].pName = "main";
    return (int)(*count)++;
}

static void *vulkan_create_rt_pipeline(const vio_rt_pipeline_desc *desc)
{
    if (!desc || !vio_vk.device || !vio_vk.rt_pipeline_supported) return NULL;
    if (desc->miss_count < 1 || desc->hit_count < 1) return NULL;
    vio_vk_rtp *rt = calloc(1, sizeof(vio_vk_rtp));
    if (!rt) return NULL;
    enum { MAX_STAGES = 1 + 4 * VIO_RT_MAX_GROUPS, MAX_GROUPS = 1 + 3 * VIO_RT_MAX_GROUPS };
    VkShaderModule mods[MAX_STAGES];
    VkPipelineShaderStageCreateInfo si[MAX_STAGES];
    VkRayTracingShaderGroupCreateInfoKHR groups[MAX_GROUPS];
    const vio_rt_group_src *group_src[MAX_GROUPS];
    unsigned char *handles = NULL;
    uint32_t stage_count = 0, group_count = 0;
    memset(mods, 0, sizeof(mods));
    memset(groups, 0, sizeof(groups));
    for (int g = 0; g < MAX_GROUPS; g++) {
        groups[g].sType = VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
        groups[g].generalShader = VK_SHADER_UNUSED_KHR;
        groups[g].closestHitShader = VK_SHADER_UNUSED_KHR;
        groups[g].anyHitShader = VK_SHADER_UNUSED_KHR;
        groups[g].intersectionShader = VK_SHADER_UNUSED_KHR;
    }
    /* Groups in table order: raygen, miss shaders, hit groups, callables. */
    {
        int s = vk_rt_add_stage(rt, desc->raygen.spirv[0], desc->raygen.spirv_size[0], VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                                "raygen", mods, si, &stage_count);
        if (s < 0) goto fail;
        groups[group_count].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        groups[group_count].generalShader = (uint32_t)s;
        group_src[group_count++] = &desc->raygen;
    }
    for (int k = 0; k < desc->miss_count; k++) {
        int s = vk_rt_add_stage(rt, desc->miss[k].spirv[0], desc->miss[k].spirv_size[0], VK_SHADER_STAGE_MISS_BIT_KHR,
                                "miss", mods, si, &stage_count);
        if (s < 0) goto fail;
        groups[group_count].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        groups[group_count].generalShader = (uint32_t)s;
        group_src[group_count++] = &desc->miss[k];
    }
    for (int k = 0; k < desc->hit_count; k++) {
        int c = vk_rt_add_stage(rt, desc->hit[k].spirv[0], desc->hit[k].spirv_size[0], VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR,
                                "closest hit", mods, si, &stage_count);
        if (c < 0) goto fail;
        int a = -2;
        if (desc->hit[k].spirv[1]) {
            a = vk_rt_add_stage(rt, desc->hit[k].spirv[1], desc->hit[k].spirv_size[1], VK_SHADER_STAGE_ANY_HIT_BIT_KHR,
                                "any hit", mods, si, &stage_count);
            if (a < 0) goto fail;
        }
        groups[group_count].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
        groups[group_count].closestHitShader = (uint32_t)c;
        groups[group_count].anyHitShader = a >= 0 ? (uint32_t)a : VK_SHADER_UNUSED_KHR;
        group_src[group_count++] = &desc->hit[k];
    }
    for (int k = 0; k < desc->callable_count; k++) {
        int s = vk_rt_add_stage(rt, desc->callable[k].spirv[0], desc->callable[k].spirv_size[0], VK_SHADER_STAGE_CALLABLE_BIT_KHR,
                                "callable", mods, si, &stage_count);
        if (s < 0) goto fail;
        groups[group_count].type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        groups[group_count].generalShader = (uint32_t)s;
        group_src[group_count++] = &desc->callable[k];
    }

    VkDescriptorSetLayoutCreateInfo dl = {0};
    dl.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dl.bindingCount = (uint32_t)rt->binding_count;
    dl.pBindings = rt->bindings;
    if (vkCreateDescriptorSetLayout(vio_vk.device, &dl, NULL, &rt->set_layout) != VK_SUCCESS) goto fail;
    VkPipelineLayoutCreateInfo pl = {0};
    pl.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &rt->set_layout;
    if (vkCreatePipelineLayout(vio_vk.device, &pl, NULL, &rt->layout) != VK_SUCCESS) goto fail;
    if (rt->binding_count > 0) {
        VkDescriptorPoolSize ps[3];
        uint32_t psn = 0, n_sb = 0, n_as = 0, n_img = 0;
        for (int k = 0; k < rt->binding_count; k++) {
            if (rt->bindings[k].descriptorType == VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) n_sb++;
            else if (rt->bindings[k].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) n_img++;
            else n_as++;
        }
        if (n_sb) { ps[psn].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; ps[psn].descriptorCount = n_sb; psn++; }
        if (n_as) { ps[psn].type = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR; ps[psn].descriptorCount = n_as; psn++; }
        if (n_img) { ps[psn].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; ps[psn].descriptorCount = n_img; psn++; }
        VkDescriptorPoolCreateInfo pi = {0};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = 1;
        pi.poolSizeCount = psn;
        pi.pPoolSizes = ps;
        if (vkCreateDescriptorPool(vio_vk.device, &pi, NULL, &rt->pool) != VK_SUCCESS) goto fail;
        VkDescriptorSetAllocateInfo ai = {0};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = rt->pool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &rt->set_layout;
        if (vkAllocateDescriptorSets(vio_vk.device, &ai, &rt->set) != VK_SUCCESS) goto fail;
    }

    VkRayTracingPipelineCreateInfoKHR ci = {0};
    ci.sType = VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR;
    ci.stageCount = stage_count;
    ci.pStages = si;
    ci.groupCount = group_count;
    ci.pGroups = groups;
    ci.maxPipelineRayRecursionDepth = (uint32_t)desc->max_recursion < vio_vk.rt_max_recursion
                                    ? (uint32_t)desc->max_recursion : vio_vk.rt_max_recursion;
    ci.layout = rt->layout;
#ifdef VK_EXT_OPACITY_MICROMAP_EXTENSION_NAME
    /* a pipeline that may trace OMM geometry says so (SM69-PLAN Phase 4) */
    if (vio_vk.omm_supported) ci.flags |= VK_PIPELINE_CREATE_RAY_TRACING_OPACITY_MICROMAP_BIT_EXT;
#endif
    VkResult vr = ((PFN_vkCreateRayTracingPipelinesKHR)vio_vk.fn_create_rt_pipelines)(
        vio_vk.device, VK_NULL_HANDLE, vio_vk.pipeline_cache, 1, &ci, NULL, &rt->pipeline);
    if (vr != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: vkCreateRayTracingPipelinesKHR failed (VkResult %d)", vr);
        rt->pipeline = VK_NULL_HANDLE;
        goto fail;
    }

    /* Shader binding table: raygen | miss | hit | callable regions, each aligned to
     * shaderGroupBaseAlignment; a record is the handle plus the group's shader
     * record data (shaderRecordEXT, A13), padded to shaderGroupHandleAlignment. */
    uint32_t hs = vio_vk.rt_handle_size;
    VkDeviceSize ba = vio_vk.rt_base_alignment;
    VkDeviceSize rec = vk_align_up(hs + (VkDeviceSize)desc->record_size, vio_vk.rt_handle_alignment);
    VkDeviceSize off_miss = vk_align_up(rec, ba);
    VkDeviceSize off_hit = off_miss + vk_align_up(rec * (VkDeviceSize)desc->miss_count, ba);
    VkDeviceSize off_call = off_hit + vk_align_up(rec * (VkDeviceSize)desc->hit_count, ba);
    VkDeviceSize total = off_call + vk_align_up(rec * (VkDeviceSize)(desc->callable_count > 0 ? desc->callable_count : 1), ba);
    handles = malloc((size_t)group_count * hs);
    if (!handles || ((PFN_vkGetRayTracingShaderGroupHandlesKHR)vio_vk.fn_get_rt_group_handles)(
            vio_vk.device, rt->pipeline, 0, group_count, (size_t)group_count * hs, handles) != VK_SUCCESS) goto fail;
    if (vk_as_buffer(total + ba, VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR, 1, &rt->sbt) != 0) goto fail;
    VkDeviceAddress base = vk_buffer_address(rt->sbt.buf);
    VkDeviceAddress aligned = (VkDeviceAddress)vk_align_up(base, ba);
    unsigned char *map = NULL;
    if (vkMapMemory(vio_vk.device, rt->sbt.mem, 0, VK_WHOLE_SIZE, 0, (void **)&map) != VK_SUCCESS || !map) goto fail;
    unsigned char *at = map + (aligned - base);
    memset(at, 0, (size_t)total);
    for (uint32_t g = 0; g < group_count; g++) {
        VkDeviceSize o;
        if (g == 0) o = 0;
        else if (g <= (uint32_t)desc->miss_count) o = off_miss + (g - 1) * rec;
        else if (g <= (uint32_t)(desc->miss_count + desc->hit_count)) o = off_hit + (g - 1 - desc->miss_count) * rec;
        else o = off_call + (g - 1 - desc->miss_count - desc->hit_count) * rec;
        memcpy(at + o, handles + (size_t)g * hs, hs);
        if (desc->record_size > 0) memcpy(at + o + hs, group_src[g]->record, (size_t)desc->record_size);
    }
    vkUnmapMemory(vio_vk.device, rt->sbt.mem);
    free(handles);
    handles = NULL;
    rt->rgen.deviceAddress = aligned;
    rt->rgen.stride = rec;          /* raygen: size == stride */
    rt->rgen.size = rec;
    rt->miss.deviceAddress = aligned + off_miss;
    rt->miss.stride = rec;
    rt->miss.size = rec * (VkDeviceSize)desc->miss_count;
    rt->hit.deviceAddress = aligned + off_hit;
    rt->hit.stride = rec;
    rt->hit.size = rec * (VkDeviceSize)desc->hit_count;
    if (desc->callable_count > 0) {
        rt->call.deviceAddress = aligned + off_call;
        rt->call.stride = rec;
        rt->call.size = rec * (VkDeviceSize)desc->callable_count;
    }

    for (uint32_t s = 0; s < stage_count; s++) if (mods[s]) vkDestroyShaderModule(vio_vk.device, mods[s], NULL);
    rt->next = vk_live_rtp;
    if (vk_live_rtp) vk_live_rtp->prev = rt;
    vk_live_rtp = rt;
    return rt;

fail:
    free(handles);
    for (uint32_t s = 0; s < MAX_STAGES; s++) if (mods[s]) vkDestroyShaderModule(vio_vk.device, mods[s], NULL);
    vk_rt_release_gpu(rt);
    free(rt);
    return NULL;
}

static void vulkan_destroy_rt_pipeline(void *ptr)
{
    vio_vk_rtp *rt = (vio_vk_rtp *)ptr;
    if (!rt) return;
    if (!rt->dead) {
        if (rt->used_in_frame && vio_vk.device) {
            /* A trace in a frame command buffer may still be recorded or in flight. */
            if (vio_vk.in_frame) vio_vk_flush_frame();
            else vkDeviceWaitIdle(vio_vk.device);
        }
        vk_rt_release_gpu(rt);
        vk_rt_unlink(rt);
    }
    free(rt);
}

static int vulkan_trace_rays(void *ptr, const vio_rt_buffer_binding *buffers, int count, int w, int h, int d)
{
    vio_vk_rtp *rt = (vio_vk_rtp *)ptr;
    if (!rt || rt->dead || !vio_vk.device) return -1;
    /* Inside a frame (A13) the trace is recorded into the frame command buffer
     * with a set of its own (a recorded command keeps its set's contents). */
    int in_frame = vio_vk.in_frame;
    VkDescriptorSet set = rt->set;
    if (in_frame && rt->binding_count > 0) {
        set = vkc_alloc_set((int)vio_vk.current_frame, rt->set_layout);
        if (!set) return -1;
    }
    VkWriteDescriptorSet wr[VK_RT_MAX_BINDINGS];
    VkDescriptorBufferInfo bi[VK_RT_MAX_BINDINGS];
    VkWriteDescriptorSetAccelerationStructureKHR ai[VK_RT_MAX_BINDINGS];
    VkDescriptorImageInfo ii[VK_RT_MAX_BINDINGS];
    VkAccelerationStructureKHR tlas = (VkAccelerationStructureKHR)(uintptr_t)vio_vk.bound_accel;
    memset(wr, 0, sizeof(wr));
    for (int k = 0; k < rt->binding_count; k++) {
        wr[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        wr[k].dstSet = set;
        wr[k].dstBinding = rt->bindings[k].binding;
        wr[k].descriptorCount = 1;
        wr[k].descriptorType = rt->bindings[k].descriptorType;
        if (rt->bindings[k].descriptorType == VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR) {
            if (!tlas) {
                php_error_docref(NULL, E_WARNING, "vio_trace_rays: no acceleration structure bound (vio_bind_acceleration_structure)");
                return -1;
            }
            memset(&ai[k], 0, sizeof(ai[k]));
            ai[k].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
            ai[k].accelerationStructureCount = 1;
            ai[k].pAccelerationStructures = &tlas;
            wr[k].pNext = &ai[k];
        } else if (rt->bindings[k].descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) {
            vio_vulkan_texture *tex = NULL;
            for (int i = 0; i < count; i++)
                if (buffers[i].kind == VIO_RT_BIND_TEXTURE && (uint32_t)buffers[i].binding == rt->bindings[k].binding)
                    tex = (vio_vulkan_texture *)buffers[i].backend_buffer;
            if (!tex || !tex->view || !tex->sampler) {
                php_error_docref(NULL, E_WARNING, "vio_trace_rays: no texture bound at binding %u (vio_rt_bind_texture)",
                                 rt->bindings[k].binding);
                return -1;
            }
            ii[k].sampler = tex->sampler;
            ii[k].imageView = tex->view;
            ii[k].imageLayout = tex->layout ? (VkImageLayout)tex->layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            wr[k].pImageInfo = &ii[k];
        } else {
            vio_vulkan_compute_buffer *buf = NULL;
            for (int i = 0; i < count; i++)
                if (buffers[i].kind == VIO_RT_BIND_BUFFER && (uint32_t)buffers[i].binding == rt->bindings[k].binding)
                    buf = (vio_vulkan_compute_buffer *)buffers[i].backend_buffer;
            if (!buf || !buf->buffer) {
                php_error_docref(NULL, E_WARNING, "vio_trace_rays: no buffer bound at binding %u (vio_rt_bind_buffer)",
                                 rt->bindings[k].binding);
                return -1;
            }
            bi[k].buffer = buf->buffer;
            bi[k].offset = 0;
            bi[k].range = VK_WHOLE_SIZE;
            wr[k].pBufferInfo = &bi[k];
        }
    }
    if (rt->binding_count > 0) vkUpdateDescriptorSets(vio_vk.device, (uint32_t)rt->binding_count, wr, 0, NULL);

    if (in_frame) {
        VkCommandBuffer fcmd = vio_vk.frames[vio_vk.current_frame].cmd_buf;
        /* No trace inside a render pass: close it, trace, resume with LOAD. */
        int had_pass = vio_vk.in_pass;
        VkViewport vp[16];
        VkRect2D sc[16];
        uint32_t vp_count = vio_vk.cur_vp_count ? vio_vk.cur_vp_count : 1;
        if (vp_count > 16) vp_count = 16;
        memcpy(vp, vio_vk.cur_vp, sizeof(VkViewport) * vp_count);
        memcpy(sc, vio_vk.cur_sc, sizeof(VkRect2D) * vp_count);
        vio_vk_pass_end(fcmd);
        VkMemoryBarrier fb = {0};
        fb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        fb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                           VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
        fb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
        vio_vk_pipeline_barrier(fcmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                             VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, 0, 1, &fb, 0, NULL, 0, NULL);
        vkCmdBindPipeline(fcmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rt->pipeline);
        if (rt->binding_count > 0)
            vkCmdBindDescriptorSets(fcmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rt->layout, 0, 1, &set, 0, NULL);
        ((PFN_vkCmdTraceRaysKHR)vio_vk.fn_cmd_trace_rays)(fcmd, &rt->rgen, &rt->miss, &rt->hit, &rt->call,
                                                           (uint32_t)w, (uint32_t)h, (uint32_t)d);
        fb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        fb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_READ_BIT |
                           VK_ACCESS_INDIRECT_COMMAND_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT;
        vio_vk_pipeline_barrier(fcmd, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                             VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &fb, 0, NULL, 0, NULL);
        if (had_pass) {
            vio_vk_resume_pass(fcmd);
            memcpy(vio_vk.cur_vp, vp, sizeof(VkViewport) * vp_count);
            memcpy(vio_vk.cur_sc, sc, sizeof(VkRect2D) * vp_count);
            vio_vk.cur_vp_count = vp_count;
            vkCmdSetViewport(fcmd, 0, 1, &vp[0]);
            vkCmdSetScissor(fcmd, 0, 1, &sc[0]);
        }
        rt->used_in_frame = 1;
        vkc_async_open = 1;   /* vulkan_read_buffer / compute_wait flush the frame */
        return 0;
    }

    VkCommandPool pool;
    VkCommandBuffer cmd;
    if (vulkan_begin_transient_commands(&pool, &cmd) != 0) return -1;
    /* Earlier compute / host writes to the buffers and the structure build come first. */
    VkMemoryBarrier mb = {0};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    /* HOST_WRITE belongs to the host stage, which ALL_COMMANDS does not cover. */
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT | VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR, 0, 1, &mb, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rt->pipeline);
    if (rt->binding_count > 0)
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR, rt->layout, 0, 1, &rt->set, 0, NULL);
    ((PFN_vkCmdTraceRaysKHR)vio_vk.fn_cmd_trace_rays)(cmd, &rt->rgen, &rt->miss, &rt->hit, &rt->call,
                                                       (uint32_t)w, (uint32_t)h, (uint32_t)d);
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                         VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    return vulkan_submit_transient_commands(pool, cmd);
}

/* vulkan_shutdown: GPU objects of every live pipeline go before the device. */
static void vulkan_release_rt_pipelines(void)
{
    while (vk_live_rtp) {
        vio_vk_rtp *rt = vk_live_rtp;
        vk_rt_release_gpu(rt);
        vk_rt_unlink(rt);
    }
}

int vio_vk_begin_transient(VkCommandBuffer *out_cmd)
{
    VkCommandPool pool = VK_NULL_HANDLE;
    return vulkan_begin_transient_commands(&pool, out_cmd);
}

int vio_vk_submit_transient(VkCommandBuffer cmd)
{
    return vulkan_submit_transient_commands(vio_vk.transient_pool, cmd);
}

/* ── Texture creation ────────────────────────────────────────────────
 *
 * Uploads happen at vio_texture()/vio_font() time, which is OUTSIDE any frame
 * (no swapchain command buffer is recording). We therefore use a transient
 * one-time-submit command buffer (vulkan_begin/submit_transient_commands above)
 * to record the layout transitions + buffer-to-image copy, submit, and block on
 * a transfer fence before tearing the staging resources down. This keeps the
 * upload entirely off the per-frame command buffer so there is no cross-frame
 * hazard.
 */
static void *vulkan_create_texture(vio_texture_desc *desc)
{
    /* Arrays, block compression, stored chains (Block 10c) and sRGB (vio_vulkan_cube.c). */
    if (desc && (desc->layers > 1 || desc->mip_levels > 1 || desc->format != 0 || desc->srgb)) return vio_vk_create_texture_ex(desc);
    if (!vio_vk.initialized || !vio_vk.device || desc->width <= 0 || desc->height <= 0) {
        return NULL;
    }

    vio_vulkan_texture *tex = calloc(1, sizeof(vio_vulkan_texture));
    if (!tex) return NULL;
    tex->width  = desc->width;
    tex->height = desc->height;
    /* depth == 0 => ordinary 2D texture (unchanged path); > 0 => 3D / volume
     * texture (Fieldtracing SDF). The only differences are the image type, the
     * extent/copy depth and the view type — everything else is identical. */
    const int vdepth = desc->depth > 0 ? desc->depth : 1;
    const int is3d   = desc->depth > 0;
    tex->depth = is3d ? vdepth : 0;
    /* 'mipmaps' => true: full chain, blitted from level 0 after the upload (Block 10b). */
    /* 'storage' => true: a compute storage image as well (vio_compute_bind_image).
     * It lives in GENERAL, which sampling and imageStore both accept. */
    const int storage = desc->storage && !desc->single_channel;
    int levels = 1;
    if (!is3d && desc->mipmaps && !storage) { for (int m = desc->width > desc->height ? desc->width : desc->height; m > 1; m >>= 1) levels++; }
    tex->mip_levels = levels;
    tex->view_type = is3d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    tex->filter = (int)desc->filter;
    tex->wrap = (int)desc->wrap;

    const VkFormat   fmt = desc->single_channel ? VK_FORMAT_R8_UNORM : VK_FORMAT_R8G8B8A8_UNORM;
    const VkDeviceSize img_bytes = (VkDeviceSize)desc->width * (VkDeviceSize)desc->height
                                   * (VkDeviceSize)vdepth * (desc->single_channel ? 1u : 4u);

    /* 1. DEVICE_LOCAL sampled image. */
    VkImageCreateInfo img_info = {0};
    img_info.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    img_info.imageType     = is3d ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    img_info.format        = fmt;
    img_info.extent.width  = (uint32_t)desc->width;
    img_info.extent.height = (uint32_t)desc->height;
    img_info.extent.depth  = (uint32_t)vdepth;
    img_info.mipLevels     = (uint32_t)levels;
    img_info.arrayLayers   = 1;
    img_info.samples       = VK_SAMPLE_COUNT_1_BIT;
    img_info.tiling        = VK_IMAGE_TILING_OPTIMAL;
    img_info.usage         = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                             (levels > 1 ? VK_IMAGE_USAGE_TRANSFER_SRC_BIT : 0) |
                             (storage ? VK_IMAGE_USAGE_STORAGE_BIT : 0);
    img_info.sharingMode   = VK_SHARING_MODE_EXCLUSIVE;
    img_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

    if (vio_vma_create_image(vio_vk.vma_allocator, &img_info,
                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                             &tex->image, &tex->allocation) != 0) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to create texture image (%dx%d)",
                          desc->width, desc->height);
        free(tex);
        return NULL;
    }

    /* 2. Upload pixel data (if any) via a HOST_VISIBLE staging buffer + a
     *    transient one-time-submit command buffer. The pool/cmd/fence boilerplate
     *    and all VkResult checks (N4) live in vulkan_begin/submit_transient_commands
     *    (N1 — was two near-identical ~55-line blocks); only the barrier+copy
     *    recording, which genuinely differs between the data and no-data paths,
     *    stays inline here. Behavior (barriers, layouts, stages) is unchanged. */
    if (desc->data && img_bytes > 0) {
        VkBuffer staging = VK_NULL_HANDLE;
        void    *staging_alloc = NULL;
        if (vio_vma_create_buffer(vio_vk.vma_allocator, img_bytes,
                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  &staging, &staging_alloc) != 0) {
            php_error_docref(NULL, E_WARNING, "Vulkan: failed to create texture staging buffer");
            vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
            free(tex);
            return NULL;
        }

        void *mapped = vio_vma_map(vio_vk.vma_allocator, staging_alloc);
        if (mapped) {
            memcpy(mapped, desc->data, (size_t)img_bytes);
            vio_vma_unmap(vio_vk.vma_allocator, staging_alloc);
        }

        VkCommandPool   up_pool = VK_NULL_HANDLE;
        VkCommandBuffer up_cmd  = VK_NULL_HANDLE;
        if (vulkan_begin_transient_commands(&up_pool, &up_cmd) != 0) {
            vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, staging_alloc);
            vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
            free(tex);
            return NULL;
        }

        /* UNDEFINED -> TRANSFER_DST_OPTIMAL. */
        VkImageMemoryBarrier to_dst = {0};
        to_dst.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_dst.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
        to_dst.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_dst.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_dst.image               = tex->image;
        to_dst.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_dst.subresourceRange.levelCount = 1;
        to_dst.subresourceRange.layerCount = 1;
        to_dst.srcAccessMask       = 0;
        to_dst.dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
        vio_vk_pipeline_barrier(up_cmd,
                             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0, 0, NULL, 0, NULL, 1, &to_dst);

        VkBufferImageCopy copy = {0};
        copy.bufferOffset      = 0;
        copy.bufferRowLength   = 0;   /* tightly packed */
        copy.bufferImageHeight = 0;
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        copy.imageSubresource.layerCount = 1;
        copy.imageExtent.width  = (uint32_t)desc->width;
        copy.imageExtent.height = (uint32_t)desc->height;
        copy.imageExtent.depth  = (uint32_t)vdepth;
        vkCmdCopyBufferToImage(up_cmd, staging, tex->image,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

        /* TRANSFER_DST_OPTIMAL -> SHADER_READ_ONLY_OPTIMAL. */
        VkImageMemoryBarrier to_read = {0};
        to_read.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_read.oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_read.newLayout           = storage ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_read.image               = tex->image;
        to_read.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_read.subresourceRange.levelCount = 1;
        to_read.subresourceRange.layerCount = 1;
        to_read.srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_read.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT | (storage ? VK_ACCESS_SHADER_WRITE_BIT : 0);
        vio_vk_pipeline_barrier(up_cmd,
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                             storage ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, NULL, 0, NULL, 1, &to_read);

        if (vulkan_submit_transient_commands(up_pool, up_cmd) != 0) {
            vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, staging_alloc);
            vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
            free(tex);
            return NULL;
        }
        vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, staging_alloc);
    } else {
        /* No data: still transition UNDEFINED -> SHADER_READ_ONLY so the image
         * is in a samplable layout (sampling it yields garbage, but the layout
         * is valid and the layers stay quiet). */
        VkCommandPool   up_pool = VK_NULL_HANDLE;
        VkCommandBuffer up_cmd  = VK_NULL_HANDLE;
        if (vulkan_begin_transient_commands(&up_pool, &up_cmd) != 0) {
            vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
            free(tex);
            return NULL;
        }

        if (storage) {
            /* Storage images start zeroed (like D3D / Metal). */
            VkImageMemoryBarrier to_gen = {0};
            to_gen.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            to_gen.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
            to_gen.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
            to_gen.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            to_gen.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            to_gen.image               = tex->image;
            to_gen.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            to_gen.subresourceRange.levelCount = 1;
            to_gen.subresourceRange.layerCount = 1;
            to_gen.dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
            vio_vk_pipeline_barrier(up_cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                 0, 0, NULL, 0, NULL, 1, &to_gen);
            VkClearColorValue zero = {{0.0f, 0.0f, 0.0f, 0.0f}};
            VkImageSubresourceRange range = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
            vkCmdClearColorImage(up_cmd, tex->image, VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &range);
            to_gen.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;
            to_gen.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            to_gen.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vio_vk_pipeline_barrier(up_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                                 0, 0, NULL, 0, NULL, 1, &to_gen);
        } else {
        VkImageMemoryBarrier to_read = {0};
        to_read.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        to_read.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
        to_read.newLayout           = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        to_read.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_read.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_read.image               = tex->image;
        to_read.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        to_read.subresourceRange.levelCount = 1;
        to_read.subresourceRange.layerCount = 1;
        to_read.srcAccessMask       = 0;
        to_read.dstAccessMask       = VK_ACCESS_SHADER_READ_BIT;
        vio_vk_pipeline_barrier(up_cmd,
                             VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                             VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                             0, 0, NULL, 0, NULL, 1, &to_read);
        }

        if (vulkan_submit_transient_commands(up_pool, up_cmd) != 0) {
            vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
            free(tex);
            return NULL;
        }
    }

    if (levels > 1) vio_vk_texture_finish_mips(tex);
    if (storage) tex->layout = (int)VK_IMAGE_LAYOUT_GENERAL;

    /* 3. Image view. */
    VkImageViewCreateInfo iv = {0};
    iv.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    iv.image    = tex->image;
    iv.viewType = is3d ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
    iv.format   = fmt;
    if (desc->single_channel) {
        /* R8 glyph atlas → present it to the shared sprite shader as
         * (1,1,1,R): white RGB, coverage in alpha. No separate text shader. */
        iv.components.r = VK_COMPONENT_SWIZZLE_ONE;
        iv.components.g = VK_COMPONENT_SWIZZLE_ONE;
        iv.components.b = VK_COMPONENT_SWIZZLE_ONE;
        iv.components.a = VK_COMPONENT_SWIZZLE_R;
    }
    iv.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    iv.subresourceRange.levelCount = (uint32_t)levels;
    iv.subresourceRange.layerCount = 1;
    if (vkCreateImageView(vio_vk.device, &iv, NULL, &tex->view) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to create texture image view");
        vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
        free(tex);
        return NULL;
    }

    /* 4. Sampler from desc->filter / desc->wrap. */
    VkFilter             vk_filter = (desc->filter == VIO_FILTER_NEAREST)
                                     ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
    VkSamplerAddressMode vk_wrap;
    switch (desc->wrap) {
        case VIO_WRAP_CLAMP:  vk_wrap = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE; break;
        case VIO_WRAP_MIRROR: vk_wrap = VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT; break;
        case VIO_WRAP_REPEAT:
        default:              vk_wrap = VK_SAMPLER_ADDRESS_MODE_REPEAT; break;
    }

    VkSamplerCreateInfo sci = {0};
    sci.sType         = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter     = vk_filter;
    sci.minFilter     = vk_filter;
    sci.mipmapMode    = (levels > 1 && desc->filter != VIO_FILTER_NEAREST) ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU  = vk_wrap;
    sci.addressModeV  = vk_wrap;
    sci.addressModeW  = vk_wrap;
    sci.maxLod        = (float)(levels - 1);
    sci.borderColor   = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    /* Anisotropy only when the device feature was enabled at creation
     * (requesting it otherwise is a validation error) and the base filter is
     * LINEAR; clamped to the device limit. */
    if (desc->anisotropy > 1 && desc->filter != VIO_FILTER_NEAREST && vio_vk.anisotropy_supported) {
        float want = (float)(desc->anisotropy > 16 ? 16 : desc->anisotropy);
        sci.anisotropyEnable = VK_TRUE;
        sci.maxAnisotropy    = want < vio_vk.max_anisotropy ? want : vio_vk.max_anisotropy;
    }
    if (vkCreateSampler(vio_vk.device, &sci, NULL, &tex->sampler) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: failed to create texture sampler");
        vkDestroyImageView(vio_vk.device, tex->view, NULL);
        vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
        free(tex);
        return NULL;
    }

    /* Register in the live-texture list so vulkan_shutdown can sweep it if its
     * owning PHP object outlives vio_destroy(). */
    tex->prev = NULL;
    tex->next = vio_vk.live_textures;
    if (vio_vk.live_textures) vio_vk.live_textures->prev = tex;
    vio_vk.live_textures = tex;

    return tex;
}

/* Release a texture's GPU objects, unlink it from the live list, and zero the
 * handles so this is idempotent. Does NOT free the struct — the owning PHP
 * object's free handler is always responsible for that, which keeps the two
 * teardown paths (shutdown sweep vs. PHP GC, in either order) from double-
 * freeing the heap struct. `wait` drains the GPU first (the image may be in an
 * in-flight command buffer via a descriptor set); the shutdown sweep passes 0
 * because it already did a single vkDeviceWaitIdle. No-op on a NULL device. */
static void vulkan_release_texture_gpu(vio_vulkan_texture *tex, int wait)
{
    if (!tex) return;

    /* Unlink from the live list (idempotent: NULL links + head check). */
    if (tex->prev) tex->prev->next = tex->next;
    else if (vio_vk.live_textures == tex) vio_vk.live_textures = tex->next;
    if (tex->next) tex->next->prev = tex->prev;
    tex->prev = tex->next = NULL;

    vio_vk3d_forget_texture(tex);
    if (vio_vk.device && wait && vio_vk.in_frame) {
        /* Referenced by the frame being recorded: destroy after its fence. */
        if (tex->sampler_cmp) vio_vk_defer_destroy(VIO_VK_GRAVE_SAMPLER, (uint64_t)tex->sampler_cmp, NULL);
        if (tex->sampler)     vio_vk_defer_destroy(VIO_VK_GRAVE_SAMPLER, (uint64_t)tex->sampler, NULL);
        if (tex->view)        vio_vk_defer_destroy(VIO_VK_GRAVE_VIEW, (uint64_t)tex->view, NULL);
        if (tex->image)       vio_vk_defer_destroy(VIO_VK_GRAVE_IMAGE, (uint64_t)tex->image, tex->allocation);
    } else if (vio_vk.device) {
        if (wait) vkDeviceWaitIdle(vio_vk.device);
        if (tex->sampler_cmp) vkDestroySampler(vio_vk.device, tex->sampler_cmp, NULL);
        if (tex->sampler) vkDestroySampler(vio_vk.device, tex->sampler, NULL);
        if (tex->view)    vkDestroyImageView(vio_vk.device, tex->view, NULL);
        if (tex->image)   vio_vma_destroy_image(vio_vk.vma_allocator, tex->image, tex->allocation);
    }
    tex->sampler_cmp = VK_NULL_HANDLE;
    tex->sampler = VK_NULL_HANDLE;
    tex->view    = VK_NULL_HANDLE;
    tex->image   = VK_NULL_HANDLE;
    tex->allocation = NULL;
}

/* vio_texture_update: copy a region into mip level 0 of a 2D texture through a
 * staging buffer on the transient command buffer. Queue order puts the copy
 * after every earlier submission and before the open frame, so the barrier
 * (shader reads -> transfer write -> shader reads) covers in-flight frames that
 * still sample the old contents, and every draw of the current frame sees the
 * new texels. Compressed and array textures are refused, like on D3D. */
static int vulkan_update_texture(void *tex_obj, const void *pixels, int x, int y, int w, int h)
{
    vio_texture_object *t = (vio_texture_object *)tex_obj;
    vio_vulkan_texture *tex = t ? (vio_vulkan_texture *)t->backend_texture : NULL;
    if (!tex || !tex->image || !pixels || w <= 0 || h <= 0 || !vio_vk.device) return -1;
    if (tex->depth > 0 || tex->layers > 1 || tex->is_depth ||
        (tex->vio_format != 0 && tex->vio_format != VIO_FORMAT_RGBA8)) return -1;
    if (x < 0 || y < 0 || x + w > tex->width || y + h > tex->height) return -1;

    VkDeviceSize bpp = (t->channels == 1) ? 1 : 4;
    VkDeviceSize bytes = (VkDeviceSize)w * (VkDeviceSize)h * bpp;
    VkBuffer staging = VK_NULL_HANDLE;
    void *staging_alloc = NULL;
    if (vio_vma_create_buffer(vio_vk.vma_allocator, bytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              &staging, &staging_alloc) != 0) {
        return -1;
    }
    void *mapped = vio_vma_map(vio_vk.vma_allocator, staging_alloc);
    if (!mapped) {
        vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, staging_alloc);
        return -1;
    }
    memcpy(mapped, pixels, (size_t)bytes);
    vio_vma_unmap(vio_vk.vma_allocator, staging_alloc);

    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    if (vulkan_begin_transient_commands(&pool, &cmd) != 0) {
        vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, staging_alloc);
        return -1;
    }
    VkImageLayout steady = tex->layout ? (VkImageLayout)tex->layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkImageMemoryBarrier b = {0};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = tex->image;
    b.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    b.subresourceRange.levelCount = 1;
    b.subresourceRange.layerCount = 1;
    b.oldLayout = steady;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);

    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageOffset.x = x;
    copy.imageOffset.y = y;
    copy.imageExtent.width = (uint32_t)w;
    copy.imageExtent.height = (uint32_t)h;
    copy.imageExtent.depth = 1;
    vkCmdCopyBufferToImage(cmd, staging, tex->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = steady;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                         0, 0, NULL, 0, NULL, 1, &b);
    int rc = vulkan_submit_transient_commands(pool, cmd);
    vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, staging_alloc);
    return rc;
}

static void vulkan_destroy_texture(void *texture_ptr)
{
    vio_vulkan_texture *tex = (vio_vulkan_texture *)texture_ptr;
    if (!tex) return;
    /* Wait: the texture may still be referenced by an in-flight command buffer.
     * destroy is rare (texture/font GC or shutdown) so the stall is harmless.
     * If the shutdown sweep already released the GPU objects this is a no-op. */
    vulkan_release_texture_gpu(tex, 1);
    free(tex);
}

/* Object destructors invoked from the Zend free_object handlers (vio_texture.c
 * vio_texture_free_object -> destroy_texture_obj; vio_font.c
 * vio_font_free_object -> destroy_font_atlas). Both unwrap the vio_vulkan_texture
 * stored on the object and route to vulkan_destroy_texture so per-texture VMA
 * allocations / image views / samplers are freed rather than leaked (a leak the
 * validation layers report at vkDestroyDevice). */

void vio_vk_release_texture(vio_vulkan_texture *tex)
{
    vulkan_destroy_texture(tex);
}

static void vulkan_destroy_texture_obj(void *tex_obj_ptr)
{
    vio_texture_object *tex_obj = (vio_texture_object *)tex_obj_ptr;
    if (tex_obj->backend_texture) {
        vulkan_destroy_texture(tex_obj->backend_texture);
        tex_obj->backend_texture = NULL;
    }
}

static void vulkan_destroy_font_atlas(void *font_ptr)
{
    vio_font_object *font = (vio_font_object *)font_ptr;
    if (font->atlas_backend_texture) {
        vulkan_destroy_texture(font->atlas_backend_texture);
        font->atlas_backend_texture = NULL;
    }
}

/* vio_begin(['present' => …]) (VIO_FEATURE_EXPLICIT_PRESENT). */
/* SAMPLER-LIMITS-PLAN: the device's descriptor limits per stage. */
static void vulkan_texture_limits(int *textures, int *samplers)
{
    *textures = vio_vk.tex_limit > 0 ? vio_vk.tex_limit : 16;
    *samplers = vio_vk.tex_units > 0 ? vio_vk.tex_units : 16;
}

/* The default uniform block is a uniform buffer: maxUniformBufferRange. */
static int vulkan_uniform_block_limit(void)
{
    return vio_vk.ubo_limit;
}

int vio_vk3d_units(void)
{
    return vio_vk.tex_units > 0 ? vio_vk.tex_units : 16;
}

static void vulkan_set_frame_present(int mode)
{
    vio_vk.frame_present = mode;
}

static void vulkan_begin_frame(void)
{
    if (!vio_vk.initialized) return;

    vio_vk_frame *f = &vio_vk.frames[vio_vk.current_frame];

    /* Phase 4 — OFFSCREEN-ONLY frame detection. vio_vk.pending_bound_rt is set ONLY
     * by an out-of-frame vio_bind_render_target (the warm-render "bind BEFORE
     * vio_begin" order), and vio_begin calls begin_frame() before applying that
     * pending bind. So a non-NULL pending_bound_rt here means this whole frame
     * renders to an offscreen target and is never presented.
     *
     * For such a frame we MUST skip vkAcquireNextImageKHR: present is also skipped
     * (vulkan_present), and acquiring without ever presenting would, after a few
     * frames, exhaust the swapchain's images and make vkAcquireNextImageKHR(...,
     * UINT64_MAX) block forever. We therefore acquire NOTHING, begin NO swapchain
     * pass, and let the deferred-bind block in vio_begin open the offscreen pass.
     *
     * The normal path below (frame_is_offscreen==0) is byte-for-byte the
     * pre-Phase-4 flow. */
    /* vio_begin(['present' => …]) says it outright (VIO_FEATURE_EXPLICIT_PRESENT):
     * false = this offscreen path, true = a normal frame - the pending target is
     * then bound as if right after vio_begin. Only without the option does a
     * target bound before vio_begin still mean "not presented", once deprecated:
     * no other backend reads the bind order that way. */
    int offscreen;
    if (vio_vk.frame_present == VIO_PRESENT_AUTO) {
        offscreen = (vio_vk.pending_bound_rt != NULL);
        static int warned = 0;
        if (offscreen && !warned) {
            warned = 1;
            php_error_docref(NULL, E_DEPRECATED,
                "Vulkan: a render target bound before vio_begin() makes the frame not presented; "
                "pass vio_begin($ctx, ['present' => false]) for that (or true to present it)");
        }
    } else {
        offscreen = vio_vk.frame_present == VIO_PRESENT_NO;
    }
    vio_vk.frame_is_offscreen = offscreen;
    /* B1 — assume not presentable until we successfully open the normal
     * swapchain path below. An offscreen-only frame, or an aborted acquire,
     * leaves this 0 so vulkan_present skips. */
    vio_vk.frame_presentable = 0;

    /* Wait for this frame slot's previous work to finish */
    vio_vk_wait_value(f->value);

    /* GPU timestamps: this slot's previous frame has retired — read its pair. */
    if (vio_vk.ts_pool && vio_vk.ts_pending[vio_vk.current_frame]) {
        uint64_t ts[VIO_GPU_TS_PER_FRAME] = {0};
        const vio_gpu_mark_names *marks = &vio_vk.ts_marks[vio_vk.current_frame];
        uint32_t n = 2 + (uint32_t)marks->count;
        if (vkGetQueryPoolResults(vio_vk.device, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME, n,
                                  sizeof(uint64_t) * n, ts, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT) == VK_SUCCESS
            && ts[1] > ts[0]) {
            vio_vk.last_gpu_ms = (double)(ts[1] - ts[0]) * (double)vio_vk.ts_period / 1.0e6;
            vio_gpu_mark_resolve(&vio_vk.ts_result, marks, ts, (double)vio_vk.ts_period / 1.0e6);
            vio_vk.ts_result_valid = 1;
        }
        vio_vk.ts_pending[vio_vk.current_frame] = 0;
    }
    vio_vk.ts_marks[vio_vk.current_frame].count = 0;

    /* Reset this frame's 2D descriptor pool. SAFE only because the fence wait
     * above guarantees the GPU has finished consuming the descriptor sets this
     * pool handed out two frames ago — resetting an in-flight pool would be a
     * use-after-free the sync-validation layer flags. No-op until the 2D Vulkan
     * state is initialised. */
    vio_2d_vulkan_reset_frame_descriptors(vio_vk.current_frame);
    vio_vk3d_begin_frame(vio_vk.current_frame);   /* 3D ring / pools / deferred destroys (Block 10) */
    vkc_pools_reset((int)vio_vk.current_frame);     /* compute descriptor sets of this slot */
    vio_vk.in_pass = 0;
    vio_vk.acquire_consumed = 0;

    if (offscreen) {
        /* OFFSCREEN-ONLY: no acquire, no swapchain pass. Reset+begin the command
         * buffer (same as the normal path) so the offscreen pass + 2D draws can
         * record onto it. current_image_index is intentionally NOT touched — no
         * swapchain image participates in this frame. */
        vkResetCommandBuffer(f->cmd_buf, 0);

        VkCommandBufferBeginInfo begin_info = {0};
        begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        vkBeginCommandBuffer(f->cmd_buf, &begin_info);
        if (vio_vk.ts_pool) {
            vkCmdResetQueryPool(f->cmd_buf, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME, VIO_GPU_TS_PER_FRAME);
            vkCmdWriteTimestamp(f->cmd_buf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME);
        }

        /* No render pass is begun here; vio_begin's deferred-bind block calls
         * vulkan_begin_offscreen_render_pass() to open the offscreen pass (which
         * also sets the RT-extent viewport/scissor). */
        vio_vk.in_frame = 1;
        return;
    }

    /* Acquire next swapchain image */
    VkResult result = vkAcquireNextImageKHR(vio_vk.device, vio_vk.swapchain, UINT64_MAX,
                                             f->image_available, VK_NULL_HANDLE,
                                             &vio_vk.current_image_index);

    /* B1 — handle ALL non-SUCCESS acquire results, not just OUT_OF_DATE.
     *
     * OUT_OF_DATE / error: the swapchain is unusable and (for OUT_OF_DATE) no
     * image was acquired and image_available was NOT signalled. We must NOT
     * fall through to begin a command buffer / submit a wait on an unsignalled
     * semaphore — that is the deadlock B1 describes. Recreate (best-effort) and
     * leave a CLEAN not-in-frame state: in_frame stays 0, frame_is_offscreen is
     * reset to 0 (it was latched above off pending_bound_rt and must not leak
     * into the next frame's offscreen detection), frame_presentable stays 0.
     * vio_end's end_frame() + present() then both early-out on these guards and
     * the frame is cleanly skipped (the recreate already happened).
     *
     * SUBOPTIMAL_KHR: an image WAS acquired and image_available WAS signalled —
     * the swapchain is just not optimally configured. It is legal to keep
     * rendering with it this frame; flag it for recreation after present so the
     * mismatch is corrected without dropping a frame mid-flight.
     *
     * Note vkAcquireNextImageKHR never returns VK_TIMEOUT/VK_NOT_READY here
     * because the timeout is UINT64_MAX (a blocking wait); any other value is a
     * hard error and is treated like OUT_OF_DATE (skip cleanly). */
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        vio_vk.frame_is_offscreen = 0;
        /* M2 — recreate is fallible; on failure flag a retry so we don't leave
         * half-built state and so the next frame attempts recreation again. */
        if (vio_vulkan_recreate_swapchain() != 0) {
            php_error_docref(NULL, E_WARNING,
                "Vulkan: swapchain recreation failed at acquire; will retry next frame");
            vio_vk.swapchain_needs_recreate = 1;
        }
        return;
    }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        /* Hard error from acquire (e.g. device lost, surface lost, OOM). The
         * image_available semaphore is in an unknown/unsignalled state, so the
         * frame cannot be safely submitted. Skip cleanly; let the next frame
         * retry via the recreate flag. */
        php_error_docref(NULL, E_WARNING,
            "Vulkan: vkAcquireNextImageKHR failed (VkResult %d); skipping frame", (int)result);
        vio_vk.frame_is_offscreen = 0;
        vio_vk.swapchain_needs_recreate = 1;
        return;
    }
    if (result == VK_SUBOPTIMAL_KHR) {
        /* Image acquired and image_available signalled — proceed with this
         * frame, but recreate afterwards (present consumes the flag). */
        vio_vk.swapchain_needs_recreate = 1;
    }

    vkResetCommandBuffer(f->cmd_buf, 0);

    /* Begin command buffer */
    VkCommandBufferBeginInfo begin_info = {0};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(f->cmd_buf, &begin_info);
    if (vio_vk.ts_pool) {
        /* Reset + start stamp outside the render pass (vkCmdResetQueryPool rule). */
        vkCmdResetQueryPool(f->cmd_buf, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME, VIO_GPU_TS_PER_FRAME);
        vkCmdWriteTimestamp(f->cmd_buf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME);
    }

    /* The swapchain pass: CLEAR colour and depth (dynamic rendering). The depth
     * image is shared by every frame: its clear must wait for the previous
     * frame's depth writes, which a transition out of UNDEFINED with an empty
     * source scope would not (a WRITE_AFTER_WRITE hazard for sync validation). */
    {
        VkImageMemoryBarrier db = {0};
        db.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        db.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
        db.newLayout           = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        db.srcAccessMask       = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        db.dstAccessMask       = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        db.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        db.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        db.image               = vio_vk.depth_image;
        db.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT | (vio_vk.depth_has_stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        db.subresourceRange.levelCount = 1;
        db.subresourceRange.layerCount = 1;
        vio_vk_pipeline_barrier(f->cmd_buf, VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                0, 0, NULL, 0, NULL, 1, &db);
        vio_vk_pass pass;
        vio_vk_swapchain_pass(&pass, 1);
        /* depth: now in the attachment layout, cleared by the pass */
        pass.depth.rest = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        vio_vk_pass_begin(f->cmd_buf, &pass);
    }
    vio_vk.in_frame = 1;
    /* B1 — a normal swapchain frame is now fully opened (image acquired, command
     * buffer begun, swapchain pass started): it is presentable. */
    vio_vk.frame_presentable = 1;
}

/* Headless contexts: copy the swapchain image of this frame into capture_buf after
 * the pass ended (image in PRESENT_SRC_KHR) and before submit/present. */
static void vulkan_capture_frame(VkCommandBuffer cmd)
{
    if (!vio_vk.headless || !vio_vk.swapchain_transfer_src || !vio_vk.swapchain_images) return;
    uint32_t w = vio_vk.swapchain_extent.width, h = vio_vk.swapchain_extent.height;
    if (!w || !h) return;
    VkDeviceSize need = (VkDeviceSize)w * h * 4;
    if (!vio_vk.capture_buf || vio_vk.capture_size != need) {
        if (vio_vk.capture_buf) vio_vk_defer_destroy(VIO_VK_GRAVE_BUFFER, (uint64_t)vio_vk.capture_buf, vio_vk.capture_alloc);
        vio_vk.capture_buf = VK_NULL_HANDLE;
        vio_vk.capture_alloc = NULL;
        vio_vk.capture_size = 0;
        vio_vk.capture_valid = 0;
        if (vio_vma_create_buffer(vio_vk.vma_allocator, need, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                  &vio_vk.capture_buf, &vio_vk.capture_alloc) != 0) {
            vio_vk.capture_buf = VK_NULL_HANDLE;
            return;
        }
        vio_vk.capture_size = need;
    }
    VkImage img = vio_vk.swapchain_images[vio_vk.current_image_index];
    /* Every frame copies into the same buffer: order this copy after the
     * previous frame's (a WRITE_AFTER_WRITE hazard for synchronization validation). */
    VkBufferMemoryBarrier bb = {0};
    bb.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    bb.srcAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
    bb.dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
    bb.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bb.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    bb.buffer              = vio_vk.capture_buf;
    bb.size                = VK_WHOLE_SIZE;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 1, &bb, 0, NULL);
    vio_vk_image_barrier(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy copy = {0};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.width  = w;
    copy.imageExtent.height = h;
    copy.imageExtent.depth  = 1;
    vkCmdCopyImageToBuffer(cmd, img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, vio_vk.capture_buf, 1, &copy);
    /* ... and visible to vio_read_pixels on the host. */
    bb.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, NULL, 1, &bb, 0, NULL);
    vio_vk_image_barrier(cmd, img, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vio_vk.capture_w = w;
    vio_vk.capture_h = h;
    vio_vk.capture_valid = 1;
}

static void vulkan_end_frame(void)
{
    if (!vio_vk.initialized) return;

    /* B1 — vio_end (php_vio.c) calls end_frame() then present() guarded only on
     * the PHP-side ctx->in_frame, which vio_begin sets to 1 regardless of what
     * begin_frame actually did. If begin_frame aborted (e.g. acquire returned
     * OUT_OF_DATE and it recreated the swapchain without opening a pass), no
     * command buffer was begun and no swapchain image was acquired this frame.
     * Running the normal end_frame path here would vkCmdEndRenderPass /
     * vkEndCommandBuffer a buffer that was never begun and submit a wait on an
     * un-signalled image_available semaphore — a guaranteed deadlock / device
     * loss. Mirror the same in_frame guard the PHP layer relies on: if this
     * frame was never opened, there is nothing to end. */
    if (!vio_vk.in_frame) return;

    vio_vk_frame *f = &vio_vk.frames[vio_vk.current_frame];

    if (vio_vk.frame_is_offscreen) {
        /* Phase 4 — OFFSCREEN-ONLY frame: no swapchain image was acquired and the
         * frame will not be presented, so NEITHER the per-frame image_available
         * NOR the per-image render_finished semaphore participates. Submitting with
         * waitSemaphoreCount=0 / signalSemaphoreCount=0 keeps both swapchain
         * semaphores out of this frame entirely — there is no acquire to wait on
         * and no present to signal for. (Signalling render_finished here without a
         * matching present, or waiting image_available without an acquire, is
         * exactly the binary-semaphore-desync hazard the sync layer flags.)
         *
         * The only open pass is the offscreen pass (begun in vio_begin's deferred
         * block; the warm unbind happens AFTER vio_end so it never ran yet). End
         * it only if it was actually opened (current_bound_rt set) — a deferred
         * bind that no-op'd on an invalid RT would leave no pass open. */
        vio_vk_pass_end(f->cmd_buf);

        vio_vk_fs_storage_host_barrier(f->cmd_buf);
        if (vio_vk.ts_pool) {
            vkCmdWriteTimestamp(f->cmd_buf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME + 1);
            vio_vk.ts_pending[vio_vk.current_frame] = 1;
        }
        vkEndCommandBuffer(f->cmd_buf);

        /* The slot's timeline value: vulkan_begin_frame waits it before reusing
         * this frame's command buffer / descriptor pool / VBO slice. */
        f->value = vio_vk_submit(f->cmd_buf, VK_NULL_HANDLE, 0, VK_NULL_HANDLE);
        vkc_frame_submitted();

        vio_vk.in_frame = 0;
        return;
    }

    /* End render pass and command buffer */
    vio_vk_pass_end(f->cmd_buf);
    vio_vk_fs_storage_host_barrier(f->cmd_buf);
    vulkan_capture_frame(f->cmd_buf);
    if (vio_vk.ts_pool) {
        vkCmdWriteTimestamp(f->cmd_buf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, vio_vk.ts_pool, (uint32_t)vio_vk.current_frame * VIO_GPU_TS_PER_FRAME + 1);
        vio_vk.ts_pending[vio_vk.current_frame] = 1;
    }
    vkEndCommandBuffer(f->cmd_buf);

    /* Submit: wait the acquire (unless a mid-frame readback already did), signal
     * the render_finished tied to the swapchain IMAGE being rendered, not the
     * frame-in-flight (avoids VUID-vkQueueSubmit-pSignalSemaphores-00067), and
     * the slot's timeline value. */
    f->value = vio_vk_submit(f->cmd_buf, vio_vk.acquire_consumed ? VK_NULL_HANDLE : f->image_available,
                             VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                             vio_vk.render_finished_per_image[vio_vk.current_image_index]);
    vkc_frame_submitted();
    vio_vk.acquire_consumed = 0;
    if (vio_vk.capture_valid) vio_vk.capture_value = f->value;

    vio_vk.in_frame = 0;
}

static void vulkan_present(void)
{
    if (!vio_vk.initialized) return;

    /* B1 — vulkan_end_frame clears in_frame before present runs, so present
     * cannot key off in_frame; it keys off frame_presentable instead. An
     * aborted begin_frame (acquire returned OUT_OF_DATE/error and the swapchain
     * was recreated without opening a pass) leaves frame_presentable=0 and
     * frame_is_offscreen=0 — and end_frame early-returned, so NO submit and NO
     * fence reset happened this frame. Present must therefore do NOTHING: no
     * vkQueuePresentKHR (current_image_index is stale / no semaphore was
     * signalled) and NO current_frame advance (the in_flight fence was not
     * submitted, so the ring must not rotate onto an out-of-sync slot). The
     * recreate already happened in begin_frame; the next frame retries cleanly. */
    if (!vio_vk.frame_presentable && !vio_vk.frame_is_offscreen) {
        return;
    }

    if (vio_vk.frame_is_offscreen) {
        /* Phase 4 — OFFSCREEN-ONLY frame: nothing was acquired and the swapchain
         * image was never drawn, so presenting it would flip an undrawn/cleared
         * backbuffer (the splash "flash"). Skip vkQueuePresentKHR and the swapchain
         * entirely. We still advance current_frame so the frame-in-flight ring
         * rotates (the in_flight fence was submitted in vulkan_end_frame), and clear
         * frame_is_offscreen so a subsequent NORMAL frame takes the present path. */
        vio_vk.frame_is_offscreen = 0;
        vio_vk.current_frame = (vio_vk.current_frame + 1) % VIO_VK_MAX_FRAMES_IN_FLIGHT;
        return;
    }

    /* No vio_vk_frame needed here: present waits on the per-image
     * render_finished (indexed by current_image_index), and image rotation /
     * current_frame advance use vio_vk fields directly. */
    VkPresentInfoKHR present_info = {0};
    present_info.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present_info.waitSemaphoreCount = 1;
    /* Wait on the render_finished tied to the image being presented (matches the
     * submit in vulkan_end_frame), indexed by current_image_index. */
    present_info.pWaitSemaphores    = &vio_vk.render_finished_per_image[vio_vk.current_image_index];
    present_info.swapchainCount     = 1;
    present_info.pSwapchains        = &vio_vk.swapchain;
    present_info.pImageIndices      = &vio_vk.current_image_index;

    VkResult result = vkQueuePresentKHR(vio_vk.present_queue, &present_info);

    /* This frame is done; clear presentable so a subsequent aborted frame's
     * present() (which early-outs above) is not mistaken for presentable. */
    vio_vk.frame_presentable = 0;

    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR || vio_vk.swapchain_needs_recreate) {
        vio_vk.swapchain_needs_recreate = 0;
        /* M2 — recreate is fallible; on failure leave swapchain_needs_recreate=1
         * so the next frame retries rather than rendering against half-built
         * state. create_swapchain() is all-or-nothing (cleans up on any partial
         * failure), so a failed recreate leaves NO swapchain at all and the next
         * begin_frame's acquire returns OUT_OF_DATE -> recreate again. */
        if (vio_vulkan_recreate_swapchain() != 0) {
            php_error_docref(NULL, E_WARNING,
                "Vulkan: swapchain recreation failed after present; will retry next frame");
            vio_vk.swapchain_needs_recreate = 1;
        }
    }

    vio_vk.current_frame = (vio_vk.current_frame + 1) % VIO_VK_MAX_FRAMES_IN_FLIGHT;
}


/* Variable rate shading (GAP-PHASE5 Block 10c): the rate is a dynamic state of
 * every 3D pipeline, re-applied after each 3D pipeline bind. */
/* Vulkan's attachment texel value: log2(width) << 2 | log2(height). */
static uint8_t vk_rate_texel(int rate)
{
    switch (rate) {
        case VIO_SHADING_RATE_1X2: return 0x1;
        case VIO_SHADING_RATE_2X1: return 0x4;
        case VIO_SHADING_RATE_2X2: return 0x5;
        case VIO_SHADING_RATE_4X4: return 0xA;
        default:                   return 0x0;
    }
}

/* Shading-rate image (A18): one rate per tile. A new tile count recreates the
 * image (the old one is parked until the frames that used it retire), the
 * same tile count re-uploads in queue order. An open pass is restarted so the
 * change applies to the next draw, as RSSetShadingRateImage does on D3D12. */
static int vulkan_set_shading_rate_image(const unsigned char *rates, int tiles_x, int tiles_y)
{
    if (!vio_vk.vrs_attachment || !vio_vk.vrs_tile) return -1;
    VkCommandBuffer fcmd = vio_vk.in_frame ? vio_vk.frames[vio_vk.current_frame].cmd_buf : VK_NULL_HANDLE;
    if (!rates) {
        vio_vk.vrs_image_active = 0;
        if (fcmd && vio_vk.in_pass && vio_vk.cur_pass_vrs) { vio_vk_pass_end(fcmd); vio_vk_resume_pass(fcmd); }
        return 0;
    }
    if (tiles_x <= 0 || tiles_y <= 0) return -1;
    size_t n = (size_t)tiles_x * (size_t)tiles_y;
    for (size_t i = 0; i < n; i++) if (!(vio_vk.vrs_rates & (1 << rates[i]))) return -1;
    /* the pass must not hold the image while it is replaced or re-uploaded */
    int reopen = fcmd && vio_vk.in_pass && vio_vk.cur_pass_vrs;
    if (reopen) vio_vk_pass_end(fcmd);
    if (vio_vk.vrs_image && (vio_vk.vrs_image_w != tiles_x || vio_vk.vrs_image_h != tiles_y)) {
        if (vio_vk.in_frame) {
            vio_vk_defer_destroy(VIO_VK_GRAVE_VIEW, (uint64_t)vio_vk.vrs_image_view, NULL);
            vio_vk_defer_destroy(VIO_VK_GRAVE_IMAGE, (uint64_t)vio_vk.vrs_image, vio_vk.vrs_image_alloc);
        } else {
            vio_vk_wait_value(vio_vk.timeline_value);
            vkDestroyImageView(vio_vk.device, vio_vk.vrs_image_view, NULL);
            vio_vma_destroy_image(vio_vk.vma_allocator, vio_vk.vrs_image, vio_vk.vrs_image_alloc);
        }
        vio_vk.vrs_image = VK_NULL_HANDLE;
        vio_vk.vrs_image_view = VK_NULL_HANDLE;
        vio_vk.vrs_image_alloc = NULL;
    }
    int fresh = 0;
    if (!vio_vk.vrs_image) {
        VkImageCreateInfo ci = {0};
        ci.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        ci.imageType     = VK_IMAGE_TYPE_2D;
        ci.format        = VK_FORMAT_R8_UINT;
        ci.extent.width  = (uint32_t)tiles_x;
        ci.extent.height = (uint32_t)tiles_y;
        ci.extent.depth  = 1;
        ci.mipLevels     = 1;
        ci.arrayLayers   = 1;
        ci.samples       = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling        = VK_IMAGE_TILING_OPTIMAL;
        ci.usage         = VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (vio_vma_create_image(vio_vk.vma_allocator, &ci, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
                                 &vio_vk.vrs_image, &vio_vk.vrs_image_alloc) != 0) {
            vio_vk.vrs_image = VK_NULL_HANDLE;
            if (reopen) vio_vk_resume_pass(fcmd);
            return -1;
        }
        VkImageViewCreateInfo iv = {0};
        iv.sType    = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        iv.image    = vio_vk.vrs_image;
        iv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        iv.format   = VK_FORMAT_R8_UINT;
        iv.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        iv.subresourceRange.levelCount = 1;
        iv.subresourceRange.layerCount = 1;
        if (vkCreateImageView(vio_vk.device, &iv, NULL, &vio_vk.vrs_image_view) != VK_SUCCESS) {
            vio_vma_destroy_image(vio_vk.vma_allocator, vio_vk.vrs_image, vio_vk.vrs_image_alloc);
            vio_vk.vrs_image = VK_NULL_HANDLE;
            if (reopen) vio_vk_resume_pass(fcmd);
            return -1;
        }
        vio_vk.vrs_image_w = tiles_x;
        vio_vk.vrs_image_h = tiles_y;
        fresh = 1;
    }
    VkBuffer staging = VK_NULL_HANDLE;
    void *salloc = NULL;
    int rc = -1;
    if (vio_vma_create_buffer(vio_vk.vma_allocator, (VkDeviceSize)n, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              &staging, &salloc) == 0) {
        uint8_t *dst = (uint8_t *)vio_vma_map(vio_vk.vma_allocator, salloc);
        if (dst) {
            for (size_t i = 0; i < n; i++) dst[i] = vk_rate_texel(rates[i]);
            vio_vma_unmap(vio_vk.vma_allocator, salloc);
            VkCommandBuffer cmd = VK_NULL_HANDLE;
            if (vio_vk_begin_transient(&cmd) == 0) {
                VkImageLayout from = fresh ? VK_IMAGE_LAYOUT_UNDEFINED : VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR;
                vio_vk_image_barrier(cmd, vio_vk.vrs_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, from, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
                VkBufferImageCopy copy = {0};
                copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                copy.imageSubresource.layerCount = 1;
                copy.imageExtent.width  = (uint32_t)tiles_x;
                copy.imageExtent.height = (uint32_t)tiles_y;
                copy.imageExtent.depth  = 1;
                vkCmdCopyBufferToImage(cmd, staging, vio_vk.vrs_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
                vio_vk_image_barrier(cmd, vio_vk.vrs_image, VK_IMAGE_ASPECT_COLOR_BIT, 1, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                     VK_IMAGE_LAYOUT_FRAGMENT_SHADING_RATE_ATTACHMENT_OPTIMAL_KHR);
                rc = vio_vk_submit_transient(cmd);
            }
        }
        vio_vma_destroy_buffer(vio_vk.vma_allocator, staging, salloc);
    }
    if (rc == 0) vio_vk.vrs_image_active = 1;
    if (reopen || (fcmd && vio_vk.in_pass && rc == 0)) {
        vio_vk_pass_end(fcmd);
        vio_vk_resume_pass(fcmd);
    }
    return rc;
}

static const char *vulkan_bundle_method(void) { return "secondary_command_buffer"; }

static int vulkan_shading_rate_tile_size(void)
{
    return vio_vk.vrs_attachment ? (int)vio_vk.vrs_tile : 0;
}

int vio_vk_set_shading_rate(int rate)
{
    if (!vio_vk.vrs_supported || rate < VIO_SHADING_RATE_1X1 || rate > VIO_SHADING_RATE_4X4) return -1;
    if (!(vio_vk.vrs_rates & (1 << rate))) return -1;
    vio_vk.shading_rate = rate;
    return 0;
}

void vio_vk_apply_shading_rate(VkCommandBuffer cmd, int primitive)
{
#ifdef VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME
    if (!vio_vk.vrs_supported || !vio_vk.vrs_cmd_set) return;
    VkExtent2D size = { 1, 1 };
    switch (vio_vk.shading_rate) {
        case VIO_SHADING_RATE_1X2: size.width = 1; size.height = 2; break;
        case VIO_SHADING_RATE_2X1: size.width = 2; size.height = 1; break;
        case VIO_SHADING_RATE_2X2: size.width = 2; size.height = 2; break;
        case VIO_SHADING_RATE_4X4: size.width = 4; size.height = 4; break;
        default: break;
    }
    /* A vertex stage that writes gl_PrimitiveShadingRateEXT replaces the set
     * (pipeline) rate; REPLACE is a trivial combiner op, always available. */
    VkFragmentShadingRateCombinerOpKHR ops[2] = {
        (primitive && vio_vk.vrs_primitive) ? VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR
                                            : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR,
        /* the shading-rate image (A18): the coarser rate wins, as on D3D12 */
        (vio_vk.in_pass && vio_vk.cur_pass_vrs) ? VK_FRAGMENT_SHADING_RATE_COMBINER_OP_MAX_KHR
                                                : VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR };
    typedef void (VKAPI_PTR *vio_vk_fsr_set_fn)(VkCommandBuffer, const VkExtent2D *, const VkFragmentShadingRateCombinerOpKHR[2]);
    ((vio_vk_fsr_set_fn)vio_vk.vrs_cmd_set)(cmd, &size, ops);
#else
    (void)cmd; (void)primitive;
#endif
}

static void vulkan_clear(float r, float g, float b, float a)
{
    /* Inside a frame vio_clear clears the open pass's attachments now and leaves
     * the latched colour alone (D3D12 semantics): a clear of a render target must
     * not become the swapchain clear of the next frame. Outside a frame it only
     * latches the colour for the next frame's swapchain pass. */
    if (vio_vk.in_frame) {
        vio_vk_clear_attachments(r, g, b, a);
        return;
    }
    vio_vk.clear_r = r;
    vio_vk.clear_g = g;
    vio_vk.clear_b = b;
    vio_vk.clear_a = a;
}

/* ── GPU compute primitive ────────────────────────────────────────────
 *
 * Mirrors the D3D12/OpenGL compute contract. The canonical SDF shader (set 0:
 * binding 0 = readonly SSBO Boxes, binding 1 = writeonly SSBO OutD, binding 2 =
 * UBO Params) compiles GLSL->SPIR-V once (glslang, VULKAN client) and the
 * SPIR-V is fed STRAIGHT to vkCreateShaderModule — no transpile, since Vulkan
 * is SPIR-V's native target.
 *
 * Descriptor-set layout is a FIXED 3-binding layout matching the frozen
 * contract: (0,1) STORAGE_BUFFER, (2) UNIFORM_BUFFER, all VK_SHADER_STAGE_
 * COMPUTE_BIT. Bound buffers + the params UBO are recorded on the pipeline
 * object and committed via vkUpdateDescriptorSets at dispatch (so re-dispatch
 * with rebound buffers works). Each dispatch is a transient one-time-submit
 * command buffer, fully fenced (vkWaitForFences) before returning — so by the
 * time read_buffer or destroy runs, the GPU is idle and nothing is in flight. */

#define VIO_VK_COMPUTE_MAX_BINDINGS 8
#define VIO_VK_COMPUTE_MAX_IMAGES   8
#define VIO_VK_COMPUTE_MAX_LAYOUT   24

typedef struct _vio_vk_compute_binding {
    vio_vulkan_compute_buffer *buffer;
    int slot;      /* descriptor-set binding number */
    int access;    /* VIO_COMPUTE_READ (0) / VIO_COMPUTE_WRITE (1) */
} vio_vk_compute_binding;

typedef struct _vio_vk_compute_image {
    vio_vulkan_texture *tex;
    int slot;
    int access;
} vio_vk_compute_image;

typedef struct _vio_vulkan_compute_pipeline {
    VkShaderModule        module;
    VkDescriptorSetLayout set_layout;
    VkPipelineLayout      pipeline_layout;
    VkPipeline            pipeline;

    /* The set layout as reflected from the kernel: binding number and type of
     * every storage buffer, storage image and the params UBO. Descriptor writes
     * are filtered against it. */
    uint32_t              layout_binding[VIO_VK_COMPUTE_MAX_LAYOUT];
    VkDescriptorType      layout_type[VIO_VK_COMPUTE_MAX_LAYOUT];
    int                   layout_count;

    /* Params UBO: a CPU copy (each dispatch snapshots it - async ones into the
     * frame upload ring) plus a host-visible buffer for synchronous dispatches. */
    unsigned char        *params_data;
    int                   params_size;
    VkBuffer              params_buf;
    void                 *params_alloc;
    VkDeviceSize          params_capacity;
    int                   params_set;     /* 1 once uniforms have been staged */
    int                   params_binding; /* reflected UBO binding (canonical = 2) */
    int                   accel_binding;  /* ray query: the acceleration structure binding, -1 = none */
    int                   uses_bindless;  /* reads the bindless table: set 1 = vio_vk.bindless_set */

    vio_vk_compute_binding bindings[VIO_VK_COMPUTE_MAX_BINDINGS];
    int                    binding_count;
    vio_vk_compute_image   images[VIO_VK_COMPUTE_MAX_IMAGES];
    int                    image_count;

    /* Intrusive list (vio_vk.live_compute_pipelines) for the shutdown sweep. */
    struct _vio_vulkan_compute_pipeline *next, *prev;
} vio_vulkan_compute_pipeline;

/* ── Compute descriptor sets ──────────────────────────────────────────
 * Every dispatch writes a fresh set: an async dispatch is recorded into the
 * frame command buffer, and rewriting a set that a recorded (not yet executed)
 * command uses is invalid. Slots 0..MAX_FRAMES-1 belong to the frames in
 * flight and are reset when the frame's fence has passed; the last slot serves
 * synchronous dispatches, which wait for their own fence. */
#define VKC_POOL_SLOTS     (VIO_VK_MAX_FRAMES_IN_FLIGHT + 1)
#define VKC_SYNC_SLOT      VIO_VK_MAX_FRAMES_IN_FLIGHT
#define VKC_MAX_POOLS      16
#define VKC_SETS_PER_POOL  64

static struct {
    VkDescriptorPool pools[VKC_POOL_SLOTS][VKC_MAX_POOLS];
    int              count[VKC_POOL_SLOTS];
    int              cur[VKC_POOL_SLOTS];
} vkc;

static void vkc_pools_reset(int slot)
{
    if (slot < 0 || slot >= VKC_POOL_SLOTS || !vio_vk.device) return;
    for (int i = 0; i < vkc.count[slot]; i++) vkResetDescriptorPool(vio_vk.device, vkc.pools[slot][i], 0);
    vkc.cur[slot] = 0;
}

static void vkc_pools_destroy(void)
{
    for (int s = 0; s < VKC_POOL_SLOTS; s++) {
        for (int i = 0; i < vkc.count[s]; i++) {
            if (vio_vk.device && vkc.pools[s][i]) vkDestroyDescriptorPool(vio_vk.device, vkc.pools[s][i], NULL);
            vkc.pools[s][i] = VK_NULL_HANDLE;
        }
        vkc.count[s] = vkc.cur[s] = 0;
    }
}

static VkDescriptorSet vkc_alloc_set(int slot, VkDescriptorSetLayout layout)
{
    for (;;) {
        if (vkc.cur[slot] < vkc.count[slot]) {
            VkDescriptorSetAllocateInfo ai = {0};
            ai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            ai.descriptorPool     = vkc.pools[slot][vkc.cur[slot]];
            ai.descriptorSetCount = 1;
            ai.pSetLayouts        = &layout;
            VkDescriptorSet set = VK_NULL_HANDLE;
            VkResult r = vkAllocateDescriptorSets(vio_vk.device, &ai, &set);
            if (r == VK_SUCCESS) return set;
            if (r != VK_ERROR_OUT_OF_POOL_MEMORY && r != VK_ERROR_FRAGMENTED_POOL) return VK_NULL_HANDLE;
            vkc.cur[slot]++;
            continue;
        }
        if (vkc.count[slot] >= VKC_MAX_POOLS) {
            php_error_docref(NULL, E_WARNING, "Vulkan: compute descriptor pools exhausted for this frame");
            return VK_NULL_HANDLE;
        }
        VkDescriptorPoolSize sizes[5] = {
            { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VKC_SETS_PER_POOL * VIO_VK_COMPUTE_MAX_BINDINGS },
            { VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  VKC_SETS_PER_POOL * VIO_VK_COMPUTE_MAX_IMAGES },
            { VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, VKC_SETS_PER_POOL * 2 },
            { VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VKC_SETS_PER_POOL * 4 },   /* traces in a frame (A13) */
            { VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VKC_SETS_PER_POOL },
        };
        VkDescriptorPoolCreateInfo pi = {0};
        pi.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets       = VKC_SETS_PER_POOL;
        pi.poolSizeCount = vio_vk.ray_query_supported ? 5 : 4;   /* the last type is only valid with the extension */
        pi.pPoolSizes    = sizes;
        if (vkCreateDescriptorPool(vio_vk.device, &pi, NULL, &vkc.pools[slot][vkc.count[slot]]) != VK_SUCCESS) {
            return VK_NULL_HANDLE;
        }
        vkc.count[slot]++;
    }
}

/* Async dispatches recorded into the open frame / submitted with a frame but
 * not yet waited for (vulkan_compute_wait, vulkan_read_buffer). */
static int vkc_async_open = 0;   /* also set by traces in a frame */
static int vkc_async_submitted = 0;

/* end_frame: async dispatches of the frame are now on the queue. */
static void vkc_frame_submitted(void)
{
    if (vkc_async_open) { vkc_async_open = 0; vkc_async_submitted = 1; }
}

static void vkc_layout_add(vio_vulkan_compute_pipeline *cp, uint32_t binding, VkDescriptorType type)
{
    for (int i = 0; i < cp->layout_count; i++) if (cp->layout_binding[i] == binding) return;
    if (cp->layout_count >= VIO_VK_COMPUTE_MAX_LAYOUT) return;
    cp->layout_binding[cp->layout_count] = binding;
    cp->layout_type[cp->layout_count] = type;
    cp->layout_count++;
}

static int vkc_layout_has(const vio_vulkan_compute_pipeline *cp, uint32_t binding, VkDescriptorType type)
{
    for (int i = 0; i < cp->layout_count; i++) {
        if (cp->layout_binding[i] == binding && cp->layout_type[i] == type) return 1;
    }
    return 0;
}

static void *vulkan_create_compute_pipeline(vio_shader_desc *desc)
{
    if (!vio_vk.initialized || !vio_vk.device) {
        php_error_docref(NULL, E_WARNING, "Vulkan: compute pipeline before device init");
        return NULL;
    }

    /* GLSL compute source arrives in fragment_data (see vio_compute_pipeline).
     * It may also already be SPIR-V (0x07230203 magic). */
    const char *src = (const char *)desc->fragment_data;
    if (!src && desc->vertex_data) src = (const char *)desc->vertex_data;
    if (!src) {
        php_error_docref(NULL, E_WARNING, "Vulkan: compute pipeline missing source");
        return NULL;
    }
    size_t src_size = desc->fragment_size ? desc->fragment_size : desc->vertex_size;

    char *err = NULL;
    uint32_t *spirv = NULL;
    size_t spirv_size = 0;
    int free_spirv = 0;

    int is_spirv = (src_size >= 4 && *(const uint32_t *)src == 0x07230203);
    if (is_spirv) {
        spirv = (uint32_t *)src;
        spirv_size = src_size;
    } else {
        spirv = vio_compile_glsl_compute_to_spirv(src, &spirv_size, &err);
        if (!spirv) {
            php_error_docref(NULL, E_WARNING, "Vulkan: CS GLSL->SPIR-V failed: %s", err ? err : "unknown");
            if (err) free(err);
            return NULL;
        }
        free_spirv = 1;
    }

    vio_vulkan_compute_pipeline *cp = calloc(1, sizeof(vio_vulkan_compute_pipeline));
    if (!cp) { if (free_spirv) free(spirv); return NULL; }
    cp->params_binding = 2;
    cp->accel_binding = -1;

    /* The descriptor-set layout follows the kernel: every storage buffer,
     * storage image (image2D / image3D) and the params UBO (the lowest UBO
     * binding, canonical 2) at its own binding. Without reflection the frozen
     * contract stays: SSBOs 0 and 1, UBO 2. */
    {
        vio_reflect_result refl;
        char *rerr = NULL;
        if (vio_spirv_reflect(spirv, spirv_size, &refl, &rerr) == 0) {
            if (refl.ubo_count > 0) {
                cp->params_binding = (int)refl.ubos[0].binding;
                for (int i = 1; i < refl.ubo_count; i++) {
                    if ((int)refl.ubos[i].binding < cp->params_binding) cp->params_binding = (int)refl.ubos[i].binding;
                }
                vkc_layout_add(cp, (uint32_t)cp->params_binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
            }
            for (int i = 0; i < refl.storage_buffer_count; i++) {
                vkc_layout_add(cp, refl.storage_buffers[i].binding, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            }
            for (int i = 0; i < refl.storage_image_count; i++) {
                vkc_layout_add(cp, refl.storage_images[i].binding, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
            }
            /* Ray query: the kernel's acceleration structure at its own binding. */
            int accel = vio_vk.ray_query_supported ? vio_spirv_accel_binding(spirv, spirv_size) : -1;
            if (accel >= 0) {
                vkc_layout_add(cp, (uint32_t)accel, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR);
                cp->accel_binding = accel;
            }
            vio_reflect_free(&refl);
        } else {
            if (rerr) free(rerr);
            vkc_layout_add(cp, 0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            vkc_layout_add(cp, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
            vkc_layout_add(cp, 2, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER);
        }
    }

    /* Cooperative-matrix kernels must run on full subgroups (or be SPIR-V 1.6,
     * which a Vulkan 1.1 instance cannot take); the flag also needs the
     * workgroup width to be a multiple of the largest subgroup size. */
    uint32_t full_subgroups = 0;
    if (vio_vk.full_subgroups && vio_spirv_has_capability(spirv, spirv_size, 6022 /* CooperativeMatrixKHR */)) {
        uint32_t lx = vio_spirv_local_size_x(spirv, spirv_size);
        if (lx && vio_vk.max_subgroup_size && lx % vio_vk.max_subgroup_size == 0) full_subgroups = 1;
    }

    /* The bindless table (Set 1, BINDLESS-PLAN 4b) joins the pipeline layout. */
    cp->uses_bindless = vio_vk.bindless_supported && vio_spirv_uses_descriptor_set(spirv, spirv_size, 1)
                     && vio_vk_bindless_layout() && vio_vk.bindless_set;

    /* Shader module straight from SPIR-V. */
    VkShaderModuleCreateInfo smi = {0};
    smi.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = spirv_size;                /* size in BYTES */
    smi.pCode    = spirv;                      /* uint32_t* */
    VkResult vr = vkCreateShaderModule(vio_vk.device, &smi, NULL, &cp->module);
    if (free_spirv) free(spirv);
    if (vr != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: vkCreateShaderModule failed (VkResult %d)", vr);
        free(cp);
        return NULL;
    }

    VkDescriptorSetLayoutBinding lb[VIO_VK_COMPUTE_MAX_LAYOUT];
    memset(lb, 0, sizeof(lb));
    for (int i = 0; i < cp->layout_count; i++) {
        lb[i].binding         = cp->layout_binding[i];
        lb[i].descriptorType  = cp->layout_type[i];
        lb[i].descriptorCount = 1;
        lb[i].stageFlags      = VK_SHADER_STAGE_COMPUTE_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dsli = {0};
    dsli.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dsli.bindingCount = (uint32_t)cp->layout_count;
    dsli.pBindings    = lb;
    if (vkCreateDescriptorSetLayout(vio_vk.device, &dsli, NULL, &cp->set_layout) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: vkCreateDescriptorSetLayout failed");
        vkDestroyShaderModule(vio_vk.device, cp->module, NULL);
        free(cp);
        return NULL;
    }

    VkDescriptorSetLayout set_layouts[2] = { cp->set_layout, cp->uses_bindless ? vio_vk.bindless_layout : VK_NULL_HANDLE };
    VkPipelineLayoutCreateInfo pli = {0};
    pli.sType          = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = cp->uses_bindless ? 2 : 1;
    pli.pSetLayouts    = set_layouts;
    if (vkCreatePipelineLayout(vio_vk.device, &pli, NULL, &cp->pipeline_layout) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: vkCreatePipelineLayout failed");
        vkDestroyDescriptorSetLayout(vio_vk.device, cp->set_layout, NULL);
        vkDestroyShaderModule(vio_vk.device, cp->module, NULL);
        free(cp);
        return NULL;
    }

    VkComputePipelineCreateInfo cpi = {0};
    cpi.sType               = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage.sType         = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage         = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module        = cp->module;
    cpi.stage.pName         = "main";
#ifdef VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME
    if (full_subgroups) cpi.stage.flags |= VK_PIPELINE_SHADER_STAGE_CREATE_REQUIRE_FULL_SUBGROUPS_BIT_EXT;
#else
    (void)full_subgroups;
#endif
    cpi.layout              = cp->pipeline_layout;
    if (vkCreateComputePipelines(vio_vk.device, vio_vk.pipeline_cache, 1, &cpi, NULL, &cp->pipeline) != VK_SUCCESS) {
        php_error_docref(NULL, E_WARNING, "Vulkan: vkCreateComputePipelines failed");
        vkDestroyPipelineLayout(vio_vk.device, cp->pipeline_layout, NULL);
        vkDestroyDescriptorSetLayout(vio_vk.device, cp->set_layout, NULL);
        vkDestroyShaderModule(vio_vk.device, cp->module, NULL);
        free(cp);
        return NULL;
    }

    /* Link into the live-compute-pipelines list for the shutdown sweep. */
    cp->prev = NULL;
    cp->next = (vio_vulkan_compute_pipeline *)vio_vk.live_compute_pipelines;
    if (cp->next) cp->next->prev = cp;
    vio_vk.live_compute_pipelines = cp;

    return cp;
}

/* Release a compute pipeline's GPU objects + unlink from the live list, zeroing
 * handles so this is idempotent. Does NOT free the struct (mirrors
 * vulkan_release_texture_gpu) — only the PHP VioComputePipeline free handler frees
 * it, so the shutdown sweep and PHP GC (either order) never double-free. An
 * async dispatch may still be recorded in the open frame / in flight, so the
 * objects go through the frame graveyard. */
static void vulkan_release_compute_pipeline_gpu(vio_vulkan_compute_pipeline *cp)
{
    if (!cp) return;
    if (cp->prev) cp->prev->next = cp->next;
    else if (vio_vk.live_compute_pipelines == cp) vio_vk.live_compute_pipelines = cp->next;
    if (cp->next) cp->next->prev = cp->prev;
    cp->prev = cp->next = NULL;

    if (vio_vk.device) {
        if (vio_vk.in_frame || vkc_async_submitted) {
            /* An async dispatch of this pipeline may sit in the open frame or a
             * frame in flight. */
            if (cp->params_buf) vio_vk_defer_destroy(VIO_VK_GRAVE_BUFFER, (uint64_t)cp->params_buf, cp->params_alloc);
            vio_vk_defer_destroy(VIO_VK_GRAVE_PIPELINE, (uint64_t)cp->pipeline, NULL);
            vio_vk_defer_destroy(VIO_VK_GRAVE_PIPELINE_LAYOUT, (uint64_t)cp->pipeline_layout, NULL);
            vio_vk_defer_destroy(VIO_VK_GRAVE_SET_LAYOUT, (uint64_t)cp->set_layout, NULL);
            vio_vk_defer_destroy(VIO_VK_GRAVE_SHADER_MODULE, (uint64_t)cp->module, NULL);
        } else {
            if (cp->params_buf && vio_vk.vma_allocator)
                vio_vma_destroy_buffer(vio_vk.vma_allocator, cp->params_buf, cp->params_alloc);
            if (cp->pipeline)        vkDestroyPipeline(vio_vk.device, cp->pipeline, NULL);
            if (cp->pipeline_layout) vkDestroyPipelineLayout(vio_vk.device, cp->pipeline_layout, NULL);
            if (cp->set_layout)      vkDestroyDescriptorSetLayout(vio_vk.device, cp->set_layout, NULL);
            if (cp->module)          vkDestroyShaderModule(vio_vk.device, cp->module, NULL);
        }
    }
    free(cp->params_data);
    cp->params_data     = NULL;
    cp->params_buf      = VK_NULL_HANDLE;
    cp->params_alloc    = NULL;
    cp->pipeline        = VK_NULL_HANDLE;
    cp->pipeline_layout = VK_NULL_HANDLE;
    cp->set_layout      = VK_NULL_HANDLE;
    cp->module          = VK_NULL_HANDLE;
}

static void vulkan_destroy_compute_pipeline(void *pipeline_ptr)
{
    vio_vulkan_compute_pipeline *cp = (vio_vulkan_compute_pipeline *)pipeline_ptr;
    if (!cp) return;
    vulkan_release_compute_pipeline_gpu(cp);
    free(cp);
}

static void vulkan_compute_bind_buffer(void *pipeline_ptr, void *backend_buffer,
                                       int slot, int access, int element_count, int stride)
{
    (void)element_count; (void)stride; /* SSBO views are full-range; metadata unused */
    vio_vulkan_compute_pipeline *cp = (vio_vulkan_compute_pipeline *)pipeline_ptr;
    vio_vulkan_compute_buffer  *buf = (vio_vulkan_compute_buffer *)backend_buffer;
    if (!cp || !buf) return;
    /* One buffer per slot: rebinding a slot replaces its binding. */
    for (int i = 0; i < cp->binding_count; i++) {
        if (cp->bindings[i].slot == slot) { cp->bindings[i].buffer = buf; cp->bindings[i].access = access; return; }
    }
    if (cp->binding_count >= VIO_VK_COMPUTE_MAX_BINDINGS) return;

    vio_vk_compute_binding *b = &cp->bindings[cp->binding_count++];
    b->buffer = buf;
    b->slot   = slot;
    b->access = access;
}

/* vio_compute_bind_image: a texture created with 'storage' => true (usage
 * STORAGE, kept in GENERAL so it can be sampled and written without layout
 * transitions) at the kernel's image2D / image3D binding. */
static void vulkan_compute_bind_image(void *pipeline_ptr, void *tex_obj, int slot, int access)
{
    vio_vulkan_compute_pipeline *cp = (vio_vulkan_compute_pipeline *)pipeline_ptr;
    vio_texture_object *t = (vio_texture_object *)tex_obj;
    vio_vulkan_texture *vt = t ? (vio_vulkan_texture *)t->backend_texture : NULL;
    if (!cp || !vt || !vt->view || vt->layout != VK_IMAGE_LAYOUT_GENERAL) return;
    for (int i = 0; i < cp->image_count; i++) {
        if (cp->images[i].slot == slot) { cp->images[i].tex = vt; cp->images[i].access = access; return; }
    }
    if (cp->image_count >= VIO_VK_COMPUTE_MAX_IMAGES) return;
    cp->images[cp->image_count].tex = vt;
    cp->images[cp->image_count].slot = slot;
    cp->images[cp->image_count].access = access;
    cp->image_count++;
}

static void vulkan_compute_set_uniforms(void *pipeline_ptr, const void *data, int size)
{
    vio_vulkan_compute_pipeline *cp = (vio_vulkan_compute_pipeline *)pipeline_ptr;
    if (!cp || !data || size <= 0 || !vio_vk.initialized || !vio_vk.vma_allocator) return;

    if (!cp->params_data || cp->params_size < size) {
        unsigned char *grown = (unsigned char *)realloc(cp->params_data, (size_t)size);
        if (!grown) return;
        cp->params_data = grown;
    }
    memcpy(cp->params_data, data, (size_t)size);
    cp->params_size = size;
    cp->params_set = 1;
}

/* Wait for every async dispatch: one still recorded in the open frame needs the
 * frame flushed (submitted and resumed), submitted ones a queue drain. */
static void vulkan_compute_wait(void)
{
    if (vkc_async_open && vio_vk.in_frame) {
        vio_vk_flush_frame();
        vkc_async_open = 0;
        vkc_async_submitted = 0;
        return;
    }
    if (vkc_async_open || vkc_async_submitted) {
        vkQueueWaitIdle(vio_vk.graphics_queue);
        vkc_async_open = 0;
        vkc_async_submitted = 0;
    }
}

static void vulkan_dispatch_compute(vio_compute_cmd *cmd)
{
    if (!cmd || !vio_vk.initialized || !vio_vk.device) return;
    vio_vulkan_compute_pipeline *cp = (vio_vulkan_compute_pipeline *)cmd->pipeline;
    if (!cp || !cp->pipeline) {
        php_error_docref(NULL, E_WARNING, "Vulkan: dispatch_compute with invalid pipeline");
        return;
    }

    /* Async inside a frame: record into the frame command buffer between the
     * render passes, like D3D12's frame list and Metal's frame command buffer.
     * Everything else runs on the transient command buffer and blocks. */
    int in_frame = cmd->async && vio_vk.in_frame;
    int slot = in_frame ? (int)vio_vk.current_frame : VKC_SYNC_SLOT;

    /* Params: snapshot this dispatch's values (later set_uniforms calls must not
     * reach an already recorded dispatch). */
    VkBuffer params_buf = VK_NULL_HANDLE;
    VkDeviceSize params_off = 0;
    if (cp->params_set && cp->params_data && vkc_layout_has(cp, (uint32_t)cp->params_binding, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)) {
        if (in_frame) {
            if (vio_vk3d_upload_bytes(cp->params_data, (VkDeviceSize)cp->params_size, &params_buf, &params_off) != 0) {
                params_buf = VK_NULL_HANDLE;
            }
        } else {
            if (!cp->params_buf || cp->params_capacity < (VkDeviceSize)cp->params_size) {
                if (cp->params_buf) vio_vma_destroy_buffer(vio_vk.vma_allocator, cp->params_buf, cp->params_alloc);
                cp->params_buf = VK_NULL_HANDLE;
                cp->params_alloc = NULL;
                if (vio_vma_create_buffer(vio_vk.vma_allocator, (VkDeviceSize)cp->params_size,
                                          VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                          &cp->params_buf, &cp->params_alloc) != 0) {
                    php_error_docref(NULL, E_WARNING, "Vulkan: compute params UBO create failed");
                    cp->params_buf = VK_NULL_HANDLE;
                }
                cp->params_capacity = cp->params_buf ? (VkDeviceSize)cp->params_size : 0;
            }
            if (cp->params_buf) {
                void *mapped = vio_vma_map(vio_vk.vma_allocator, cp->params_alloc);
                if (mapped) {
                    memcpy(mapped, cp->params_data, (size_t)cp->params_size);
                    vio_vma_unmap(vio_vk.vma_allocator, cp->params_alloc);
                    params_buf = cp->params_buf;
                }
            }
        }
    }

    VkDescriptorSet set = vkc_alloc_set(slot, cp->set_layout);
    if (!set) return;

    VkDescriptorBufferInfo binfos[VIO_VK_COMPUTE_MAX_BINDINGS + 1];
    VkDescriptorImageInfo  iinfos[VIO_VK_COMPUTE_MAX_IMAGES];
    VkWriteDescriptorSet   writes[VIO_VK_COMPUTE_MAX_BINDINGS + VIO_VK_COMPUTE_MAX_IMAGES + 2];
    uint32_t write_count = 0, nb = 0, ni = 0;

    for (int i = 0; i < cp->binding_count; i++) {
        vio_vk_compute_binding *b = &cp->bindings[i];
        if (!b->buffer || !b->buffer->buffer) continue;
        if (!vkc_layout_has(cp, (uint32_t)b->slot, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER)) continue;
        binfos[nb].buffer = b->buffer->buffer;
        binfos[nb].offset = 0;
        binfos[nb].range  = VK_WHOLE_SIZE;
        VkWriteDescriptorSet *w = &writes[write_count++];
        memset(w, 0, sizeof(*w));
        w->sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w->dstSet          = set;
        w->dstBinding      = (uint32_t)b->slot;
        w->descriptorCount = 1;
        w->descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w->pBufferInfo     = &binfos[nb++];
    }
    for (int i = 0; i < cp->image_count; i++) {
        vio_vk_compute_image *im = &cp->images[i];
        if (!im->tex || !im->tex->view) continue;
        if (!vkc_layout_has(cp, (uint32_t)im->slot, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)) continue;
        iinfos[ni].sampler     = VK_NULL_HANDLE;
        iinfos[ni].imageView   = im->tex->view;
        iinfos[ni].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        VkWriteDescriptorSet *w = &writes[write_count++];
        memset(w, 0, sizeof(*w));
        w->sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w->dstSet          = set;
        w->dstBinding      = (uint32_t)im->slot;
        w->descriptorCount = 1;
        w->descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        w->pImageInfo      = &iinfos[ni++];
    }
    if (params_buf) {
        binfos[nb].buffer = params_buf;
        binfos[nb].offset = params_off;
        binfos[nb].range  = (VkDeviceSize)cp->params_size;
        VkWriteDescriptorSet *w = &writes[write_count++];
        memset(w, 0, sizeof(*w));
        w->sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w->dstSet          = set;
        w->dstBinding      = (uint32_t)cp->params_binding;
        w->descriptorCount = 1;
        w->descriptorType  = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        w->pBufferInfo     = &binfos[nb++];
    }
    VkWriteDescriptorSetAccelerationStructureKHR accel_write = {0};
    VkAccelerationStructureKHR accel_handle = (VkAccelerationStructureKHR)vio_vk.bound_accel;
    if (cp->accel_binding >= 0 && accel_handle) {
        accel_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
        accel_write.accelerationStructureCount = 1;
        accel_write.pAccelerationStructures = &accel_handle;
        VkWriteDescriptorSet *w = &writes[write_count++];
        memset(w, 0, sizeof(*w));
        w->sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w->pNext           = &accel_write;
        w->dstSet          = set;
        w->dstBinding      = (uint32_t)cp->accel_binding;
        w->descriptorCount = 1;
        w->descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    }
    if (write_count > 0) vkUpdateDescriptorSets(vio_vk.device, write_count, writes, 0, NULL);

    uint32_t gx = cmd->group_count_x > 0 ? (uint32_t)cmd->group_count_x : 1;
    uint32_t gy = cmd->group_count_y > 0 ? (uint32_t)cmd->group_count_y : 1;
    uint32_t gz = cmd->group_count_z > 0 ? (uint32_t)cmd->group_count_z : 1;

    /* Earlier work that reads or writes the same resources (draws sampling the
     * image, an earlier dispatch) before the kernel; the kernel's writes before
     * whatever comes later - draws, indirect arguments, vertex fetch, copies and
     * the host map in read_buffer. Storage images stay in GENERAL. */
    VkMemoryBarrier pre = {0};
    pre.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    pre.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT;
    pre.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    VkMemoryBarrier post = {0};
    post.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    post.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    post.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_INDIRECT_COMMAND_READ_BIT |
                         VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT |
                         VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_HOST_READ_BIT;
    VkPipelineStageFlags graphics_and_compute = VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT | VK_PIPELINE_STAGE_VERTEX_INPUT_BIT |
                                                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (vio_vk.tessellation_supported) {
        graphics_and_compute |= VK_PIPELINE_STAGE_TESSELLATION_CONTROL_SHADER_BIT |
                                VK_PIPELINE_STAGE_TESSELLATION_EVALUATION_SHADER_BIT;
    }
    if (vio_vk.geometry_supported) graphics_and_compute |= VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT;

    if (in_frame) {
        VkCommandBuffer fcmd = vio_vk.frames[vio_vk.current_frame].cmd_buf;
        /* A dispatch cannot run inside a render pass: close it, dispatch, then
         * resume the same target with LOAD (viewports restored). */
        int had_pass = vio_vk.in_pass;
        VkViewport vp[16];
        VkRect2D sc[16];
        uint32_t vp_count = vio_vk.cur_vp_count ? vio_vk.cur_vp_count : 1;
        if (vp_count > 16) vp_count = 16;
        memcpy(vp, vio_vk.cur_vp, sizeof(VkViewport) * vp_count);
        memcpy(sc, vio_vk.cur_sc, sizeof(VkRect2D) * vp_count);
        vio_vk_pass_end(fcmd);
        vio_vk_pipeline_barrier(fcmd, graphics_and_compute | VK_PIPELINE_STAGE_HOST_BIT,
                             VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &pre, 0, NULL, 0, NULL);
        vkCmdBindPipeline(fcmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp->pipeline);
        vkCmdBindDescriptorSets(fcmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp->pipeline_layout, 0, 1, &set, 0, NULL);
        if (cp->uses_bindless)
            vkCmdBindDescriptorSets(fcmd, VK_PIPELINE_BIND_POINT_COMPUTE, cp->pipeline_layout, 1, 1, &vio_vk.bindless_set, 0, NULL);
        vkCmdDispatch(fcmd, gx, gy, gz);
        vio_vk_pipeline_barrier(fcmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                             graphics_and_compute | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &post, 0, NULL, 0, NULL);
        if (had_pass) {
            vio_vk_resume_pass(fcmd);
            memcpy(vio_vk.cur_vp, vp, sizeof(VkViewport) * vp_count);
            memcpy(vio_vk.cur_sc, sc, sizeof(VkRect2D) * vp_count);
            vio_vk.cur_vp_count = vp_count;
            vkCmdSetViewport(fcmd, 0, 1, &vp[0]);
            vkCmdSetScissor(fcmd, 0, 1, &sc[0]);
        }
        vkc_async_open = 1;
        return;
    }

    /* Synchronous: transient one-time-submit command buffer, fenced. */
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cbuf = VK_NULL_HANDLE;
    if (vulkan_begin_transient_commands(&pool, &cbuf) != 0) { vkc_pools_reset(VKC_SYNC_SLOT); return; }
    vio_vk_pipeline_barrier(cbuf, graphics_and_compute | VK_PIPELINE_STAGE_HOST_BIT,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &pre, 0, NULL, 0, NULL);
    vkCmdBindPipeline(cbuf, VK_PIPELINE_BIND_POINT_COMPUTE, cp->pipeline);
    vkCmdBindDescriptorSets(cbuf, VK_PIPELINE_BIND_POINT_COMPUTE, cp->pipeline_layout, 0, 1, &set, 0, NULL);
    if (cp->uses_bindless)
        vkCmdBindDescriptorSets(cbuf, VK_PIPELINE_BIND_POINT_COMPUTE, cp->pipeline_layout, 1, 1, &vio_vk.bindless_set, 0, NULL);
    vkCmdDispatch(cbuf, gx, gy, gz);
    vio_vk_pipeline_barrier(cbuf, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         graphics_and_compute | VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &post, 0, NULL, 0, NULL);
    /* End + submit on a fence + BLOCK until complete. The set's pool is free
     * again afterwards. */
    vulkan_submit_transient_commands(pool, cbuf);
    vkc_pools_reset(VKC_SYNC_SLOT);
}

/* GPU->CPU readback of a storage buffer. Async dispatches are waited for first;
 * the dispatch barriers make the writes visible to the host, and the buffer is
 * HOST_COHERENT, so map + memcpy is enough. */
/* Fragment storage buffers (A15): the 3D path's storage table (the stages share
 * the GLSL binding space); while one is bound, readbacks wait for the draws. */
static int vk_fs_storage_bound[VIO_MAX_FRAGMENT_STORAGE];

static int vulkan_bind_fragment_storage(void *backend_buffer, int binding)
{
    if (binding < 0 || binding >= VIO_MAX_FRAGMENT_STORAGE) return -1;
    vio_vk3d_bind_storage_buffer(backend_buffer, binding, 1, 0, 4);
    vk_fs_storage_bound[binding] = backend_buffer != NULL;
    vio_vk.fs_storage_active = 0;
    for (int i = 0; i < VIO_MAX_FRAGMENT_STORAGE; i++) if (vk_fs_storage_bound[i]) vio_vk.fs_storage_active = 1;
    return 0;
}

static size_t vulkan_read_buffer(void *backend_buffer, void *out, size_t size)
{
    vio_vulkan_compute_buffer *buf = (vio_vulkan_compute_buffer *)backend_buffer;
    if (!buf || !buf->buffer || !out || size == 0 || !vio_vk.initialized || !vio_vk.vma_allocator)
        return 0;
    if (vio_vk.fs_storage_active || vio_vk.fs_storage_pending) {
        /* Draws may have written it (A15): the frame so far, or every submitted one. */
        if (vio_vk.in_frame) vio_vk_flush_frame();
        else vkQueueWaitIdle(vio_vk.graphics_queue);
        vio_vk.fs_storage_pending = 0;
    }
    vulkan_compute_wait();

    size_t n = size < (size_t)buf->size ? size : (size_t)buf->size;
    void *mapped = vio_vma_map(vio_vk.vma_allocator, buf->allocation);
    if (!mapped) {
        php_error_docref(NULL, E_WARNING, "Vulkan: read_buffer map failed");
        return 0;
    }
    memcpy(out, mapped, n);
    vio_vma_unmap(vio_vk.vma_allocator, buf->allocation);
    return n;
}

/* Submit what the open frame recorded so far, wait for it and reopen the frame
 * command buffer with the same pass (LOAD). Used by vio_compute_wait inside a
 * frame. The acquire semaphore is waited by the first submit only. */
/* Fragment-stage storage writes (A15) visible to the host and to later work. */
void vio_vk_fs_storage_host_barrier(VkCommandBuffer cmd)
{
    if (!vio_vk.fs_storage_active) return;
    VkMemoryBarrier mb = {0};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_READ_BIT;
    vio_vk_pipeline_barrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &mb, 0, NULL, 0, NULL);
    vio_vk.fs_storage_pending = 1;
}

void vio_vk_flush_frame(void)
{
    if (!vio_vk.in_frame) return;
    vio_vk_frame *f = &vio_vk.frames[vio_vk.current_frame];
    VkCommandBuffer cmd = f->cmd_buf;
    int had_pass = vio_vk.in_pass;
    VkViewport vp[16];
    VkRect2D sc[16];
    uint32_t vp_count = vio_vk.cur_vp_count ? vio_vk.cur_vp_count : 1;
    if (vp_count > 16) vp_count = 16;
    memcpy(vp, vio_vk.cur_vp, sizeof(VkViewport) * vp_count);
    memcpy(sc, vio_vk.cur_sc, sizeof(VkRect2D) * vp_count);
    vio_vk_pass_end(cmd);
    vio_vk_fs_storage_host_barrier(cmd);
    vkEndCommandBuffer(cmd);

    int wait_acquire = !vio_vk.frame_is_offscreen && vio_vk.frame_presentable && !vio_vk.acquire_consumed;
    uint64_t value = vio_vk_submit(cmd, wait_acquire ? f->image_available : VK_NULL_HANDLE,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_NULL_HANDLE);
    if (value) {
        vio_vk_wait_value(value);
        if (wait_acquire) vio_vk.acquire_consumed = 1;
    } else {
        vkDeviceWaitIdle(vio_vk.device);
    }

    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = {0};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd, &bi);
    if (had_pass) {
        vio_vk_resume_pass(cmd);
        memcpy(vio_vk.cur_vp, vp, sizeof(VkViewport) * vp_count);
        memcpy(vio_vk.cur_sc, sc, sizeof(VkRect2D) * vp_count);
        vio_vk.cur_vp_count = vp_count;
        vkCmdSetViewport(cmd, 0, 1, &vp[0]);
        vkCmdSetScissor(cmd, 0, 1, &sc[0]);
    }
}
/* Phase 5 — CPU readback of swapchain content. See the header comment for the
 * full contract. NOTE: unlike D3D12 (which reads its last_presented buffer
 * directly), this RE-ACQUIRES a swapchain image via vkAcquireNextImageKHR and
 * reads that — required for sync correctness (the just-presented image is owned
 * by the presentation engine, which vkDeviceWaitIdle does NOT synchronize; the
 * re-acquire establishes the present->acquire->copy dependency the sync layer
 * needs). The re-acquired buffer holds the most-recent render of that image
 * (the swapchain never clears presented images); under FIFO/vsync with a stable
 * scene that is the just-presented content. It then copies into a HOST_VISIBLE
 * buffer honoring row stride and writes TOP-DOWN RGBA8. The output byte order
 * matches D3D12's R8G8B8A8_UNORM readback (golden-compare parity); since the
 * swapchain is B8G8R8A8_UNORM we swap the B/R bytes per pixel. */
/* Mid-frame capture (headless, swapchain pass open, no render target bound). */
static int vulkan_capture_midframe(void)
{
    if (!vio_vk.headless || vio_vk.frame_is_offscreen || !vio_vk.frame_presentable ||
        vio_vk.current_bound_rt || !vio_vk.in_pass) {
        return -1;
    }
    vio_vk_frame *f = &vio_vk.frames[vio_vk.current_frame];
    VkCommandBuffer cmd = f->cmd_buf;
    vio_vk_pass_end(cmd);
    vio_vk.capture_valid = 0;
    vulkan_capture_frame(cmd);
    vkEndCommandBuffer(cmd);

    uint64_t value = vio_vk_submit(cmd, vio_vk.acquire_consumed ? VK_NULL_HANDLE : f->image_available,
                                   VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_NULL_HANDLE);
    int ok = value != 0;
    if (ok) {
        vio_vk_wait_value(value);
        vio_vk.acquire_consumed = 1;
    } else {
        vkDeviceWaitIdle(vio_vk.device);
    }
    vio_vk.capture_value = 0;   /* the copy above is complete */

    /* Reopen the frame command buffer and resume the swapchain pass (LOAD). */
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = {0};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    vkBeginCommandBuffer(cmd, &bi);
    vio_vk_resume_swapchain_pass(cmd);
    return (ok && vio_vk.capture_valid) ? 0 : -1;
}

int vulkan_read_pixels(int width, int height, void *out_rgba)
{
    if (!vio_vk.initialized || !vio_vk.device || !out_rgba) return -1;
    if (vio_vk.swapchain_image_count == 0 || !vio_vk.swapchain_images) return -1;
    if (vio_vk.in_frame && vulkan_capture_midframe() != 0) {
        php_error_docref(NULL, E_WARNING, "vio_read_pixels: inside a frame Vulkan reads only the swapchain of a headless context with no render target bound");
        return -1;
    }

    /* Headless: the frame copied at end_frame (exactly the last presented image). */
    if (vio_vk.headless && vio_vk.capture_valid && vio_vk.capture_buf) {
        /* Only the submit that copied the newest frame (A36); earlier copies into
         * the same buffer retire before it on the one graphics queue. */
        vio_vk_wait_value(vio_vk.capture_value);
        unsigned char *src = (unsigned char *)vio_vma_map(vio_vk.vma_allocator, vio_vk.capture_alloc);
        if (!src) return -1;
        uint32_t cw = vio_vk.capture_w, ch = vio_vk.capture_h;
        uint32_t rw = (uint32_t)width < cw ? (uint32_t)width : cw;
        uint32_t rh = (uint32_t)height < ch ? (uint32_t)height : ch;
        unsigned char *out = (unsigned char *)out_rgba;
        for (uint32_t y = 0; y < rh; y++) {
            for (uint32_t x = 0; x < rw; x++) {
                const unsigned char *p = src + ((size_t)y * cw + x) * 4;
                unsigned char *d = out + ((size_t)y * (uint32_t)width + x) * 4;
                vk_swapchain_pixel_to_rgba8(p, d);
            }
        }
        vio_vma_unmap(vio_vk.vma_allocator, vio_vk.capture_alloc);
        return 0;
    }

    /* The swapchain must have been created with TRANSFER_SRC (added in
     * create_swapchain when caps allow it); without it vkCmdCopyImageToBuffer
     * is invalid. Bail cleanly rather than tripping the validation layer. */
    if (!(vio_vk.swapchain_format == VK_FORMAT_B8G8R8A8_UNORM ||
          vio_vk.swapchain_format == VK_FORMAT_R8G8B8A8_UNORM ||
          vio_vk.swapchain_format == VK_FORMAT_B8G8R8A8_SRGB ||
          vio_vk.swapchain_format == VK_FORMAT_R8G8B8A8_SRGB ||
          vk_is_10bit(vio_vk.swapchain_format))) {
        php_error_docref(NULL, E_WARNING,
            "vio_read_pixels: unsupported swapchain format %d for readback",
            (int)vio_vk.swapchain_format);
        return -1;
    }

    /* Ensure all rendering (the just-submitted frames) has completed so the
     * source image holds the final pixels: the frames' fences, not the whole
     * device (A36). Outside a frame every in_flight fence is signalled or
     * belongs to a submitted batch (begin_frame resets it only on a path that
     * reaches end_frame). */
    vio_vk_wait_value(vio_vk.timeline_value);

    /* Re-acquire a swapchain image to read from. This is REQUIRED for sync
     * correctness, not just convenience: after vio_end the just-rendered image
     * is in PRESENT_SRC_KHR and was last touched by vkQueuePresentKHR. The
     * presentation engine's read of that image is NOT synchronized by
     * vkDeviceWaitIdle (which only drains the device QUEUES, not the present
     * engine), so transitioning it for a copy directly would be a
     * WRITE_AFTER_PRESENT hazard (flagged by synchronization validation).
     * vkAcquireNextImageKHR signals a semaphore once the presentation engine has
     * released an image; waiting that semaphore in the readback submit
     * establishes the present -> acquire -> copy dependency. The acquired image
     * holds the most recent render of that buffer (the swapchain never clears
     * presented images); with vsync/FIFO and a stable scene this is the same
     * content as the just-presented frame — the Vulkan analog of D3D12's
     * last_presented_frame_idx read. We MUST re-present the acquired image
     * afterwards (an acquire without a matching present leaks acquired images
     * and eventually hangs future acquires — the Phase 4 lesson). */
    const uint32_t sw = vio_vk.swapchain_extent.width;
    const uint32_t sh = vio_vk.swapchain_extent.height;
    if (sw == 0 || sh == 0) return -1;

    VkSemaphore acq_sem = VK_NULL_HANDLE;
    VkSemaphoreCreateInfo sem_info = {0};
    sem_info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    vkCreateSemaphore(vio_vk.device, &sem_info, NULL, &acq_sem);

    VkFence acq_fence = VK_NULL_HANDLE;
    VkFenceCreateInfo afci = {0};
    afci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    vkCreateFence(vio_vk.device, &afci, NULL, &acq_fence);

    uint32_t acq_idx = 0;
    VkResult ar = vkAcquireNextImageKHR(vio_vk.device, vio_vk.swapchain, UINT64_MAX,
                                        acq_sem, acq_fence, &acq_idx);
    if (ar != VK_SUCCESS && ar != VK_SUBOPTIMAL_KHR) {
        /* OUT_OF_DATE (e.g. mid-resize) or error: nothing safe to read. */
        vkDestroyFence(vio_vk.device, acq_fence, NULL);
        vkDestroySemaphore(vio_vk.device, acq_sem, NULL);
        php_error_docref(NULL, E_WARNING,
            "vio_read_pixels: vkAcquireNextImageKHR failed (VkResult %d)", (int)ar);
        return -1;
    }
    /* Wait the acquire fence so the presentation engine has demonstrably
     * released this image before we touch it on the host/device side. */
    vkWaitForFences(vio_vk.device, 1, &acq_fence, VK_TRUE, UINT64_MAX);
    vkDestroyFence(vio_vk.device, acq_fence, NULL);

    if (acq_idx >= vio_vk.swapchain_image_count) acq_idx = 0;
    VkImage src_image = vio_vk.swapchain_images[acq_idx];
    /* Keep current_image_index consistent with the image we now own (acquired
     * but not yet re-presented); the re-present at the end uses it. */
    vio_vk.current_image_index = acq_idx;

    /* Tightly-packed readback buffer: vkCmdCopyImageToBuffer with
     * bufferRowLength=0 packs rows at width*4 with no padding (unlike D3D12's
     * 256-byte-aligned footprint), so the row stride here is exactly sw*4. */
    const VkDeviceSize row_bytes  = (VkDeviceSize)sw * 4;
    const VkDeviceSize buf_bytes  = row_bytes * sh;

    VkBuffer       rb_buf   = VK_NULL_HANDLE;
    void          *rb_alloc = NULL;
    if (vio_vma_create_buffer(vio_vk.vma_allocator, buf_bytes,
                              VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                              VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                              &rb_buf, &rb_alloc) != 0 || !rb_buf) {
        php_error_docref(NULL, E_WARNING,
            "vio_read_pixels: failed to create Vulkan readback buffer");
        return -1;
    }

    /* Transient one-time-submit command buffer (mirrors vulkan_create_texture).
     * Does not touch the frame command buffer. */
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandPoolCreateInfo pool_info = {0};
    pool_info.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.flags            = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    pool_info.queueFamilyIndex = vio_vk.graphics_family;
    if (vkCreateCommandPool(vio_vk.device, &pool_info, NULL, &pool) != VK_SUCCESS) {
        vio_vma_destroy_buffer(vio_vk.vma_allocator, rb_buf, rb_alloc);
        return -1;
    }

    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cmd_alloc = {0};
    cmd_alloc.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cmd_alloc.commandPool        = pool;
    cmd_alloc.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cmd_alloc.commandBufferCount = 1;
    vkAllocateCommandBuffers(vio_vk.device, &cmd_alloc, &cmd);

    VkCommandBufferBeginInfo begin = {0};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &begin);

    /* PRESENT_SRC_KHR -> TRANSFER_SRC_OPTIMAL. The image was left in
     * PRESENT_SRC_KHR by the swapchain render pass's finalLayout. */
    VkImageMemoryBarrier to_src = {0};
    to_src.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    to_src.oldLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    to_src.newLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_src.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_src.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_src.image               = src_image;
    to_src.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    to_src.subresourceRange.levelCount = 1;
    to_src.subresourceRange.layerCount = 1;
    to_src.srcAccessMask       = 0;
    to_src.dstAccessMask       = VK_ACCESS_TRANSFER_READ_BIT;
    vio_vk_pipeline_barrier(cmd,
                         VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_src);

    VkBufferImageCopy copy = {0};
    copy.bufferOffset      = 0;
    copy.bufferRowLength   = 0;  /* tightly packed -> row stride = width*4 */
    copy.bufferImageHeight = 0;
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent.width  = sw;
    copy.imageExtent.height = sh;
    copy.imageExtent.depth  = 1;
    vkCmdCopyImageToBuffer(cmd, src_image,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           rb_buf, 1, &copy);

    /* TRANSFER_SRC_OPTIMAL -> PRESENT_SRC_KHR so the image is back in a
     * presentable layout (the next acquire+pass would otherwise transition from
     * an unexpected layout). */
    VkImageMemoryBarrier to_present = {0};
    to_present.sType               = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    to_present.oldLayout           = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_present.newLayout           = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    to_present.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_present.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_present.image               = src_image;
    to_present.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    to_present.subresourceRange.levelCount = 1;
    to_present.subresourceRange.layerCount = 1;
    to_present.srcAccessMask       = VK_ACCESS_TRANSFER_READ_BIT;
    to_present.dstAccessMask       = 0;
    vio_vk_pipeline_barrier(cmd,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, NULL, 0, NULL, 1, &to_present);

    vkEndCommandBuffer(cmd);


    /* Semaphore signalled by the readback submit and waited by the re-present,
     * so the presentation engine does not read the image until the copy + the
     * transition back to PRESENT_SRC_KHR have completed. */
    VkSemaphore done_sem = VK_NULL_HANDLE;
    vkCreateSemaphore(vio_vk.device, &sem_info, NULL, &done_sem);

    /* Wait the acquire semaphore at TRANSFER (the stage of our first barrier +
     * copy): the present -> acquire -> copy dependency that resolves the
     * WRITE_AFTER_PRESENT hazard. */
    uint64_t rb_value = vio_vk_submit(cmd, acq_sem, VK_PIPELINE_STAGE_2_TRANSFER_BIT, done_sem);
    if (rb_value) vio_vk_wait_value(rb_value); else vkDeviceWaitIdle(vio_vk.device);

    /* Map + copy out. The swapchain is B8G8R8A8_UNORM, so the buffer holds
     * B,G,R,A per pixel; D3D12's readback is R8G8B8A8_UNORM (R,G,B,A). Swap the
     * B/R bytes (index 0 <-> 2) so the output is R,G,B,A — identical to D3D12.
     * If the surface fell back to an R8G8B8A8 format the order already matches,
     * so we copy straight through. The copy is already top-down: image row 0 is
     * the top of the framebuffer and the buffer received rows in order. */
    void *mapped = vio_vma_map(vio_vk.vma_allocator, rb_alloc);
    int rc = 0;
    if (!mapped) {
        php_error_docref(NULL, E_WARNING, "vio_read_pixels: failed to map Vulkan readback buffer");
        rc = -1;
    } else {
        const unsigned char *srcp = (const unsigned char *)mapped;
        unsigned char *dst = (unsigned char *)out_rgba;

        /* Honor the caller's expected dimensions: only write the overlapping
         * region so a width/height mismatch with the actual swapchain extent
         * never overruns out_rgba (sized width*height*4 by the caller). */
        const uint32_t copy_w = ((uint32_t)width  < sw) ? (uint32_t)width  : sw;
        const uint32_t copy_h = ((uint32_t)height < sh) ? (uint32_t)height : sh;
        const size_t   dst_stride = (size_t)width * 4;

        for (uint32_t y = 0; y < copy_h; y++) {
            const unsigned char *srow = srcp + (size_t)y * row_bytes;
            unsigned char       *drow = dst  + (size_t)y * dst_stride;
            for (uint32_t x = 0; x < copy_w; x++) vk_swapchain_pixel_to_rgba8(srow + (size_t)x * 4, drow + (size_t)x * 4);
        }
        vio_vma_unmap(vio_vk.vma_allocator, rb_alloc);
    }

    /* Re-present the acquired image to keep the acquire/present balance (every
     * vkAcquireNextImageKHR must be matched by a present or the swapchain
     * eventually has no acquirable images and the next acquire blocks forever).
     * The image was transitioned back to PRESENT_SRC_KHR by the second barrier;
     * the present waits on done_sem so it does not race the copy/transition.
     * The image content is unchanged by the copy, so re-presenting it shows the
     * same frame again — visually a no-op. */
    VkPresentInfoKHR present_info = {0};
    present_info.sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    present_info.waitSemaphoreCount = 1;
    present_info.pWaitSemaphores    = &done_sem;
    present_info.swapchainCount     = 1;
    present_info.pSwapchains        = &vio_vk.swapchain;
    present_info.pImageIndices      = &acq_idx;
    VkResult pr = vkQueuePresentKHR(vio_vk.present_queue, &present_info);
    if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) {
        vio_vk.swapchain_needs_recreate = 1;
    }
    /* Make sure the present has been consumed before destroying done_sem /
     * acq_sem (a semaphore destroyed while a pending present still references it
     * is a use-after-free). vkDeviceWaitIdle does not wait on the present
     * engine, but vkQueueWaitIdle on the present queue drains the queued present
     * operation's semaphore wait. */
    vkQueueWaitIdle(vio_vk.present_queue);

    vkDestroySemaphore(vio_vk.device, done_sem, NULL);
    vkDestroySemaphore(vio_vk.device, acq_sem, NULL);
    vkDestroyCommandPool(vio_vk.device, pool, NULL); /* frees cmd */
    vio_vma_destroy_buffer(vio_vk.vma_allocator, rb_buf, rb_alloc);

    return rc;
}

static void vulkan_apply_mesh_layout(const vio_mesh_layout *ml)
{
    if (ml) vio_vk.mesh_layout = *ml;
    else vio_vk.mesh_layout.key = 0;
}

static double vulkan_gpu_frame_time(void)
{
    return vio_vk.initialized && vio_vk.ts_pool ? vio_vk.last_gpu_ms : -1.0;
}

static int vulkan_gpu_mark(const char *name)
{
    if (!vio_vk.initialized || !vio_vk.ts_pool || !vio_vk.in_frame) return 0;
    int i = vio_gpu_mark_push(&vio_vk.ts_marks[vio_vk.current_frame], name);
    if (i < 0) return 0;
    vkCmdWriteTimestamp(vio_vk.frames[vio_vk.current_frame].cmd_buf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, vio_vk.ts_pool,
                        (uint32_t)(vio_vk.current_frame * VIO_GPU_TS_PER_FRAME + 2 + i));
    return 1;
}

static const vio_gpu_mark_result *vulkan_gpu_marks(void)
{
    return vio_vk.initialized && vio_vk.ts_pool && vio_vk.ts_result_valid ? &vio_vk.ts_result : NULL;
}

/* VIO_FEATURE_COOPERATIVE_MATRIX: the shapes read at device creation. */
static int vulkan_cooperative_matrix_shapes(vio_coopmat_shape *out, int max)
{
    if (!vio_vk.device || !out) return 0;
    int n = vio_vk.coopmat_shape_count < max ? vio_vk.coopmat_shape_count : max;
    memcpy(out, vio_vk.coopmat_shapes, (size_t)n * sizeof(*out));
    return n;
}

static int vulkan_supports_feature(vio_feature feature)
{
    switch (feature) {
        case VIO_FEATURE_COMPUTE:      return 1;
        case VIO_FEATURE_STORAGE_IMAGE: return 1; /* STORAGE_IMAGE descriptors from the kernel's reflection, images kept in GENERAL */
        /* Native SPIR-V stages: no transpiler limitation as on D3D, only the
         * device features (every desktop GPU; MoltenVK lacks geometry). */
        case VIO_FEATURE_TESSELLATION: return vio_vk3d_available() && vio_vk.device && vio_vk.tessellation_supported;
        case VIO_FEATURE_GEOMETRY:     return vio_vk3d_available() && vio_vk.device && vio_vk.geometry_supported;
        /* geometryShader implies maxGeometryShaderInvocations >= 32 (spec minimum). */
        case VIO_FEATURE_GEOMETRY_INSTANCING: return vio_vk3d_available() && vio_vk.device && vio_vk.geometry_supported;
        case VIO_FEATURE_3D_PIPELINE:  return vio_vk3d_available(); /* GAP-PHASE5 Block 10 */
        case VIO_FEATURE_MESH_SHADER:  return vio_vk3d_available() && vio_vk.device && vio_vk.mesh_supported; /* VK_EXT_mesh_shader */
        case VIO_FEATURE_COOPERATIVE_MATRIX: return vio_vk.device && vio_vk.coopmat_shape_count > 0; /* VK_KHR_cooperative_matrix */
        case VIO_FEATURE_LONG_VECTOR: return vio_vk.device && vio_vk.long_vector_supported; /* VK_EXT_shader_long_vector */
        case VIO_FEATURE_SHADER_EXECUTION_REORDER: return vio_vk.device && vio_vk.ser_supported && vio_vk.rt_pipeline_supported;
        case VIO_FEATURE_OPACITY_MICROMAP: return vio_vk.device && vio_vk.omm_supported && vio_vk.rt_pipeline_supported;
        case VIO_FEATURE_RAYTRACING:   return vio_vk3d_available() && vio_vk.device && vio_vk.rt_pipeline_supported; /* VK_KHR_ray_tracing_pipeline */
        case VIO_FEATURE_MULTIVIEW:    return vio_vk3d_available() && vio_vk.device && vio_vk.multiview_supported; /* VkRenderPassMultiviewCreateInfo */
        case VIO_FEATURE_MULTIVIEW_GEOMETRY:     return vio_vk3d_available() && vio_vk.device && vio_vk.multiview_geometry;
        case VIO_FEATURE_MULTIVIEW_TESSELLATION: return vio_vk3d_available() && vio_vk.device && vio_vk.multiview_tessellation;
        case VIO_FEATURE_RAY_QUERY:    return vio_vk3d_available() && vio_vk.device && vio_vk.ray_query_supported; /* VK_KHR_ray_query */
        case VIO_FEATURE_READ_PIXELS:  return 1; /* vkCmdCopyImageToBuffer readback of a RE-ACQUIRED swapchain image (see vulkan_read_pixels); requires the swapchain's TRANSFER_SRC usage added in create_swapchain */
        case VIO_FEATURE_INSTANCED_DRAW: return vio_vk3d_available(); /* per-instance binding 1 from the frame ring */
        case VIO_FEATURE_RENDER_TARGET:       return 1; /* offscreen RT + render-to-texture (Phase 3) */
        case VIO_FEATURE_RENDER_TARGET_HDR:   return vio_vk3d_available(); /* R16G16B16A16_SFLOAT colour target */
        case VIO_FEATURE_RENDER_TARGET_DEPTH: return vio_vk3d_available(); /* depth-only target, sampled (compare sampler) */
        case VIO_FEATURE_RENDER_TARGET_DEPTH_SAMPLE: return vio_vk3d_available(); /* SAMPLED depth resting in DEPTH_STENCIL_READ_ONLY */
        case VIO_FEATURE_RENDER_TARGET_STORAGE: return vio_vk3d_available(); /* STORAGE colour images resting in GENERAL */
        case VIO_FEATURE_UPSCALER_NATIVE:       return vulkan_upscaler_any();  /* FSR 3.1 runtime found + accepts the device */
        case VIO_FEATURE_UPSCALER_PREPARE:      return vulkan_upscaler_prepare_possible();  /* a provider with prepare slots that does not refuse */
        case VIO_FEATURE_RENDER_TARGET_MSAA:  return vio_vk3d_available(); /* multisampled attachments resolved by the pass (Block 10b) */
        case VIO_FEATURE_STENCIL:             return vio_vk3d_available() && (!vio_vk.device || vio_vk.depth_has_stencil); /* D32S8 / D24S8 attachments */
        case VIO_FEATURE_GPU_TIMESTAMP:       return vio_vk.ts_pool != VK_NULL_HANDLE; /* vkCmdWriteTimestamp per frame */
        case VIO_FEATURE_CUBEMAP:      return vio_vk3d_available(); /* 6-layer cube image, samplerCube (Block 10b) */
        case VIO_FEATURE_DEPTH_BIAS:   return vio_vk3d_available(); /* rasterization depthBias */
        case VIO_FEATURE_SCISSOR:      return 1;
        case VIO_FEATURE_TEXTURE_SWIZZLE: return 1; /* VkComponentMapping */
        case VIO_FEATURE_NATIVE_2D_BATCH: return 1; /* Vulkan 2D path (shapes/sprites/text) */
        case VIO_FEATURE_TEXTURE_3D:   return 1; /* VK_IMAGE_TYPE_3D */
        case VIO_FEATURE_VERTEX_STORAGE: return vio_vk3d_available(); /* storage bindings 18.. in the vertex stage */
        case VIO_FEATURE_FRAGMENT_STORAGE:
        case VIO_FEATURE_SAMPLER_FEEDBACK_GLSL: return vio_vk3d_available() && vio_vk.fragment_stores;
        case VIO_FEATURE_INDIRECT_DRAW:  return vio_vk3d_available(); /* vkCmdDraw(Indexed)Indirect (GAP-PHASE5 Block 8) */
        case VIO_FEATURE_RENDER_TARGET_CUBE: return vio_vk3d_available(); /* framebuffer per (face, level) (Block 10b) */
        case VIO_FEATURE_RENDER_TARGET_LAYERED: return vio_vk3d_available(); /* array / depth-cube images, framebuffer per layer */
        case VIO_FEATURE_LAYERED_RENDER: return vio_vk3d_available();        /* framebuffer with layers = N, gl_Layer in the GS */
        case VIO_FEATURE_VERTEX_LAYER:   return vio_vk3d_available() && vio_vk.device && vio_vk.vertex_layer_supported;
        case VIO_FEATURE_MULTI_VIEWPORT: return vio_vk3d_available() && vio_vk.device && vio_vk.max_viewports > 1;
        case VIO_FEATURE_MRT:            return vio_vk3d_available(); /* up to VIO_MAX_COLOR_ATTACHMENTS colour attachments (Block 10b) */
        case VIO_FEATURE_MIPMAP_GEN:     return vio_vk3d_available(); /* vkCmdBlitImage chain (Block 10b) */
        case VIO_FEATURE_TEXTURE_ARRAY:  return vio_vk3d_available(); /* 2D array views, stored chains (Block 10c) */
        case VIO_FEATURE_TEXTURE_SRGB:   return vio_vk3d_available(); /* _SRGB formats; sampled + linear blit are mandatory for them */
        case VIO_FEATURE_TEXTURE_COMPRESSION_BC: return vio_vk3d_available() && (!vio_vk.device || vio_vk.bc_supported); /* textureCompressionBC */
        case VIO_FEATURE_TEXTURE_COMPRESSION_ASTC: return vio_vk3d_available() && vio_vk.device && vio_vk.astc_supported; /* textureCompressionASTC_LDR */
        case VIO_FEATURE_DEPTH_MIPMAPS: return vio_vk3d_available() && vio_vk.device != VK_NULL_HANDLE;   /* vio_vk_generate_depth_mips (A26) */
        case VIO_FEATURE_SHADING_RATE:   return vio_vk3d_available() && vio_vk.vrs_supported; /* VK_KHR_fragment_shading_rate, pipeline rate */
        case VIO_FEATURE_SHADING_RATE_PRIMITIVE: return vio_vk3d_available() && vio_vk.vrs_supported && vio_vk.vrs_primitive;
        case VIO_FEATURE_SHADING_RATE_IMAGE: return vio_vk3d_available() && vio_vk.vrs_supported && vio_vk.vrs_attachment;   /* A18 */
        case VIO_FEATURE_SUBGROUP:       return vio_vk.device && vio_vk.subgroup_supported; /* core 1.1 subgroup properties, compute + fragment */
        case VIO_FEATURE_SUBGROUP_QUAD:  return vio_vk.device && vio_vk.subgroup_quad_supported;
        case VIO_FEATURE_BARYCENTRICS:   return vio_vk.device && vio_vk.barycentrics_supported; /* VK_KHR_fragment_shader_barycentric */
        case VIO_FEATURE_ATOMIC64:       return vio_vk.device && vio_vk.atomic64_supported; /* VK_KHR_shader_atomic_int64 */
        case VIO_FEATURE_BINDLESS:       return vio_vk3d_available() && vio_vk.device && vio_vk.bindless_supported; /* descriptor indexing, Set 1 */
        case VIO_FEATURE_SHADER_FLOAT16: return vio_vk.device && vio_vk.float16_supported;   /* shaderFloat16 */
        case VIO_FEATURE_BASE_VERTEX:    return vio_vk3d_available() && vio_vk.device && vio_vk.draw_parameters_supported;
        case VIO_FEATURE_COMPUTE_DERIVATIVES: return vio_vk.device && vio_vk.compute_derivatives_supported;
        case VIO_FEATURE_HDR_OUTPUT:     return vio_vk.device && vio_vk.hdr10_capable; /* 10-bit surface format, ST 2084 via VK_EXT_swapchain_colorspace (Block 10d) */
        default: return 0;
    }
}

static const vio_backend vulkan_backend = {
    .name              = "vulkan",
    .api_version       = VIO_BACKEND_API_VERSION,
    .init              = vulkan_init,
    .shutdown          = vulkan_shutdown,
    .create_surface    = vulkan_create_surface,
    .destroy_surface   = vulkan_destroy_surface,
    .resize            = vulkan_resize,
    .create_pipeline   = vio_vk3d_create_pipeline,
    .destroy_pipeline  = vio_vk3d_destroy_pipeline,
    .bind_pipeline     = vio_vk3d_bind_pipeline,
    .create_buffer     = vulkan_create_buffer,
    .update_buffer     = vulkan_update_buffer,
    .destroy_buffer    = vulkan_destroy_buffer,
    .release_mesh_buffers = 1,
    .create_texture    = vulkan_create_texture,
    .update_texture    = vulkan_update_texture,
    .create_texture_3d = vulkan_create_texture,  /* depth-aware: desc->depth > 0 => 3D */
    .destroy_texture   = vulkan_destroy_texture,
    .compile_shader    = vio_vk3d_compile_shader,
    .destroy_shader_obj = vio_vk3d_destroy_shader_obj,
    .begin_frame       = vulkan_begin_frame,
    .end_frame         = vulkan_end_frame,
    .draw              = vio_vk3d_draw,
    .draw_indexed      = vio_vk3d_draw_indexed,
    .set_viewport      = vio_vk3d_set_viewport,
    .set_viewports     = vio_vk3d_set_viewports,
    .bind_texture      = vio_vk3d_bind_texture,
    .push_cbuffers     = vio_vk3d_push_cbuffers,
    .bind_stage_constants = vio_vk3d_bind_stage_constants,
    .gpu_info          = vulkan_gpu_info,
    .describe          = vulkan_describe,
    .enumerate_adapters = vulkan_enumerate_adapters,
    .draw_mesh_instanced = vio_vk3d_draw_mesh_instanced,
    .bind_storage_buffer = vio_vk3d_bind_storage_buffer,
    .bind_fragment_storage = vulkan_bind_fragment_storage,
    .draw_instanced_from_storage = vio_vk3d_draw_instanced_from_storage,
    .draw_mesh_tasks          = vio_vk3d_draw_mesh_tasks,
    .draw_mesh_tasks_indirect = vio_vk3d_draw_mesh_tasks_indirect,
    .cooperative_matrix_shapes = vulkan_cooperative_matrix_shapes,
    .draw_indirect     = vio_vk3d_draw_indirect,
    .read_render_target = vio_vk_read_render_target,
    .bind_render_target_face = vio_vk_bind_render_target_face,
    .render_target_cubemap = vio_vk_render_target_cubemap,
    .generate_mipmaps  = vio_vk_generate_mipmaps,
    .upload_cubemap    = vio_vk_upload_cubemap,
    .destroy_cubemap   = vio_vk_destroy_cubemap,
    .bind_cubemap      = vio_vk_bind_cubemap,
    .set_shading_rate  = vio_vk_set_shading_rate,
    .set_shading_rate_image = vulkan_set_shading_rate_image,
    .begin_bundle      = vio_vk3d_begin_bundle,
    .end_bundle        = vio_vk3d_end_bundle,
    .draw_bundle       = vio_vk3d_draw_bundle,
    .destroy_bundle    = vio_vk3d_destroy_bundle,
    .bundle_method     = vulkan_bundle_method,
    .rt_origin_top     = 1,
    .clip_z_remap      = 1,
    .texture_limits    = vulkan_texture_limits,
    .uniform_block_limit = vulkan_uniform_block_limit,
    .set_frame_present = vulkan_set_frame_present,
    .create_swapchain  = vulkan_create_swapchain,
    .set_swapchain     = vulkan_set_swapchain,
    .destroy_swapchain = vulkan_destroy_swapchain,
    .upscaler_supported           = vulkan_upscaler_supported,
    .upscaler_create              = vulkan_upscaler_create,
    .upscaler_dispatch            = vulkan_upscaler_dispatch,
    .upscaler_query               = vulkan_upscaler_query,
    .upscaler_destroy             = vulkan_upscaler_destroy,
    .upscaler_device_requirements = vulkan_upscaler_device_requirements,
    .upscaler_render_size         = vulkan_upscaler_render_size,
    .upscaler_prepare             = vulkan_upscaler_prepare,
    .upscaler_state               = vulkan_upscaler_state,
    .upscaler_timings             = vulkan_upscaler_timings,
    .shading_rate_tile_size = vulkan_shading_rate_tile_size,
    .swapchain_info    = vulkan_swapchain_info,
    .bindless_set      = vulkan_bindless_set,
    .present           = vulkan_present,
    .clear             = vulkan_clear,
    .gpu_flush         = NULL,
    .dispatch_compute  = vulkan_dispatch_compute,
    /* GPU compute primitive (SDF voxelization). The device's graphics queue
     * family is compute-capable (the Vulkan spec guarantees any graphics-capable
     * queue family also supports compute), so these run on vio_vk.graphics_queue. */
    .create_compute_pipeline  = vulkan_create_compute_pipeline,
    .destroy_compute_pipeline = vulkan_destroy_compute_pipeline,
    .compute_bind_buffer      = vulkan_compute_bind_buffer,
    .compute_bind_image       = vulkan_compute_bind_image,
    .compute_wait             = vulkan_compute_wait,
    .compute_set_uniforms     = vulkan_compute_set_uniforms,
    .read_buffer              = vulkan_read_buffer,
    .supports_feature  = vulkan_supports_feature,
    .apply_mesh_layout = vulkan_apply_mesh_layout,
    .gpu_frame_time    = vulkan_gpu_frame_time,
    .gpu_mark          = vulkan_gpu_mark,
    .gpu_marks         = vulkan_gpu_marks,
    .destroy_texture_obj = vulkan_destroy_texture_obj,
    .destroy_buffer_obj  = vulkan_destroy_buffer_obj,
    .destroy_font_atlas  = vulkan_destroy_font_atlas,
    .update_font_atlas   = vulkan_update_font_atlas,
    /* Offscreen render targets (Phase 3). create_render_target is invoked
     * directly from the HAVE_VULKAN branch of ZEND_FUNCTION(vio_render_target)
     * (the create dispatch gates the vtable call by backend name, like d3d12);
     * destroy_render_target is the one the RT free handler calls via
     * rt->backend->destroy_render_target. The mid-frame bind/unbind recording is
     * driven from php_vio.c via vulkan_record_bind/unbind_render_target() (the
     * in_frame-vs-pending decision lives there), so the bind/unbind vtable slots
     * are intentionally left NULL — same as d3d11/d3d12. */
    .create_render_target  = vulkan_create_render_target,
    .destroy_render_target = vulkan_destroy_render_target,
    .create_acceleration_structure  = vulkan_create_acceleration_structure,
    .update_acceleration_structure  = vulkan_update_acceleration_structure,
    .destroy_acceleration_structure = vulkan_destroy_acceleration_structure,
    .bind_acceleration_structure    = vulkan_bind_acceleration_structure,
    .create_rt_pipeline             = vulkan_create_rt_pipeline,
    .destroy_rt_pipeline            = vulkan_destroy_rt_pipeline,
    .trace_rays                     = vulkan_trace_rays,
};

void vio_backend_vulkan_register(void)
{
    vio_register_backend(&vulkan_backend);
}

#endif /* HAVE_VULKAN */
