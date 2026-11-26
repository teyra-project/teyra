// Teyra Vulkan provider shim. See vulkan.h for the bounded C ABI contract.
//
// The shim is deliberately a flat, allocation-explicit wrapper over one
// logical Vulkan device. It owns Vulkan objects but no Teyra state, thread,
// callback into Teyra code, hidden submit or hidden barrier. The caller owns
// frame rings, descriptor arenas, upload rings and every explicit transition.
#if defined(__APPLE__)
#define VK_USE_PLATFORM_METAL_EXT 1
#endif
#include <vulkan/vulkan.h>
#if defined(__APPLE__)
#include <vulkan/vulkan_metal.h>
#endif

#include "vulkan.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TEYRA_VK_MAGIC_INSTANCE 0x56594b49u
#define TEYRA_VK_MAGIC_DEVICE 0x56594b44u
#define TEYRA_VK_MAGIC_SURFACE 0x56594b53u
#define TEYRA_VK_MAGIC_SWAPCHAIN 0x56594b57u
#define TEYRA_VK_MAGIC_BUFFER 0x56594b42u
#define TEYRA_VK_MAGIC_TEXTURE 0x56594b54u
#define TEYRA_VK_MAGIC_SAMPLER 0x56594b4du
#define TEYRA_VK_MAGIC_SHADER 0x56594b48u
#define TEYRA_VK_MAGIC_LAYOUT 0x56594b4cu
#define TEYRA_VK_MAGIC_POOL 0x56594b50u
#define TEYRA_VK_MAGIC_SET 0x56594b45u
#define TEYRA_VK_MAGIC_PASS 0x56594b52u
#define TEYRA_VK_MAGIC_FRAMEBUFFER 0x56594b46u
#define TEYRA_VK_MAGIC_PIPELINE 0x56594b70u
#define TEYRA_VK_MAGIC_CMDPOOL 0x56594b43u
#define TEYRA_VK_MAGIC_CMD 0x56594b63u
#define TEYRA_VK_MAGIC_FENCE 0x56594b66u
#define TEYRA_VK_MAGIC_SEMAPHORE 0x56594b73u
#define TEYRA_VK_MAGIC_QUERY 0x56594b71u
#define TEYRA_VK_MAGIC_CACHE 0x56594b61u

static _Thread_local char g_error[TEYRA_VK_ERROR_BYTES];
static _Thread_local uint32_t g_validation_serial;

static void clear_error(void) { g_error[0] = '\0'; }

static int32_t fail(int32_t status, const char *format, ...) {
    va_list args;
    va_start(args, format);
    vsnprintf(g_error, sizeof(g_error), format, args);
    va_end(args);
    return status;
}

static int32_t status_from_vk(VkResult result, const char *what) {
    switch (result) {
        case VK_SUCCESS:
        case VK_SUBOPTIMAL_KHR:
            return TEYRA_VK_OK;
        case VK_NOT_READY:
        case VK_TIMEOUT:
            return TEYRA_VK_TIMEOUT;
        case VK_ERROR_OUT_OF_HOST_MEMORY:
            return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "%s: out of host memory", what);
        case VK_ERROR_OUT_OF_DEVICE_MEMORY:
            return fail(TEYRA_VK_OUT_OF_DEVICE_MEMORY, "%s: out of device memory", what);
        case VK_ERROR_INITIALIZATION_FAILED:
            return fail(TEYRA_VK_INITIALIZATION_FAILED, "%s: initialization failed", what);
        case VK_ERROR_DEVICE_LOST:
            return fail(TEYRA_VK_DEVICE_LOST, "%s: device lost", what);
        case VK_ERROR_LAYER_NOT_PRESENT:
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "%s: layer not present", what);
        case VK_ERROR_EXTENSION_NOT_PRESENT:
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "%s: extension not present", what);
        case VK_ERROR_FEATURE_NOT_PRESENT:
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "%s: feature not present", what);
        case VK_ERROR_INCOMPATIBLE_DRIVER:
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "%s: incompatible driver", what);
        case VK_ERROR_TOO_MANY_OBJECTS:
            return fail(TEYRA_VK_TOO_MANY_OBJECTS, "%s: too many objects", what);
        case VK_ERROR_FORMAT_NOT_SUPPORTED:
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "%s: format not supported", what);
        case VK_ERROR_SURFACE_LOST_KHR:
            return fail(TEYRA_VK_SURFACE_LOST, "%s: surface lost", what);
        case VK_ERROR_OUT_OF_DATE_KHR:
            return fail(TEYRA_VK_SURFACE_OUT_OF_DATE, "%s: surface out of date", what);
        case VK_ERROR_MEMORY_MAP_FAILED:
            return fail(TEYRA_VK_INVALID_ARGUMENT, "%s: memory map failed", what);
        default:
            return fail(TEYRA_VK_INTERNAL, "%s: Vulkan result %d", what, (int)result);
    }
}

static int ok_or_fail(VkResult result, const char *what) {
    if (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) return TEYRA_VK_OK;
    return status_from_vk(result, what);
}

static int has_extension(const VkExtensionProperties *properties, uint32_t count, const char *name) {
    uint32_t index = 0;
    while (index < count) {
        if (strcmp(properties[index].extensionName, name) == 0) return 1;
        index += 1;
    }
    return 0;
}

static int has_layer(const VkLayerProperties *properties, uint32_t count, const char *name) {
    uint32_t index = 0;
    while (index < count) {
        if (strcmp(properties[index].layerName, name) == 0) return 1;
        index += 1;
    }
    return 0;
}

static int depth_format_aspect(VkFormat format) {
    switch (format) {
        case VK_FORMAT_D16_UNORM:
        case VK_FORMAT_X8_D24_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT:
            return VK_IMAGE_ASPECT_DEPTH_BIT;
        case VK_FORMAT_S8_UINT:
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
            return VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        default:
            return 0;
    }
}

static VkImageAspectFlags image_aspect(VkFormat format) {
    const int depth = depth_format_aspect(format);
    if (depth != 0) return (VkImageAspectFlags)depth;
    return VK_IMAGE_ASPECT_COLOR_BIT;
}

static uint32_t mip_count_for(uint32_t width, uint32_t height, uint32_t depth) {
    uint32_t largest = width > height ? width : height;
    if (depth > largest) largest = depth;
    uint32_t levels = 1;
    while (largest > 1 && levels < 15) { largest >>= 1; levels += 1; }
    return levels;
}

static uint32_t format_texel_bytes(VkFormat format) {
    switch (format) {
        case VK_FORMAT_R8_UNORM: return 1;
        case VK_FORMAT_R32_SFLOAT:
        case VK_FORMAT_R32_UINT:
        case VK_FORMAT_B8G8R8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_SRGB:
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_R8G8B8A8_SRGB:
        case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
        case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
        case VK_FORMAT_D32_SFLOAT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
            return 4;
        case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
        case VK_FORMAT_R32G32B32A32_SFLOAT: return 16;
        default: return 4;
    }
}

static uint32_t sample_count_bits(VkSampleCountFlags bits, uint32_t maximum) {
    if (maximum >= 8 && (bits & VK_SAMPLE_COUNT_8_BIT) != 0) return 8;
    if (maximum >= 4 && (bits & VK_SAMPLE_COUNT_4_BIT) != 0) return 4;
    if (maximum >= 2 && (bits & VK_SAMPLE_COUNT_2_BIT) != 0) return 2;
    return 1;
}

// ---------------------------------------------------------------------------
// Instance
// ---------------------------------------------------------------------------

struct teyra_vk_instance {
    uint32_t magic;
    VkInstance handle;
    uint32_t api_version;
    int validation;
    int debug_utils;
    uint32_t validation_messages;
    VkDebugUtilsMessengerEXT messenger;
    PFN_vkDestroyDebugUtilsMessengerEXT destroy_messenger;
    PFN_vkCreateMetalSurfaceEXT create_metal_surface;
    PFN_vkDestroySurfaceKHR destroy_surface;
    PFN_vkGetPhysicalDeviceFeatures2 get_features2;
    PFN_vkGetPhysicalDeviceProperties2 get_properties2;
    PFN_vkGetPhysicalDeviceMemoryProperties2 get_memory_properties2;
    uint32_t physical_count;
    VkPhysicalDevice physical[TEYRA_VK_MAX_DEVICES];
};

static VKAPI_ATTR VkBool32 VKAPI_CALL validation_callback(
    VkDebugUtilsMessageSeverityFlagBitsEXT severity,
    VkDebugUtilsMessageTypeFlagsEXT types,
    const VkDebugUtilsMessengerCallbackDataEXT *data,
    void *user_data) {
    (void)types;
    teyra_vk_instance *instance = (teyra_vk_instance *)user_data;
    if (instance != NULL && severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        instance->validation_messages += 1;
        g_validation_serial += 1;
        const char *message = data != NULL && data->pMessage != NULL ? data->pMessage : "validation message";
        snprintf(g_error, sizeof(g_error), "validation: %.470s", message);
    }
    return VK_FALSE;
}

uint32_t teyra_vk_abi_version(void) { return TEYRA_VK_ABI_VERSION; }

const char *teyra_vk_status_name(int32_t status) {
    switch (status) {
        case TEYRA_VK_OK: return "ok";
        case TEYRA_VK_INVALID_ARGUMENT: return "invalid_argument";
        case TEYRA_VK_OUT_OF_HOST_MEMORY: return "out_of_host_memory";
        case TEYRA_VK_OUT_OF_DEVICE_MEMORY: return "out_of_device_memory";
        case TEYRA_VK_DEVICE_LOST: return "device_lost";
        case TEYRA_VK_INITIALIZATION_FAILED: return "initialization_failed";
        case TEYRA_VK_UNSUPPORTED_FEATURE: return "unsupported_feature";
        case TEYRA_VK_LIMIT_EXCEEDED: return "limit_exceeded";
        case TEYRA_VK_SURFACE_LOST: return "surface_lost";
        case TEYRA_VK_SURFACE_OUT_OF_DATE: return "surface_out_of_date";
        case TEYRA_VK_TIMEOUT: return "timeout";
        case TEYRA_VK_SHADER_INVALID: return "shader_invalid";
        case TEYRA_VK_PIPELINE_INVALID: return "pipeline_invalid";
        case TEYRA_VK_TOO_MANY_OBJECTS: return "too_many_objects";
        case TEYRA_VK_INTERNAL: return "internal";
        default: return "unknown";
    }
}

int32_t teyra_vk_last_error(char *buffer, uint32_t capacity) {
    if (buffer == NULL || capacity == 0) return -1;
    const size_t length = strlen(g_error);
    const size_t copied = length < (size_t)(capacity - 1) ? length : (size_t)(capacity - 1);
    memcpy(buffer, g_error, copied);
    buffer[copied] = '\0';
    return (int32_t)copied;
}

int32_t teyra_vk_provider_info(uint32_t *out, uint32_t count) {
    clear_error();
    if (out == NULL || count < 4) return fail(TEYRA_VK_INVALID_ARGUMENT, "provider_info needs four output words");
    uint32_t loader_version = VK_MAKE_API_VERSION(0, 1, 0, 0);
    PFN_vkEnumerateInstanceVersion enumerate = (PFN_vkEnumerateInstanceVersion)vkGetInstanceProcAddr(NULL, "vkEnumerateInstanceVersion");
    if (enumerate != NULL) { (void)enumerate(&loader_version); }
    uint32_t layer_count = 0;
    int validation = 0;
    if (vkEnumerateInstanceLayerProperties(&layer_count, NULL) == VK_SUCCESS && layer_count > 0) {
        VkLayerProperties *layers = (VkLayerProperties *)calloc(layer_count, sizeof(VkLayerProperties));
        if (layers != NULL) {
            if (vkEnumerateInstanceLayerProperties(&layer_count, layers) == VK_SUCCESS) {
                validation = has_layer(layers, layer_count, "VK_LAYER_KHRONOS_validation");
            }
            free(layers);
        }
    }
    uint32_t extension_count = 0;
    int debug_utils = 0;
    if (vkEnumerateInstanceExtensionProperties(NULL, &extension_count, NULL) == VK_SUCCESS && extension_count > 0) {
        VkExtensionProperties *extensions = (VkExtensionProperties *)calloc(extension_count, sizeof(VkExtensionProperties));
        if (extensions != NULL) {
            if (vkEnumerateInstanceExtensionProperties(NULL, &extension_count, extensions) == VK_SUCCESS) {
                debug_utils = has_extension(extensions, extension_count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            }
            free(extensions);
        }
    }
    out[0] = loader_version;
    out[1] = (uint32_t)VK_HEADER_VERSION;
    out[2] = validation != 0 ? 1u : 0u;
    out[3] = debug_utils != 0 ? 1u : 0u;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_validation_available(void) {
    uint32_t info[4];
    if (teyra_vk_provider_info(info, 4) != TEYRA_VK_OK) return 0;
    return (int32_t)info[2];
}

int32_t teyra_vk_instance_create(const char *application_name, uint32_t application_version,
                                 uint32_t api_version, int32_t validation, int32_t debug_utils,
                                 const char *const *extensions, uint32_t extension_count,
                                 teyra_vk_instance **out) {
    clear_error();
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "instance_create needs an output handle");
    *out = NULL;
    if (extension_count > 32) return fail(TEYRA_VK_LIMIT_EXCEEDED, "instance extension count exceeds 32");
    if (api_version == 0) api_version = VK_API_VERSION_1_2;
    if (VK_API_VERSION_MAJOR(api_version) > 1 ||
        (VK_API_VERSION_MAJOR(api_version) == 1 && VK_API_VERSION_MINOR(api_version) > 4)) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "requested instance API version is newer than this shim");
    }
    uint32_t available_count = 0;
    VkExtensionProperties *available = NULL;
    if (vkEnumerateInstanceExtensionProperties(NULL, &available_count, NULL) == VK_SUCCESS && available_count > 0) {
        available = (VkExtensionProperties *)calloc(available_count, sizeof(VkExtensionProperties));
        if (available == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "instance extension list allocation failed");
        if (vkEnumerateInstanceExtensionProperties(NULL, &available_count, available) != VK_SUCCESS) {
            free(available);
            return fail(TEYRA_VK_INTERNAL, "instance extension enumeration failed");
        }
    }
    const char *names[40];
    uint32_t name_count = 0;
    uint32_t index = 0;
    while (index < extension_count) {
        if (extensions == NULL || extensions[index] == NULL || extensions[index][0] == '\0') {
            free(available);
            return fail(TEYRA_VK_INVALID_ARGUMENT, "instance extension name is empty");
        }
        if (available != NULL && !has_extension(available, available_count, extensions[index])) {
            free(available);
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "instance extension is unavailable: %s", extensions[index]);
        }
        names[name_count++] = extensions[index];
        index += 1;
    }
    int validation_present = 0;
    if (validation != 0) {
        uint32_t layer_count = 0;
        if (vkEnumerateInstanceLayerProperties(&layer_count, NULL) == VK_SUCCESS && layer_count > 0) {
            VkLayerProperties *layers = (VkLayerProperties *)calloc(layer_count, sizeof(VkLayerProperties));
            if (layers != NULL) {
                if (vkEnumerateInstanceLayerProperties(&layer_count, layers) == VK_SUCCESS) {
                    validation_present = has_layer(layers, layer_count, "VK_LAYER_KHRONOS_validation");
                }
                free(layers);
            }
        }
        if (!validation_present) {
            free(available);
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "VK_LAYER_KHRONOS_validation is not installed");
        }
    }
    int debug_present = 0;
    if (debug_utils != 0 || validation != 0) {
        debug_present = available != NULL && has_extension(available, available_count, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        if (debug_present && name_count < 40) names[name_count++] = VK_EXT_DEBUG_UTILS_EXTENSION_NAME;
        if (debug_utils != 0 && !debug_present) {
            free(available);
            return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "VK_EXT_debug_utils is not available");
        }
    }
    // MoltenVK exposes a portability subset and requires explicit opt-in for
    // enumerating devices on macOS.
    if (available != NULL && has_extension(available, available_count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME) && name_count < 40) {
        names[name_count++] = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
    }
    const char *enabled_layers[1];
    uint32_t layer_enabled_count = 0;
    if (validation != 0) {
        enabled_layers[layer_enabled_count++] = "VK_LAYER_KHRONOS_validation";
    }
    VkApplicationInfo app_info;
    memset(&app_info, 0, sizeof(app_info));
    app_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app_info.pApplicationName = application_name != NULL ? application_name : "Teyra";
    app_info.applicationVersion = application_version;
    app_info.pEngineName = "Teyra";
    app_info.engineVersion = VK_MAKE_API_VERSION(0, 0, 1, 0);
    app_info.apiVersion = api_version;

    VkInstanceCreateInfo create_info;
    memset(&create_info, 0, sizeof(create_info));
    create_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    create_info.pApplicationInfo = &app_info;
    create_info.enabledExtensionCount = name_count;
    create_info.ppEnabledExtensionNames = name_count > 0 ? names : NULL;
    create_info.enabledLayerCount = layer_enabled_count;
    create_info.ppEnabledLayerNames = layer_enabled_count > 0 ? enabled_layers : NULL;
    if (available != NULL && has_extension(available, available_count, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        create_info.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }
    free(available);

    teyra_vk_instance *instance = (teyra_vk_instance *)calloc(1, sizeof(teyra_vk_instance));
    if (instance == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "instance allocation failed");
    instance->magic = TEYRA_VK_MAGIC_INSTANCE;
    instance->api_version = api_version;
    instance->validation = validation != 0 ? 1 : 0;
    const VkResult result = vkCreateInstance(&create_info, NULL, &instance->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateInstance");
        instance->magic = 0;
        free(instance);
        return status;
    }
    instance->destroy_surface = (PFN_vkDestroySurfaceKHR)vkGetInstanceProcAddr(instance->handle, "vkDestroySurfaceKHR");
    instance->get_features2 = (PFN_vkGetPhysicalDeviceFeatures2)vkGetInstanceProcAddr(instance->handle, "vkGetPhysicalDeviceFeatures2");
    instance->get_properties2 = (PFN_vkGetPhysicalDeviceProperties2)vkGetInstanceProcAddr(instance->handle, "vkGetPhysicalDeviceProperties2");
    instance->get_memory_properties2 = (PFN_vkGetPhysicalDeviceMemoryProperties2)vkGetInstanceProcAddr(instance->handle, "vkGetPhysicalDeviceMemoryProperties2");
    instance->create_metal_surface = (PFN_vkCreateMetalSurfaceEXT)vkGetInstanceProcAddr(instance->handle, "vkCreateMetalSurfaceEXT");
    if (debug_present) {
        PFN_vkCreateDebugUtilsMessengerEXT create_messenger =
            (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance->handle, "vkCreateDebugUtilsMessengerEXT");
        instance->destroy_messenger =
            (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance->handle, "vkDestroyDebugUtilsMessengerEXT");
        if (create_messenger != NULL) {
            VkDebugUtilsMessengerCreateInfoEXT messenger_info;
            memset(&messenger_info, 0, sizeof(messenger_info));
            messenger_info.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
            messenger_info.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT |
                                             VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT;
            messenger_info.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                         VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                         VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
            messenger_info.pfnUserCallback = validation_callback;
            messenger_info.pUserData = instance;
            if (create_messenger(instance->handle, &messenger_info, NULL, &instance->messenger) == VK_SUCCESS) {
                instance->debug_utils = 1;
            }
        }
    }
    uint32_t physical_count = 0;
    if (vkEnumeratePhysicalDevices(instance->handle, &physical_count, NULL) != VK_SUCCESS) {
        teyra_vk_instance_destroy(instance);
        return fail(TEYRA_VK_INITIALIZATION_FAILED, "physical device enumeration failed");
    }
    if (physical_count > TEYRA_VK_MAX_DEVICES) physical_count = TEYRA_VK_MAX_DEVICES;
    if (physical_count > 0) {
        if (vkEnumeratePhysicalDevices(instance->handle, &physical_count, instance->physical) != VK_SUCCESS) {
            teyra_vk_instance_destroy(instance);
            return fail(TEYRA_VK_INITIALIZATION_FAILED, "physical device enumeration failed");
        }
    }
    instance->physical_count = physical_count;
    *out = instance;
    return TEYRA_VK_OK;
}

void teyra_vk_instance_destroy(teyra_vk_instance *instance) {
    if (instance == NULL) return;
    if (instance->magic != TEYRA_VK_MAGIC_INSTANCE) return;
    if (instance->messenger != VK_NULL_HANDLE && instance->destroy_messenger != NULL) {
        instance->destroy_messenger(instance->handle, instance->messenger, NULL);
    }
    if (instance->handle != VK_NULL_HANDLE) vkDestroyInstance(instance->handle, NULL);
    instance->magic = 0;
    free(instance);
}

int32_t teyra_vk_instance_info(teyra_vk_instance *instance, uint32_t *out, uint32_t count) {
    clear_error();
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "instance is not valid");
    if (out == NULL || count < 6) return fail(TEYRA_VK_INVALID_ARGUMENT, "instance_info needs six output words");
    out[0] = instance->api_version;
    out[1] = instance->validation != 0 ? 1u : 0u;
    out[2] = instance->debug_utils != 0 ? 1u : 0u;
    out[3] = instance->physical_count;
    out[4] = instance->validation_messages;
    out[5] = (uint32_t)VK_HEADER_VERSION;
    return TEYRA_VK_OK;
}

uint32_t teyra_vk_device_count(teyra_vk_instance *instance) {
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return 0;
    return instance->physical_count;
}

uint64_t teyra_vk_instance_native_handle(teyra_vk_instance *instance) {
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return 0;
    return (uint64_t)(uintptr_t)instance->handle;
}

// ---------------------------------------------------------------------------
// Device query and creation
// ---------------------------------------------------------------------------

typedef struct device_caps {
    uint32_t features;
    uint64_t limits[TEYRA_VK_LIMIT_COUNT];
    uint64_t properties[TEYRA_VK_PROP_COUNT];
    uint32_t queue_family;
    VkPhysicalDeviceFeatures core_features;
    VkPhysicalDeviceProperties props;
    VkPhysicalDeviceMemoryProperties memory;
    VkFormatProperties format_properties;
    uint32_t memory_budget;
    uint64_t budget_bytes;
} device_caps;

static int32_t query_device(teyra_vk_instance *instance, uint32_t index, device_caps *caps) {
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "instance is not valid");
    if (caps == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "device query needs an output");
    if (index >= instance->physical_count) return fail(TEYRA_VK_INVALID_ARGUMENT, "device index %u is out of range", index);
    memset(caps, 0, sizeof(*caps));
    VkPhysicalDevice physical = instance->physical[index];
    vkGetPhysicalDeviceProperties(physical, &caps->props);
    vkGetPhysicalDeviceFeatures(physical, &caps->core_features);
    vkGetPhysicalDeviceMemoryProperties(physical, &caps->memory);

    // Queue family: graphics + compute. Timestamp support is per family.
    uint32_t family_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, NULL);
    if (family_count > 0 && family_count < 64) {
        VkQueueFamilyProperties families[64];
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count, families);
        uint32_t index_family = 0;
        int found = 0;
        while (index_family < family_count) {
            const VkQueueFamilyProperties *family = &families[index_family];
            if ((family->queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 &&
                (family->queueFlags & VK_QUEUE_COMPUTE_BIT) != 0 && family->queueCount > 0) {
                caps->queue_family = index_family;
                caps->properties[TEYRA_VK_PROP_TIMESTAMP_VALID_BITS] = family->timestampValidBits;
                found = 1;
                break;
            }
            index_family += 1;
        }
        if (!found) {
            // Fall back to a graphics queue; compute is gated below.
            index_family = 0;
            while (index_family < family_count) {
                if ((families[index_family].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && families[index_family].queueCount > 0) {
                    caps->queue_family = index_family;
                    caps->properties[TEYRA_VK_PROP_TIMESTAMP_VALID_BITS] = families[index_family].timestampValidBits;
                    break;
                }
                index_family += 1;
            }
            if (index_family >= family_count) {
                // No graphics queue; use any queue.
                caps->queue_family = 0;
            }
        }
    }
    caps->properties[TEYRA_VK_PROP_VENDOR_ID] = caps->props.vendorID;
    caps->properties[TEYRA_VK_PROP_DEVICE_ID] = caps->props.deviceID;
    caps->properties[TEYRA_VK_PROP_DEVICE_TYPE] = caps->props.deviceType;
    caps->properties[TEYRA_VK_PROP_DRIVER_VERSION] = caps->props.driverVersion;
    caps->properties[TEYRA_VK_PROP_API_VERSION] = caps->props.apiVersion;
    caps->properties[TEYRA_VK_PROP_QUEUE_FAMILY] = caps->queue_family;

    uint32_t extensions_count = 0;
    VkExtensionProperties *extensions = NULL;
    if (vkEnumerateDeviceExtensionProperties(physical, NULL, &extensions_count, NULL) == VK_SUCCESS && extensions_count > 0) {
        extensions = (VkExtensionProperties *)calloc(extensions_count, sizeof(VkExtensionProperties));
        if (extensions != NULL) {
            if (vkEnumerateDeviceExtensionProperties(physical, NULL, &extensions_count, extensions) != VK_SUCCESS) {
                free(extensions);
                extensions = NULL;
            }
        }
    }
    int dynamic_rendering = 0;
    int memory_budget = 0;
    if (extensions != NULL) {
        dynamic_rendering = has_extension(extensions, extensions_count, "VK_KHR_dynamic_rendering");
        memory_budget = has_extension(extensions, extensions_count, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME);
        free(extensions);
    }
    if (caps->props.apiVersion >= VK_API_VERSION_1_3) dynamic_rendering = 1;

    int timeline = 0;
    if (instance->get_features2 != NULL) {
        VkPhysicalDeviceVulkan12Features features12;
        memset(&features12, 0, sizeof(features12));
        features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceFeatures2 features2;
        memset(&features2, 0, sizeof(features2));
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &features12;
        instance->get_features2(physical, &features2);
        timeline = features12.timelineSemaphore != VK_FALSE;
    }
    if (caps->props.apiVersion >= VK_API_VERSION_1_2 && timeline == 0) timeline = 0;

    uint32_t features = TEYRA_VK_FEATURE_STORAGE_BUFFERS | TEYRA_VK_FEATURE_STORAGE_TEXTURES |
                        TEYRA_VK_FEATURE_INDIRECT_DRAW | TEYRA_VK_FEATURE_INDIRECT_DISPATCH |
                        TEYRA_VK_FEATURE_TEXTURE_3D | TEYRA_VK_FEATURE_TEXTURE_ARRAYS |
                        TEYRA_VK_FEATURE_CUBE_MAPS | TEYRA_VK_FEATURE_SRGB_OUTPUT |
                        TEYRA_VK_FEATURE_OCCLUSION_QUERIES;
    // Compute is tied to the queue family.
    {
        uint32_t family_count2 = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count2, NULL);
        if (family_count2 > 0 && family_count2 < 64) {
            VkQueueFamilyProperties families2[64];
            vkGetPhysicalDeviceQueueFamilyProperties(physical, &family_count2, families2);
            if (caps->queue_family < family_count2 && (families2[caps->queue_family].queueFlags & VK_QUEUE_COMPUTE_BIT) != 0) {
                features |= TEYRA_VK_FEATURE_COMPUTE;
            }
        }
    }
    if (caps->properties[TEYRA_VK_PROP_TIMESTAMP_VALID_BITS] > 0) features |= TEYRA_VK_FEATURE_TIMESTAMP_QUERIES;
    if (sample_count_bits(caps->props.limits.framebufferColorSampleCounts, 8) >= 4) features |= TEYRA_VK_FEATURE_MULTISAMPLE4;
    if (sample_count_bits(caps->props.limits.framebufferColorSampleCounts, 8) >= 8) features |= TEYRA_VK_FEATURE_MULTISAMPLE8;
    if (dynamic_rendering) features |= TEYRA_VK_FEATURE_DYNAMIC_RENDERING;
    if (timeline) features |= TEYRA_VK_FEATURE_TIMELINE_SEMAPHORES;
    if (instance->debug_utils) features |= TEYRA_VK_FEATURE_DEBUG_MARKERS;
    if (instance->validation) features |= TEYRA_VK_FEATURE_VALIDATION;
    caps->features = features;

    caps->limits[TEYRA_VK_LIMIT_MAX_BUFFER_BYTES] = caps->props.limits.maxStorageBufferRange;
    caps->limits[TEYRA_VK_LIMIT_MAX_TEXTURE_2D] = caps->props.limits.maxImageDimension2D;
    caps->limits[TEYRA_VK_LIMIT_MAX_TEXTURE_3D] = caps->props.limits.maxImageDimension3D;
    caps->limits[TEYRA_VK_LIMIT_MAX_ARRAY_LAYERS] = caps->props.limits.maxImageArrayLayers;
    caps->limits[TEYRA_VK_LIMIT_MAX_MIP_LEVELS] = mip_count_for(caps->props.limits.maxImageDimension2D,
        caps->props.limits.maxImageDimension2D, caps->props.limits.maxImageDimension3D);
    caps->limits[TEYRA_VK_LIMIT_MAX_BINDINGS] = TEYRA_VK_MAX_DESCRIPTOR_BINDINGS;
    caps->limits[TEYRA_VK_LIMIT_MAX_CONSTANTS_BYTES] = 256;
    caps->limits[TEYRA_VK_LIMIT_MAX_VERTEX_BUFFERS] = 16;
    caps->limits[TEYRA_VK_LIMIT_MAX_VERTEX_ATTRIBUTES] = caps->props.limits.maxVertexInputAttributes < 32 ? caps->props.limits.maxVertexInputAttributes : 32;
    caps->limits[TEYRA_VK_LIMIT_MAX_COLOR_ATTACHMENTS] = caps->props.limits.maxColorAttachments < 8 ? caps->props.limits.maxColorAttachments : 8;
    caps->limits[TEYRA_VK_LIMIT_MAX_SAMPLE_COUNT] = sample_count_bits(caps->props.limits.framebufferColorSampleCounts, 8);
    caps->limits[TEYRA_VK_LIMIT_MAX_FRAMES_IN_FLIGHT] = 3;
    caps->limits[TEYRA_VK_LIMIT_MAX_TIMESTAMP_QUERIES] = (features & TEYRA_VK_FEATURE_TIMESTAMP_QUERIES) != 0 ? 4096 : 0;
    caps->limits[TEYRA_VK_LIMIT_MIN_UNIFORM_ALIGNMENT] = caps->props.limits.minUniformBufferOffsetAlignment;
    caps->limits[TEYRA_VK_LIMIT_MIN_STORAGE_ALIGNMENT] = caps->props.limits.minStorageBufferOffsetAlignment;
    caps->limits[TEYRA_VK_LIMIT_MIN_ROW_PITCH_ALIGNMENT] = caps->props.limits.optimalBufferCopyOffsetAlignment;
    caps->limits[TEYRA_VK_LIMIT_MAX_COMPUTE_WORKGROUP_X] = caps->props.limits.maxComputeWorkGroupCount[0];
    caps->limits[TEYRA_VK_LIMIT_MAX_COMPUTE_WORKGROUP_Y] = caps->props.limits.maxComputeWorkGroupCount[1];
    caps->limits[TEYRA_VK_LIMIT_MAX_COMPUTE_WORKGROUP_Z] = caps->props.limits.maxComputeWorkGroupCount[2];

    uint64_t heap_bytes = 0;
    uint32_t heap = 0;
    while (heap < caps->memory.memoryHeapCount) {
        if ((caps->memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0) {
            heap_bytes += caps->memory.memoryHeaps[heap].size;
        }
        heap += 1;
    }
    caps->limits[TEYRA_VK_LIMIT_MEMORY_HEAP_BYTES] = heap_bytes;
    caps->limits[TEYRA_VK_LIMIT_MEMORY_BUDGET_BYTES] = heap_bytes;
    if (memory_budget && instance->get_properties2 != NULL) {
        VkPhysicalDeviceMemoryBudgetPropertiesEXT budget;
        memset(&budget, 0, sizeof(budget));
        budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
        VkPhysicalDeviceProperties2 properties2;
        memset(&properties2, 0, sizeof(properties2));
        properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
        properties2.pNext = &budget;
        instance->get_properties2(physical, &properties2);
        uint64_t total_budget = 0;
        uint32_t heap_index = 0;
        while (heap_index < caps->memory.memoryHeapCount) { total_budget += budget.heapBudget[heap_index]; heap_index += 1; }
        if (total_budget > 0) caps->limits[TEYRA_VK_LIMIT_MEMORY_BUDGET_BYTES] = total_budget;
    }
    return TEYRA_VK_OK;
}

int32_t teyra_vk_device_query(teyra_vk_instance *instance, uint32_t index,
                              uint32_t *features, uint64_t *limits, uint64_t *properties) {
    clear_error();
    device_caps caps;
    const int32_t status = query_device(instance, index, &caps);
    if (status != TEYRA_VK_OK) return status;
    if (features != NULL) *features = caps.features;
    if (limits != NULL) memcpy(limits, caps.limits, sizeof(caps.limits));
    if (properties != NULL) memcpy(properties, caps.properties, sizeof(caps.properties));
    return TEYRA_VK_OK;
}

int32_t teyra_vk_device_name(teyra_vk_instance *instance, uint32_t index, char *buffer, uint32_t capacity) {
    clear_error();
    if (buffer == NULL || capacity == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "device_name needs a buffer");
    device_caps caps;
    const int32_t status = query_device(instance, index, &caps);
    if (status != TEYRA_VK_OK) return status;
    snprintf(buffer, capacity, "%s", caps.props.deviceName);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_device_driver_info(teyra_vk_instance *instance, uint32_t index, char *buffer, uint32_t capacity) {
    clear_error();
    if (buffer == NULL || capacity == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "device_driver_info needs a buffer");
    device_caps caps;
    const int32_t status = query_device(instance, index, &caps);
    if (status != TEYRA_VK_OK) return status;
    const uint32_t version = caps.props.driverVersion;
    const char *driver = "unknown";
    switch (caps.props.vendorID) {
        case 0x106b: driver = "MoltenVK"; break;
        case 0x10de: driver = "NVIDIA"; break;
        case 0x1002: driver = "AMD"; break;
        case 0x8086: driver = "Intel"; break;
        case 0x5143: driver = "Qualcomm"; break;
        case 0x13b5: driver = "ARM"; break;
        default: break;
    }
    snprintf(buffer, capacity, "%s %u.%u.%u", driver,
             VK_API_VERSION_MAJOR(version), VK_API_VERSION_MINOR(version), VK_API_VERSION_PATCH(version));
    return TEYRA_VK_OK;
}

struct teyra_vk_device {
    uint32_t magic;
    teyra_vk_instance *instance;
    VkPhysicalDevice physical;
    VkDevice handle;
    VkQueue queue;
    uint32_t queue_family;
    uint32_t features;
    uint64_t limits[TEYRA_VK_LIMIT_COUNT];
    uint64_t properties[TEYRA_VK_PROP_COUNT];
    VkPhysicalDeviceMemoryProperties memory;
    VkPhysicalDeviceFeatures core_features;
    VkPhysicalDeviceProperties props;
};

static int32_t find_memory_type(teyra_vk_device *device, uint32_t type_bits,
                                VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred,
                                uint32_t *out_index) {
    uint32_t index = 0;
    while (index < device->memory.memoryTypeCount) {
        if ((type_bits & (1u << index)) != 0 && (device->memory.memoryTypes[index].propertyFlags & required) == required) {
            if ((device->memory.memoryTypes[index].propertyFlags & preferred) == preferred) {
                *out_index = index;
                return TEYRA_VK_OK;
            }
        }
        index += 1;
    }
    index = 0;
    while (index < device->memory.memoryTypeCount) {
        if ((type_bits & (1u << index)) != 0 && (device->memory.memoryTypes[index].propertyFlags & required) == required) {
            *out_index = index;
            return TEYRA_VK_OK;
        }
        index += 1;
    }
    return fail(TEYRA_VK_OUT_OF_DEVICE_MEMORY, "no memory type satisfies the requested properties");
}

int32_t teyra_vk_device_create(teyra_vk_instance *instance, uint32_t index,
                               uint32_t required_features, uint32_t queue_family,
                               int32_t validation, teyra_vk_device **out) {
    clear_error();
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "device_create needs an output handle");
    *out = NULL;
    device_caps caps;
    const int32_t query = query_device(instance, index, &caps);
    if (query != TEYRA_VK_OK) return query;
    const uint32_t missing = required_features & ~caps.features;
    if (missing != 0) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "device lacks required feature bits 0x%x (missing 0x%x)", required_features, missing);
    }
    if (queue_family != 0xffffffffu) {
        if (queue_family != caps.queue_family) {
            // Validate that the requested family exists and supports graphics.
            uint32_t count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(instance->physical[index], &count, NULL);
            if (queue_family >= count) return fail(TEYRA_VK_INVALID_ARGUMENT, "requested queue family is out of range");
            VkQueueFamilyProperties *families = (VkQueueFamilyProperties *)calloc(count, sizeof(VkQueueFamilyProperties));
            if (families == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "queue family allocation failed");
            vkGetPhysicalDeviceQueueFamilyProperties(instance->physical[index], &count, families);
            if ((families[queue_family].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
                free(families);
                return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "requested queue family has no graphics support");
            }
            free(families);
            caps.queue_family = queue_family;
        }
    }
    (void)validation;

    uint32_t extension_count = 0;
    VkExtensionProperties *extensions = NULL;
    if (vkEnumerateDeviceExtensionProperties(instance->physical[index], NULL, &extension_count, NULL) == VK_SUCCESS && extension_count > 0) {
        extensions = (VkExtensionProperties *)calloc(extension_count, sizeof(VkExtensionProperties));
        if (extensions != NULL && vkEnumerateDeviceExtensionProperties(instance->physical[index], NULL, &extension_count, extensions) != VK_SUCCESS) {
            free(extensions);
            extensions = NULL;
        }
    }
    const char *names[8];
    uint32_t name_count = 0;
    if (extensions != NULL) {
        if (has_extension(extensions, extension_count, "VK_KHR_portability_subset") && name_count < 8) {
            names[name_count++] = "VK_KHR_portability_subset";
        }
        if (has_extension(extensions, extension_count, VK_KHR_SWAPCHAIN_EXTENSION_NAME) && name_count < 8) {
            names[name_count++] = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        }
        if (has_extension(extensions, extension_count, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) && name_count < 8) {
            names[name_count++] = VK_EXT_MEMORY_BUDGET_EXTENSION_NAME;
        }
        free(extensions);
    }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queue_info;
    memset(&queue_info, 0, sizeof(queue_info));
    queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queue_info.queueFamilyIndex = caps.queue_family;
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    VkDeviceCreateInfo create_info;
    memset(&create_info, 0, sizeof(create_info));
    create_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    create_info.queueCreateInfoCount = 1;
    create_info.pQueueCreateInfos = &queue_info;
    create_info.pEnabledFeatures = &caps.core_features;
    create_info.enabledExtensionCount = name_count;
    create_info.ppEnabledExtensionNames = name_count > 0 ? names : NULL;
    teyra_vk_device *device = (teyra_vk_device *)calloc(1, sizeof(teyra_vk_device));
    if (device == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "device allocation failed");
    const VkResult result = vkCreateDevice(instance->physical[index], &create_info, NULL, &device->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateDevice");
        free(device);
        return status;
    }
    device->magic = TEYRA_VK_MAGIC_DEVICE;
    device->instance = instance;
    device->physical = instance->physical[index];
    device->queue_family = caps.queue_family;
    device->features = caps.features;
    memcpy(device->limits, caps.limits, sizeof(caps.limits));
    memcpy(device->properties, caps.properties, sizeof(caps.properties));
    device->memory = caps.memory;
    device->core_features = caps.core_features;
    device->props = caps.props;
    vkGetDeviceQueue(device->handle, device->queue_family, 0, &device->queue);
    *out = device;
    return TEYRA_VK_OK;
}

void teyra_vk_device_destroy(teyra_vk_device *device) {
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return;
    if (device->handle != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device->handle);
        vkDestroyDevice(device->handle, NULL);
    }
    device->magic = 0;
    free(device);
}

int32_t teyra_vk_device_wait_idle(teyra_vk_device *device) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    const VkResult result = vkDeviceWaitIdle(device->handle);
    return ok_or_fail(result, "vkDeviceWaitIdle");
}

uint32_t teyra_vk_device_queue_family(teyra_vk_device *device) {
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return 0xffffffffu;
    return device->queue_family;
}

uint64_t teyra_vk_device_native_handle(teyra_vk_device *device) {
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return 0;
    return (uint64_t)(uintptr_t)device->handle;
}

uint64_t teyra_vk_device_queue_handle(teyra_vk_device *device) {
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return 0;
    return (uint64_t)(uintptr_t)device->queue;
}

uint64_t teyra_vk_device_token(teyra_vk_device *device) {
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return 0;
    return (uint64_t)(uintptr_t)device;
}

uint64_t teyra_vk_instance_token(teyra_vk_instance *instance) {
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return 0;
    return (uint64_t)(uintptr_t)instance;
}

// ---------------------------------------------------------------------------
// Pipeline cache
// ---------------------------------------------------------------------------

struct teyra_vk_pipeline_cache {
    uint32_t magic;
    teyra_vk_device *device;
    VkPipelineCache handle;
};

int32_t teyra_vk_pipeline_cache_create(teyra_vk_device *device, const void *data, size_t bytes,
                                       teyra_vk_pipeline_cache **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline_cache_create needs an output handle");
    *out = NULL;
    VkPipelineCacheCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
    info.initialDataSize = bytes;
    info.pInitialData = bytes > 0 ? data : NULL;
    teyra_vk_pipeline_cache *cache = (teyra_vk_pipeline_cache *)calloc(1, sizeof(teyra_vk_pipeline_cache));
    if (cache == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "pipeline cache allocation failed");
    const VkResult result = vkCreatePipelineCache(device->handle, &info, NULL, &cache->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreatePipelineCache");
        free(cache);
        return status;
    }
    cache->magic = TEYRA_VK_MAGIC_CACHE;
    cache->device = device;
    *out = cache;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_pipeline_cache_size(teyra_vk_pipeline_cache *cache, size_t *out_bytes) {
    clear_error();
    if (cache == NULL || cache->magic != TEYRA_VK_MAGIC_CACHE) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline cache is not valid");
    if (out_bytes == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline_cache_size needs an output");
    const VkResult result = vkGetPipelineCacheData(cache->device->handle, cache->handle, out_bytes, NULL);
    return ok_or_fail(result, "vkGetPipelineCacheData");
}

int32_t teyra_vk_pipeline_cache_data(teyra_vk_pipeline_cache *cache, void *destination,
                                     size_t capacity, size_t *out_bytes) {
    clear_error();
    if (cache == NULL || cache->magic != TEYRA_VK_MAGIC_CACHE) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline cache is not valid");
    if (destination == NULL || out_bytes == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline_cache_data needs destination and size");
    size_t bytes = capacity;
    const VkResult result = vkGetPipelineCacheData(cache->device->handle, cache->handle, &bytes, destination);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkGetPipelineCacheData");
    *out_bytes = bytes;
    return TEYRA_VK_OK;
}

void teyra_vk_pipeline_cache_destroy(teyra_vk_pipeline_cache *cache) {
    if (cache == NULL || cache->magic != TEYRA_VK_MAGIC_CACHE) return;
    vkDestroyPipelineCache(cache->device->handle, cache->handle, NULL);
    cache->magic = 0;
    free(cache);
}

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

struct teyra_vk_buffer {
    uint32_t magic;
    teyra_vk_device *device;
    VkBuffer handle;
    VkDeviceMemory memory;
    void *mapped;
    VkDeviceSize size;
    VkBufferUsageFlags usage;
    VkMemoryPropertyFlags properties;
    int host_visible;
};

static int allocate_memory(teyra_vk_device *device, VkMemoryRequirements requirements,
                           VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred,
                           VkDeviceMemory *out_memory, VkMemoryPropertyFlags *out_properties) {
    uint32_t type_index = 0;
    const int32_t found = find_memory_type(device, requirements.memoryTypeBits, required, preferred, &type_index);
    if (found != TEYRA_VK_OK) return found;
    VkMemoryAllocateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    info.allocationSize = requirements.size;
    info.memoryTypeIndex = type_index;
    const VkResult result = vkAllocateMemory(device->handle, &info, NULL, out_memory);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkAllocateMemory");
    *out_properties = device->memory.memoryTypes[type_index].propertyFlags;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_buffer_create(teyra_vk_device *device, uint64_t size, uint32_t usage,
                               int32_t host_visible, teyra_vk_buffer **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_create needs an output handle");
    *out = NULL;
    if (size == 0 || usage == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer size and usage must be nonzero");
    if (size > device->limits[TEYRA_VK_LIMIT_MAX_BUFFER_BYTES] && (usage & VK_BUFFER_USAGE_STORAGE_BUFFER_BIT) != 0) {
        return fail(TEYRA_VK_LIMIT_EXCEEDED, "buffer size exceeds maxStorageBufferRange");
    }
    VkBufferCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    info.size = (VkDeviceSize)size;
    info.usage = (VkBufferUsageFlags)usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    teyra_vk_buffer *buffer = (teyra_vk_buffer *)calloc(1, sizeof(teyra_vk_buffer));
    if (buffer == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "buffer allocation failed");
    VkResult result = vkCreateBuffer(device->handle, &info, NULL, &buffer->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateBuffer");
        free(buffer);
        return status;
    }
    VkMemoryRequirements requirements;
    vkGetBufferMemoryRequirements(device->handle, buffer->handle, &requirements);
    VkMemoryPropertyFlags required = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
    VkMemoryPropertyFlags preferred = 0;
    if (host_visible != 0) {
        required = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT;
        preferred = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    }
    const int32_t allocated = allocate_memory(device, requirements, required, preferred, &buffer->memory, &buffer->properties);
    if (allocated != TEYRA_VK_OK) {
        vkDestroyBuffer(device->handle, buffer->handle, NULL);
        free(buffer);
        return allocated;
    }
    result = vkBindBufferMemory(device->handle, buffer->handle, buffer->memory, 0);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkBindBufferMemory");
        vkFreeMemory(device->handle, buffer->memory, NULL);
        vkDestroyBuffer(device->handle, buffer->handle, NULL);
        free(buffer);
        return status;
    }
    buffer->magic = TEYRA_VK_MAGIC_BUFFER;
    buffer->device = device;
    buffer->size = (VkDeviceSize)size;
    buffer->usage = (VkBufferUsageFlags)usage;
    buffer->host_visible = (buffer->properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0 ? 1 : 0;
    if (host_visible != 0 && buffer->host_visible) {
        result = vkMapMemory(device->handle, buffer->memory, 0, VK_WHOLE_SIZE, 0, &buffer->mapped);
        if (result != VK_SUCCESS) {
            const int32_t status = status_from_vk(result, "vkMapMemory");
            vkFreeMemory(device->handle, buffer->memory, NULL);
            vkDestroyBuffer(device->handle, buffer->handle, NULL);
            buffer->magic = 0;
            free(buffer);
            return status;
        }
    }
    *out = buffer;
    return TEYRA_VK_OK;
}

void teyra_vk_buffer_destroy(teyra_vk_buffer *buffer) {
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return;
    if (buffer->mapped != NULL) vkUnmapMemory(buffer->device->handle, buffer->memory);
    vkFreeMemory(buffer->device->handle, buffer->memory, NULL);
    vkDestroyBuffer(buffer->device->handle, buffer->handle, NULL);
    buffer->magic = 0;
    free(buffer);
}

uint64_t teyra_vk_buffer_size(teyra_vk_buffer *buffer) {
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return 0;
    return (uint64_t)buffer->size;
}

static int32_t buffer_map(teyra_vk_buffer *buffer, void **out_mapped, int *temporary) {
    if (buffer->mapped != NULL) { *out_mapped = buffer->mapped; *temporary = 0; return TEYRA_VK_OK; }
    if (!buffer->host_visible) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer is not host visible");
    const VkResult result = vkMapMemory(buffer->device->handle, buffer->memory, 0, VK_WHOLE_SIZE, 0, out_mapped);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkMapMemory");
    *temporary = 1;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_buffer_write(teyra_vk_buffer *buffer, uint64_t offset, const void *source, uint64_t bytes) {
    clear_error();
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer is not valid");
    if (source == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_write source is null");
    if (offset > buffer->size || bytes > buffer->size - offset) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_write range is out of bounds");
    void *mapped = NULL; int temporary = 0;
    const int32_t status = buffer_map(buffer, &mapped, &temporary);
    if (status != TEYRA_VK_OK) return status;
    memcpy((uint8_t *)mapped + offset, source, (size_t)bytes);
    if (temporary != 0) {
        if ((buffer->properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) == 0) {
            VkMappedMemoryRange range;
            memset(&range, 0, sizeof(range));
            range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
            range.memory = buffer->memory;
            range.offset = offset;
            range.size = bytes;
            (void)vkFlushMappedMemoryRanges(buffer->device->handle, 1, &range);
        }
        vkUnmapMemory(buffer->device->handle, buffer->memory);
    }
    return TEYRA_VK_OK;
}

int32_t teyra_vk_buffer_read(teyra_vk_buffer *buffer, uint64_t offset, void *destination, uint64_t bytes) {
    clear_error();
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer is not valid");
    if (destination == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_read destination is null");
    if (offset > buffer->size || bytes > buffer->size - offset) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_read range is out of bounds");
    void *mapped = NULL; int temporary = 0;
    const int32_t status = buffer_map(buffer, &mapped, &temporary);
    if (status != TEYRA_VK_OK) return status;
    if (temporary != 0 && (buffer->properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) == 0) {
        VkMappedMemoryRange range;
        memset(&range, 0, sizeof(range));
        range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
        range.memory = buffer->memory;
        range.offset = offset;
        range.size = bytes;
        const int32_t invalidated = ok_or_fail(vkInvalidateMappedMemoryRanges(buffer->device->handle, 1, &range), "vkInvalidateMappedMemoryRanges");
        if (invalidated != TEYRA_VK_OK) { vkUnmapMemory(buffer->device->handle, buffer->memory); return invalidated; }
    }
    memcpy(destination, (const uint8_t *)mapped + offset, (size_t)bytes);
    if (temporary != 0) vkUnmapMemory(buffer->device->handle, buffer->memory);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_buffer_flush(teyra_vk_buffer *buffer, uint64_t offset, uint64_t bytes) {
    clear_error();
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer is not valid");
    if (offset > buffer->size || bytes > buffer->size - offset) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_flush range is out of bounds");
    if ((buffer->properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0) return TEYRA_VK_OK;
    VkMappedMemoryRange range;
    memset(&range, 0, sizeof(range));
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = buffer->memory;
    range.offset = offset;
    range.size = bytes == 0 ? VK_WHOLE_SIZE : bytes;
    return ok_or_fail(vkFlushMappedMemoryRanges(buffer->device->handle, 1, &range), "vkFlushMappedMemoryRanges");
}

int32_t teyra_vk_buffer_invalidate(teyra_vk_buffer *buffer, uint64_t offset, uint64_t bytes) {
    clear_error();
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer is not valid");
    if (offset > buffer->size || bytes > buffer->size - offset) return fail(TEYRA_VK_INVALID_ARGUMENT, "buffer_invalidate range is out of bounds");
    if ((buffer->properties & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0) return TEYRA_VK_OK;
    VkMappedMemoryRange range;
    memset(&range, 0, sizeof(range));
    range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
    range.memory = buffer->memory;
    range.offset = offset;
    range.size = bytes == 0 ? VK_WHOLE_SIZE : bytes;
    return ok_or_fail(vkInvalidateMappedMemoryRanges(buffer->device->handle, 1, &range), "vkInvalidateMappedMemoryRanges");
}

// ---------------------------------------------------------------------------
// Textures and samplers
// ---------------------------------------------------------------------------

struct teyra_vk_texture {
    uint32_t magic;
    teyra_vk_device *device;
    teyra_vk_texture *owner;
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkFormat format;
    uint32_t width;
    uint32_t height;
    uint32_t depth;
    uint32_t mip_levels;
    uint32_t array_layers;
    uint32_t sample_count;
    VkImageUsageFlags usage;
    VkImageLayout layout;
    VkImageAspectFlags aspect;
    int external;
    int owns_view;
};

int32_t teyra_vk_texture_create(teyra_vk_device *device, uint32_t width, uint32_t height,
                                uint32_t depth, uint32_t mip_levels, uint32_t array_layers,
                                uint32_t sample_count, uint32_t format, uint32_t usage,
                                teyra_vk_texture **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture_create needs an output handle");
    *out = NULL;
    if (width == 0 || height == 0 || depth == 0 || mip_levels == 0 || array_layers == 0) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "texture dimensions, mips and layers must be nonzero");
    }
    if (usage == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture usage must be nonzero");
    if (sample_count != 1 && sample_count != 2 && sample_count != 4 && sample_count != 8) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "texture sample count must be 1, 2, 4 or 8");
    }
    if (sample_count > device->limits[TEYRA_VK_LIMIT_MAX_SAMPLE_COUNT]) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "device does not support %u samples", sample_count);
    }
    if (depth > 1 && array_layers != 1) return fail(TEYRA_VK_INVALID_ARGUMENT, "3D textures cannot be arrayed");
    VkFormatProperties format_properties;
    vkGetPhysicalDeviceFormatProperties(device->physical, (VkFormat)format, &format_properties);
    if ((usage & VK_IMAGE_USAGE_SAMPLED_BIT) != 0 && (format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT) == 0) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "format %u is not sampleable", format);
    }
    if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) != 0 && (format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == 0) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "format %u is not a storage image format", format);
    }
    if ((usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) != 0 && (format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) == 0) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "format %u is not a color attachment format", format);
    }
    VkImageCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
    info.format = (VkFormat)format;
    info.extent.width = width;
    info.extent.height = height;
    info.extent.depth = depth;
    info.mipLevels = mip_levels;
    info.arrayLayers = array_layers;
    info.samples = (VkSampleCountFlagBits)sample_count;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = (VkImageUsageFlags)usage;
    info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    teyra_vk_texture *texture = (teyra_vk_texture *)calloc(1, sizeof(teyra_vk_texture));
    if (texture == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "texture allocation failed");
    VkResult result = vkCreateImage(device->handle, &info, NULL, &texture->image);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateImage");
        free(texture);
        return status;
    }
    VkMemoryRequirements requirements;
    vkGetImageMemoryRequirements(device->handle, texture->image, &requirements);
    VkMemoryPropertyFlags texture_properties = 0;
    const int32_t allocated = allocate_memory(device, requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 0, &texture->memory, &texture_properties);
    if (allocated != TEYRA_VK_OK) {
        vkDestroyImage(device->handle, texture->image, NULL);
        free(texture);
        return allocated;
    }
    result = vkBindImageMemory(device->handle, texture->image, texture->memory, 0);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkBindImageMemory");
        vkFreeMemory(device->handle, texture->memory, NULL);
        vkDestroyImage(device->handle, texture->image, NULL);
        free(texture);
        return status;
    }
    VkImageViewCreateInfo view_info;
    memset(&view_info, 0, sizeof(view_info));
    view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    view_info.image = texture->image;
    view_info.viewType = depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : (array_layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D);
    view_info.format = (VkFormat)format;
    view_info.subresourceRange.aspectMask = image_aspect((VkFormat)format);
    view_info.subresourceRange.baseMipLevel = 0;
    view_info.subresourceRange.levelCount = mip_levels;
    view_info.subresourceRange.baseArrayLayer = 0;
    view_info.subresourceRange.layerCount = array_layers;
    result = vkCreateImageView(device->handle, &view_info, NULL, &texture->view);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateImageView");
        vkFreeMemory(device->handle, texture->memory, NULL);
        vkDestroyImage(device->handle, texture->image, NULL);
        free(texture);
        return status;
    }
    texture->magic = TEYRA_VK_MAGIC_TEXTURE;
    texture->device = device;
    texture->owner = texture;
    texture->format = (VkFormat)format;
    texture->width = width;
    texture->height = height;
    texture->depth = depth;
    texture->mip_levels = mip_levels;
    texture->array_layers = array_layers;
    texture->sample_count = sample_count;
    texture->usage = (VkImageUsageFlags)usage;
    texture->layout = VK_IMAGE_LAYOUT_UNDEFINED;
    texture->aspect = image_aspect((VkFormat)format);
    texture->owns_view = 1;
    *out = texture;
    return TEYRA_VK_OK;
}

void teyra_vk_texture_destroy(teyra_vk_texture *texture) {
    if (texture == NULL || texture->magic != TEYRA_VK_MAGIC_TEXTURE) return;
    if (texture->owns_view && texture->view != VK_NULL_HANDLE) {
        vkDestroyImageView(texture->device->handle, texture->view, NULL);
    }
    if (!texture->external) {
        if (texture->image != VK_NULL_HANDLE) vkDestroyImage(texture->device->handle, texture->image, NULL);
        if (texture->memory != VK_NULL_HANDLE) vkFreeMemory(texture->device->handle, texture->memory, NULL);
    }
    texture->magic = 0;
    free(texture);
}

uint32_t teyra_vk_texture_format(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? (uint32_t)texture->format : 0;
}
uint32_t teyra_vk_texture_width(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? texture->width : 0;
}
uint32_t teyra_vk_texture_height(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? texture->height : 0;
}
uint32_t teyra_vk_texture_depth(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? texture->depth : 0;
}
uint32_t teyra_vk_texture_mip_levels(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? texture->mip_levels : 0;
}
uint32_t teyra_vk_texture_array_layers(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? texture->array_layers : 0;
}
uint32_t teyra_vk_texture_sample_count(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE ? texture->sample_count : 0;
}
uint32_t teyra_vk_texture_layout(teyra_vk_texture *texture) {
    return texture != NULL && texture->magic == TEYRA_VK_MAGIC_TEXTURE && texture->owner != NULL ? (uint32_t)texture->owner->layout : 0;
}

int32_t teyra_vk_texture_create_view(teyra_vk_texture *texture, uint32_t base_mip,
                                     uint32_t mip_count, uint32_t base_layer,
                                     uint32_t layer_count, uint32_t dimension,
                                     uint32_t format, teyra_vk_texture **out) {
    clear_error();
    if (texture == NULL || texture->magic != TEYRA_VK_MAGIC_TEXTURE) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture_create_view needs an output handle");
    *out = NULL;
    if (mip_count == 0 || base_mip + mip_count > texture->mip_levels) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture view mip range is invalid");
    if (layer_count == 0 || base_layer + layer_count > texture->array_layers) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture view layer range is invalid");
    VkImageViewType view_type = (VkImageViewType)dimension;
    if (dimension > VK_IMAGE_VIEW_TYPE_CUBE_ARRAY) return fail(TEYRA_VK_INVALID_ARGUMENT, "texture view dimension is invalid");
    teyra_vk_texture *view = (teyra_vk_texture *)calloc(1, sizeof(teyra_vk_texture));
    if (view == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "texture view allocation failed");
    VkImageViewCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = texture->image;
    info.viewType = view_type;
    info.format = format == 0 ? texture->format : (VkFormat)format;
    info.subresourceRange.aspectMask = image_aspect(texture->format);
    info.subresourceRange.baseMipLevel = base_mip;
    info.subresourceRange.levelCount = mip_count;
    info.subresourceRange.baseArrayLayer = base_layer;
    info.subresourceRange.layerCount = layer_count;
    const VkResult result = vkCreateImageView(texture->device->handle, &info, NULL, &view->view);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateImageView");
        free(view);
        return status;
    }
    view->magic = TEYRA_VK_MAGIC_TEXTURE;
    view->device = texture->device;
    view->owner = texture->owner != NULL ? texture->owner : texture;
    view->image = texture->image;
    view->memory = VK_NULL_HANDLE;
    view->format = info.format;
    view->width = texture->width;
    view->height = texture->height;
    view->depth = texture->depth;
    view->mip_levels = mip_count;
    view->array_layers = layer_count;
    view->sample_count = texture->sample_count;
    view->usage = texture->usage;
    view->aspect = image_aspect(texture->format);
    view->external = 1;
    view->owns_view = 1;
    *out = view;
    return TEYRA_VK_OK;
}

struct teyra_vk_sampler {
    uint32_t magic;
    teyra_vk_device *device;
    VkSampler handle;
};

int32_t teyra_vk_sampler_create(teyra_vk_device *device, uint32_t mag_filter,
                                uint32_t min_filter, uint32_t mipmap_mode,
                                uint32_t address_u, uint32_t address_v, uint32_t address_w,
                                float min_lod, float max_lod, float max_anisotropy,
                                teyra_vk_sampler **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "sampler_create needs an output handle");
    *out = NULL;
    VkSamplerCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.magFilter = (VkFilter)mag_filter;
    info.minFilter = (VkFilter)min_filter;
    info.mipmapMode = (VkSamplerMipmapMode)mipmap_mode;
    info.addressModeU = (VkSamplerAddressMode)address_u;
    info.addressModeV = (VkSamplerAddressMode)address_v;
    info.addressModeW = (VkSamplerAddressMode)address_w;
    info.minLod = min_lod;
    info.maxLod = max_lod;
    info.maxAnisotropy = max_anisotropy > 1.0f ? max_anisotropy : 1.0f;
    info.anisotropyEnable = max_anisotropy > 1.0f && device->core_features.samplerAnisotropy ? VK_TRUE : VK_FALSE;
    info.compareEnable = VK_FALSE;
    info.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    teyra_vk_sampler *sampler = (teyra_vk_sampler *)calloc(1, sizeof(teyra_vk_sampler));
    if (sampler == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "sampler allocation failed");
    const VkResult result = vkCreateSampler(device->handle, &info, NULL, &sampler->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateSampler");
        free(sampler);
        return status;
    }
    sampler->magic = TEYRA_VK_MAGIC_SAMPLER;
    sampler->device = device;
    *out = sampler;
    return TEYRA_VK_OK;
}

void teyra_vk_sampler_destroy(teyra_vk_sampler *sampler) {
    if (sampler == NULL || sampler->magic != TEYRA_VK_MAGIC_SAMPLER) return;
    vkDestroySampler(sampler->device->handle, sampler->handle, NULL);
    sampler->magic = 0;
    free(sampler);
}

// ---------------------------------------------------------------------------
// Shaders and descriptor layouts
// ---------------------------------------------------------------------------

struct teyra_vk_shader {
    uint32_t magic;
    teyra_vk_device *device;
    VkShaderModule handle;
};

int32_t teyra_vk_shader_create(teyra_vk_device *device, const void *spirv, size_t bytes,
                               teyra_vk_shader **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "shader_create needs an output handle");
    *out = NULL;
    if (spirv == NULL || bytes < 20 || (bytes % 4) != 0 || bytes > 64u * 1024u * 1024u) {
        return fail(TEYRA_VK_SHADER_INVALID, "SPIR-V blob size is invalid");
    }
    uint32_t magic_word = 0;
    memcpy(&magic_word, spirv, 4);
    if (magic_word != 0x07230203u) return fail(TEYRA_VK_SHADER_INVALID, "SPIR-V magic is invalid");
    VkShaderModuleCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    info.codeSize = bytes;
    info.pCode = (const uint32_t *)spirv;
    teyra_vk_shader *shader = (teyra_vk_shader *)calloc(1, sizeof(teyra_vk_shader));
    if (shader == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "shader allocation failed");
    const VkResult result = vkCreateShaderModule(device->handle, &info, NULL, &shader->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateShaderModule");
        free(shader);
        return status;
    }
    shader->magic = TEYRA_VK_MAGIC_SHADER;
    shader->device = device;
    *out = shader;
    return TEYRA_VK_OK;
}

void teyra_vk_shader_destroy(teyra_vk_shader *shader) {
    if (shader == NULL || shader->magic != TEYRA_VK_MAGIC_SHADER) return;
    vkDestroyShaderModule(shader->device->handle, shader->handle, NULL);
    shader->magic = 0;
    free(shader);
}

struct teyra_vk_descriptor_layout {
    uint32_t magic;
    teyra_vk_device *device;
    VkDescriptorSetLayout handle;
    uint32_t binding_count;
    uint32_t types[TEYRA_VK_MAX_DESCRIPTOR_BINDINGS];
    uint32_t counts[TEYRA_VK_MAX_DESCRIPTOR_BINDINGS];
    uint32_t stages[TEYRA_VK_MAX_DESCRIPTOR_BINDINGS];
    uint32_t bindings[TEYRA_VK_MAX_DESCRIPTOR_BINDINGS];
};

static VkDescriptorType descriptor_type(uint32_t type) {
    switch (type) {
        case TEYRA_VK_BINDING_UNIFORM_BUFFER: return VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        case TEYRA_VK_BINDING_STORAGE_BUFFER: return VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        case TEYRA_VK_BINDING_SAMPLED_TEXTURE: return VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        case TEYRA_VK_BINDING_STORAGE_TEXTURE: return VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        case TEYRA_VK_BINDING_SAMPLER: return VK_DESCRIPTOR_TYPE_SAMPLER;
        default: return VK_DESCRIPTOR_TYPE_MAX_ENUM;
    }
}

int32_t teyra_vk_descriptor_layout_create(teyra_vk_device *device, const uint32_t *bindings,
                                          uint32_t binding_count, teyra_vk_descriptor_layout **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor_layout_create needs an output handle");
    *out = NULL;
    if (bindings == NULL || binding_count == 0 || binding_count > TEYRA_VK_MAX_DESCRIPTOR_BINDINGS) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor layout binding count is invalid");
    }
    VkDescriptorSetLayoutBinding layout_bindings[TEYRA_VK_MAX_DESCRIPTOR_BINDINGS];
    memset(layout_bindings, 0, sizeof(layout_bindings));
    teyra_vk_descriptor_layout *layout = (teyra_vk_descriptor_layout *)calloc(1, sizeof(teyra_vk_descriptor_layout));
    if (layout == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "descriptor layout allocation failed");
    layout->binding_count = binding_count;
    uint32_t index = 0;
    while (index < binding_count) {
        const uint32_t binding = bindings[index * 4 + 0];
        const uint32_t type = bindings[index * 4 + 1];
        const uint32_t stage = bindings[index * 4 + 2];
        const uint32_t count = bindings[index * 4 + 3];
        if (binding >= TEYRA_VK_MAX_DESCRIPTOR_BINDINGS || descriptor_type(type) == VK_DESCRIPTOR_TYPE_MAX_ENUM ||
            stage == 0 || count == 0 || count > 64) {
            free(layout);
            return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor layout binding %u is invalid", index);
        }
        uint32_t previous = 0;
        while (previous < index) {
            if (layout->bindings[previous] == binding) { free(layout); return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor layout binding %u is duplicated", binding); }
            previous += 1;
        }
        layout->bindings[index] = binding;
        layout->types[index] = type;
        layout->counts[index] = count;
        layout->stages[index] = stage;
        layout_bindings[index].binding = binding;
        layout_bindings[index].descriptorType = descriptor_type(type);
        layout_bindings[index].descriptorCount = count;
        layout_bindings[index].stageFlags = (VkShaderStageFlags)stage;
        index += 1;
    }
    VkDescriptorSetLayoutCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    info.bindingCount = binding_count;
    info.pBindings = layout_bindings;
    const VkResult result = vkCreateDescriptorSetLayout(device->handle, &info, NULL, &layout->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateDescriptorSetLayout");
        free(layout);
        return status;
    }
    layout->magic = TEYRA_VK_MAGIC_LAYOUT;
    layout->device = device;
    *out = layout;
    return TEYRA_VK_OK;
}

void teyra_vk_descriptor_layout_destroy(teyra_vk_descriptor_layout *layout) {
    if (layout == NULL || layout->magic != TEYRA_VK_MAGIC_LAYOUT) return;
    vkDestroyDescriptorSetLayout(layout->device->handle, layout->handle, NULL);
    layout->magic = 0;
    free(layout);
}

// ---------------------------------------------------------------------------
// Render passes
// ---------------------------------------------------------------------------

struct teyra_vk_render_pass {
    uint32_t magic;
    teyra_vk_device *device;
    VkRenderPass handle;
    uint32_t color_count;
    uint32_t sample_count;
    uint32_t depth_format;
    int has_depth;
};

int32_t teyra_vk_render_pass_create(teyra_vk_device *device, const uint32_t *formats,
                                    uint32_t color_count, uint32_t sample_count,
                                    int32_t load_op, int32_t store_op,
                                    uint32_t initial_layout, uint32_t final_layout,
                                    int32_t has_depth, uint32_t depth_format,
                                    int32_t depth_load_op, int32_t depth_store_op,
                                    uint32_t depth_initial_layout, uint32_t depth_final_layout,
                                    teyra_vk_render_pass **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "render_pass_create needs an output handle");
    *out = NULL;
    if (color_count > TEYRA_VK_MAX_COLOR_ATTACHMENTS || (color_count == 0 && has_depth == 0)) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "render pass needs 1..8 color attachments or a depth attachment");
    }
    if (formats == NULL && color_count > 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "render pass formats are missing");
    if (sample_count != 1 && sample_count != 2 && sample_count != 4 && sample_count != 8) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "render pass sample count is invalid");
    }
    VkAttachmentDescription attachments[TEYRA_VK_MAX_COLOR_ATTACHMENTS + 1];
    memset(attachments, 0, sizeof(attachments));
    VkAttachmentReference color_references[TEYRA_VK_MAX_COLOR_ATTACHMENTS];
    memset(color_references, 0, sizeof(color_references));
    uint32_t index = 0;
    while (index < color_count) {
        attachments[index].format = (VkFormat)formats[index];
        attachments[index].samples = (VkSampleCountFlagBits)sample_count;
        attachments[index].loadOp = (VkAttachmentLoadOp)load_op;
        attachments[index].storeOp = (VkAttachmentStoreOp)store_op;
        attachments[index].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[index].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[index].initialLayout = (VkImageLayout)initial_layout;
        attachments[index].finalLayout = (VkImageLayout)final_layout;
        color_references[index].attachment = index;
        color_references[index].layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        index += 1;
    }
    VkAttachmentReference depth_reference;
    memset(&depth_reference, 0, sizeof(depth_reference));
    uint32_t attachment_count = color_count;
    if (has_depth != 0) {
        if (depth_format_aspect((VkFormat)depth_format) == 0) return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "depth format %u is not supported", depth_format);
        attachments[attachment_count].format = (VkFormat)depth_format;
        attachments[attachment_count].samples = (VkSampleCountFlagBits)sample_count;
        attachments[attachment_count].loadOp = (VkAttachmentLoadOp)depth_load_op;
        attachments[attachment_count].storeOp = (VkAttachmentStoreOp)depth_store_op;
        attachments[attachment_count].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[attachment_count].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[attachment_count].initialLayout = (VkImageLayout)depth_initial_layout;
        attachments[attachment_count].finalLayout = (VkImageLayout)depth_final_layout;
        depth_reference.attachment = attachment_count;
        depth_reference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        attachment_count += 1;
    }
    VkSubpassDescription subpass;
    memset(&subpass, 0, sizeof(subpass));
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = color_count;
    subpass.pColorAttachments = color_count > 0 ? color_references : NULL;
    subpass.pDepthStencilAttachment = has_depth != 0 ? &depth_reference : NULL;
    VkRenderPassCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = attachment_count;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    teyra_vk_render_pass *pass = (teyra_vk_render_pass *)calloc(1, sizeof(teyra_vk_render_pass));
    if (pass == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "render pass allocation failed");
    const VkResult result = vkCreateRenderPass(device->handle, &info, NULL, &pass->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateRenderPass");
        free(pass);
        return status;
    }
    pass->magic = TEYRA_VK_MAGIC_PASS;
    pass->device = device;
    pass->color_count = color_count;
    pass->sample_count = sample_count;
    pass->depth_format = depth_format;
    pass->has_depth = has_depth != 0;
    *out = pass;
    return TEYRA_VK_OK;
}

void teyra_vk_render_pass_destroy(teyra_vk_render_pass *render_pass) {
    if (render_pass == NULL || render_pass->magic != TEYRA_VK_MAGIC_PASS) return;
    vkDestroyRenderPass(render_pass->device->handle, render_pass->handle, NULL);
    render_pass->magic = 0;
    free(render_pass);
}

struct teyra_vk_framebuffer {
    uint32_t magic;
    teyra_vk_device *device;
    VkFramebuffer handle;
    uint32_t width;
    uint32_t height;
};

int32_t teyra_vk_framebuffer_create(teyra_vk_device *device, teyra_vk_render_pass *render_pass,
                                    void *const *attachments, uint32_t attachment_count,
                                    uint32_t width, uint32_t height,
                                    teyra_vk_framebuffer **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (render_pass == NULL || render_pass->magic != TEYRA_VK_MAGIC_PASS) return fail(TEYRA_VK_INVALID_ARGUMENT, "render pass is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "framebuffer_create needs an output handle");
    *out = NULL;
    if (width == 0 || height == 0 || attachment_count == 0 || attachment_count > TEYRA_VK_MAX_COLOR_ATTACHMENTS + 1) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "framebuffer dimensions or attachment count is invalid");
    }
    VkImageView views[TEYRA_VK_MAX_COLOR_ATTACHMENTS + 1];
    uint32_t index = 0;
    while (index < attachment_count) {
        teyra_vk_texture *texture = (teyra_vk_texture *)attachments[index];
        if (texture == NULL || texture->magic != TEYRA_VK_MAGIC_TEXTURE || texture->view == VK_NULL_HANDLE) {
            return fail(TEYRA_VK_INVALID_ARGUMENT, "framebuffer attachment %u is not a texture", index);
        }
        views[index] = texture->view;
        index += 1;
    }
    VkFramebufferCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    info.renderPass = render_pass->handle;
    info.attachmentCount = attachment_count;
    info.pAttachments = views;
    info.width = width;
    info.height = height;
    info.layers = 1;
    teyra_vk_framebuffer *framebuffer = (teyra_vk_framebuffer *)calloc(1, sizeof(teyra_vk_framebuffer));
    if (framebuffer == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "framebuffer allocation failed");
    const VkResult result = vkCreateFramebuffer(device->handle, &info, NULL, &framebuffer->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateFramebuffer");
        free(framebuffer);
        return status;
    }
    framebuffer->magic = TEYRA_VK_MAGIC_FRAMEBUFFER;
    framebuffer->device = device;
    framebuffer->width = width;
    framebuffer->height = height;
    *out = framebuffer;
    return TEYRA_VK_OK;
}

void teyra_vk_framebuffer_destroy(teyra_vk_framebuffer *framebuffer) {
    if (framebuffer == NULL || framebuffer->magic != TEYRA_VK_MAGIC_FRAMEBUFFER) return;
    vkDestroyFramebuffer(framebuffer->device->handle, framebuffer->handle, NULL);
    framebuffer->magic = 0;
    free(framebuffer);
}

// ---------------------------------------------------------------------------
// Pipelines
// ---------------------------------------------------------------------------

struct teyra_vk_pipeline {
    uint32_t magic;
    teyra_vk_device *device;
    VkPipeline handle;
    VkPipelineLayout layout;
    uint32_t push_constant_bytes;
    uint32_t bind_point;
};

static int32_t create_pipeline_layout(teyra_vk_device *device, teyra_vk_descriptor_layout *layout,
                                      uint32_t push_constant_bytes, VkShaderStageFlags stages,
                                      VkPipelineLayout *out) {
    VkDescriptorSetLayout set_layouts[1];
    uint32_t set_count = 0;
    if (layout != NULL) {
        if (layout->magic != TEYRA_VK_MAGIC_LAYOUT) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor layout is not valid");
        set_layouts[0] = layout->handle;
        set_count = 1;
    }
    VkPushConstantRange range;
    memset(&range, 0, sizeof(range));
    range.stageFlags = stages;
    range.offset = 0;
    range.size = push_constant_bytes;
    VkPipelineLayoutCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    info.setLayoutCount = set_count;
    info.pSetLayouts = set_count > 0 ? set_layouts : NULL;
    info.pushConstantRangeCount = push_constant_bytes > 0 ? 1 : 0;
    info.pPushConstantRanges = push_constant_bytes > 0 ? &range : NULL;
    return ok_or_fail(vkCreatePipelineLayout(device->handle, &info, NULL, out), "vkCreatePipelineLayout");
}

int32_t teyra_vk_graphics_pipeline_create(teyra_vk_device *device,
                                          teyra_vk_render_pass *render_pass,
                                          teyra_vk_shader *vertex_shader,
                                          teyra_vk_shader *fragment_shader,
                                          const char *vertex_entry, const char *fragment_entry,
                                          const uint32_t *attributes, uint32_t attribute_count,
                                          uint32_t vertex_stride,
                                          teyra_vk_descriptor_layout *layout,
                                          uint32_t push_constant_bytes, uint32_t color_count,
                                          int32_t blend, int32_t depth_test,
                                          teyra_vk_pipeline **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (render_pass == NULL || render_pass->magic != TEYRA_VK_MAGIC_PASS) return fail(TEYRA_VK_INVALID_ARGUMENT, "render pass is not valid");
    if (vertex_shader == NULL || vertex_shader->magic != TEYRA_VK_MAGIC_SHADER ||
        fragment_shader == NULL || fragment_shader->magic != TEYRA_VK_MAGIC_SHADER) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "graphics pipeline shaders are not valid");
    }
    if (vertex_entry == NULL || fragment_entry == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "graphics pipeline entry points are missing");
    if (attribute_count > TEYRA_VK_MAX_VERTEX_ATTRIBUTES) return fail(TEYRA_VK_LIMIT_EXCEEDED, "graphics pipeline attribute count exceeds 32");
    if (attribute_count > 0 && (attributes == NULL || vertex_stride == 0)) return fail(TEYRA_VK_INVALID_ARGUMENT, "graphics pipeline vertex input is incomplete");
    if (color_count > TEYRA_VK_MAX_COLOR_ATTACHMENTS) return fail(TEYRA_VK_LIMIT_EXCEEDED, "graphics pipeline color count exceeds 8");
    if (color_count != render_pass->color_count) return fail(TEYRA_VK_INVALID_ARGUMENT, "graphics pipeline color count does not match the render pass");
    if (push_constant_bytes > 256) return fail(TEYRA_VK_LIMIT_EXCEEDED, "push constant bytes exceed 256");
    if (push_constant_bytes % 4 != 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "push constant bytes must be 4-byte aligned");
    teyra_vk_pipeline *pipeline = (teyra_vk_pipeline *)calloc(1, sizeof(teyra_vk_pipeline));
    if (pipeline == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "pipeline allocation failed");
    const int32_t layout_status = create_pipeline_layout(device, layout, push_constant_bytes,
        VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, &pipeline->layout);
    if (layout_status != TEYRA_VK_OK) { free(pipeline); return layout_status; }

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertex_shader->handle;
    stages[0].pName = vertex_entry;
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragment_shader->handle;
    stages[1].pName = fragment_entry;

    VkVertexInputBindingDescription binding;
    memset(&binding, 0, sizeof(binding));
    binding.binding = 0;
    binding.stride = vertex_stride;
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    VkVertexInputAttributeDescription vertex_attributes[TEYRA_VK_MAX_VERTEX_ATTRIBUTES];
    memset(vertex_attributes, 0, sizeof(vertex_attributes));
    uint32_t index = 0;
    while (index < attribute_count) {
        const uint32_t location = attributes[index * 3 + 0];
        const uint32_t format = attributes[index * 3 + 1];
        const uint32_t offset = attributes[index * 3 + 2];
        if (location >= 32 || format == 0 || offset >= vertex_stride) {
            vkDestroyPipelineLayout(device->handle, pipeline->layout, NULL);
            free(pipeline);
            return fail(TEYRA_VK_INVALID_ARGUMENT, "graphics pipeline attribute %u is invalid", index);
        }
        vertex_attributes[index].location = location;
        vertex_attributes[index].binding = 0;
        vertex_attributes[index].format = (VkFormat)format;
        vertex_attributes[index].offset = offset;
        index += 1;
    }
    VkPipelineVertexInputStateCreateInfo vertex_input;
    memset(&vertex_input, 0, sizeof(vertex_input));
    vertex_input.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertex_input.vertexBindingDescriptionCount = attribute_count > 0 ? 1 : 0;
    vertex_input.pVertexBindingDescriptions = attribute_count > 0 ? &binding : NULL;
    vertex_input.vertexAttributeDescriptionCount = attribute_count;
    vertex_input.pVertexAttributeDescriptions = attribute_count > 0 ? vertex_attributes : NULL;
    VkPipelineInputAssemblyStateCreateInfo input_assembly;
    memset(&input_assembly, 0, sizeof(input_assembly));
    input_assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    input_assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    input_assembly.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo viewport_state;
    memset(&viewport_state, 0, sizeof(viewport_state));
    viewport_state.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewport_state.viewportCount = 1;
    viewport_state.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rasterization;
    memset(&rasterization, 0, sizeof(rasterization));
    rasterization.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterization.polygonMode = VK_POLYGON_MODE_FILL;
    rasterization.cullMode = VK_CULL_MODE_NONE;
    rasterization.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterization.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo multisample;
    memset(&multisample, 0, sizeof(multisample));
    multisample.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = (VkSampleCountFlagBits)render_pass->sample_count;
    VkPipelineDepthStencilStateCreateInfo depth_stencil;
    memset(&depth_stencil, 0, sizeof(depth_stencil));
    depth_stencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depth_stencil.depthTestEnable = depth_test != 0 && render_pass->has_depth ? VK_TRUE : VK_FALSE;
    depth_stencil.depthWriteEnable = depth_test != 0 && render_pass->has_depth ? VK_TRUE : VK_FALSE;
    depth_stencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    depth_stencil.depthBoundsTestEnable = VK_FALSE;
    depth_stencil.stencilTestEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState blend_attachments[TEYRA_VK_MAX_COLOR_ATTACHMENTS];
    memset(blend_attachments, 0, sizeof(blend_attachments));
    index = 0;
    while (index < color_count) {
        blend_attachments[index].blendEnable = blend != 0 ? VK_TRUE : VK_FALSE;
        blend_attachments[index].srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        blend_attachments[index].dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend_attachments[index].colorBlendOp = VK_BLEND_OP_ADD;
        blend_attachments[index].srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        blend_attachments[index].dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        blend_attachments[index].alphaBlendOp = VK_BLEND_OP_ADD;
        blend_attachments[index].colorWriteMask = 0xf;
        index += 1;
    }
    VkPipelineColorBlendStateCreateInfo color_blend;
    memset(&color_blend, 0, sizeof(color_blend));
    color_blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    color_blend.attachmentCount = color_count;
    color_blend.pAttachments = blend_attachments;
    const VkDynamicState dynamic_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynamic;
    memset(&dynamic, 0, sizeof(dynamic));
    dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamic.dynamicStateCount = 2;
    dynamic.pDynamicStates = dynamic_states;
    VkGraphicsPipelineCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertex_input;
    info.pInputAssemblyState = &input_assembly;
    info.pViewportState = &viewport_state;
    info.pRasterizationState = &rasterization;
    info.pMultisampleState = &multisample;
    info.pDepthStencilState = &depth_stencil;
    info.pColorBlendState = &color_blend;
    info.pDynamicState = &dynamic;
    info.layout = pipeline->layout;
    info.renderPass = render_pass->handle;
    info.subpass = 0;
    const VkResult result = vkCreateGraphicsPipelines(device->handle, VK_NULL_HANDLE, 1, &info, NULL, &pipeline->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateGraphicsPipelines");
        vkDestroyPipelineLayout(device->handle, pipeline->layout, NULL);
        free(pipeline);
        return status;
    }
    pipeline->magic = TEYRA_VK_MAGIC_PIPELINE;
    pipeline->device = device;
    pipeline->push_constant_bytes = push_constant_bytes;
    pipeline->bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    *out = pipeline;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_compute_pipeline_create(teyra_vk_device *device, teyra_vk_shader *shader,
                                         const char *entry, teyra_vk_descriptor_layout *layout,
                                         uint32_t push_constant_bytes, teyra_vk_pipeline **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (shader == NULL || shader->magic != TEYRA_VK_MAGIC_SHADER) return fail(TEYRA_VK_INVALID_ARGUMENT, "compute shader is not valid");
    if (entry == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "compute entry point is missing");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "compute_pipeline_create needs an output handle");
    *out = NULL;
    if (push_constant_bytes > 256 || push_constant_bytes % 4 != 0) return fail(TEYRA_VK_LIMIT_EXCEEDED, "push constant bytes are invalid");
    teyra_vk_pipeline *pipeline = (teyra_vk_pipeline *)calloc(1, sizeof(teyra_vk_pipeline));
    if (pipeline == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "pipeline allocation failed");
    const int32_t layout_status = create_pipeline_layout(device, layout, push_constant_bytes,
        VK_SHADER_STAGE_COMPUTE_BIT, &pipeline->layout);
    if (layout_status != TEYRA_VK_OK) { free(pipeline); return layout_status; }
    VkComputePipelineCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    info.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    info.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    info.stage.module = shader->handle;
    info.stage.pName = entry;
    info.layout = pipeline->layout;
    const VkResult result = vkCreateComputePipelines(device->handle, VK_NULL_HANDLE, 1, &info, NULL, &pipeline->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateComputePipelines");
        vkDestroyPipelineLayout(device->handle, pipeline->layout, NULL);
        free(pipeline);
        return status;
    }
    pipeline->magic = TEYRA_VK_MAGIC_PIPELINE;
    pipeline->device = device;
    pipeline->push_constant_bytes = push_constant_bytes;
    pipeline->bind_point = VK_PIPELINE_BIND_POINT_COMPUTE;
    *out = pipeline;
    return TEYRA_VK_OK;
}

void teyra_vk_pipeline_destroy(teyra_vk_pipeline *pipeline) {
    if (pipeline == NULL || pipeline->magic != TEYRA_VK_MAGIC_PIPELINE) return;
    vkDestroyPipeline(pipeline->device->handle, pipeline->handle, NULL);
    vkDestroyPipelineLayout(pipeline->device->handle, pipeline->layout, NULL);
    pipeline->magic = 0;
    free(pipeline);
}

// ---------------------------------------------------------------------------
// Descriptor pools and sets
// ---------------------------------------------------------------------------

struct teyra_vk_descriptor_pool {
    uint32_t magic;
    teyra_vk_device *device;
    VkDescriptorPool handle;
};

int32_t teyra_vk_descriptor_pool_create(teyra_vk_device *device, uint32_t max_sets,
                                        uint32_t uniform_buffers, uint32_t storage_buffers,
                                        uint32_t sampled_textures, uint32_t storage_textures,
                                        uint32_t samplers,
                                        teyra_vk_descriptor_pool **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor_pool_create needs an output handle");
    *out = NULL;
    if (max_sets == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor pool max_sets must be nonzero");
    VkDescriptorPoolSize sizes[5];
    uint32_t size_count = 0;
    if (uniform_buffers > 0) { sizes[size_count].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER; sizes[size_count].descriptorCount = uniform_buffers; size_count += 1; }
    if (storage_buffers > 0) { sizes[size_count].type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; sizes[size_count].descriptorCount = storage_buffers; size_count += 1; }
    if (sampled_textures > 0) { sizes[size_count].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; sizes[size_count].descriptorCount = sampled_textures; size_count += 1; }
    if (storage_textures > 0) { sizes[size_count].type = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE; sizes[size_count].descriptorCount = storage_textures; size_count += 1; }
    if (samplers > 0) { sizes[size_count].type = VK_DESCRIPTOR_TYPE_SAMPLER; sizes[size_count].descriptorCount = samplers; size_count += 1; }
    VkDescriptorPoolCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    info.maxSets = max_sets;
    info.poolSizeCount = size_count;
    info.pPoolSizes = sizes;
    teyra_vk_descriptor_pool *pool = (teyra_vk_descriptor_pool *)calloc(1, sizeof(teyra_vk_descriptor_pool));
    if (pool == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "descriptor pool allocation failed");
    const VkResult result = vkCreateDescriptorPool(device->handle, &info, NULL, &pool->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateDescriptorPool");
        free(pool);
        return status;
    }
    pool->magic = TEYRA_VK_MAGIC_POOL;
    pool->device = device;
    *out = pool;
    return TEYRA_VK_OK;
}

void teyra_vk_descriptor_pool_destroy(teyra_vk_descriptor_pool *pool) {
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_POOL) return;
    vkDestroyDescriptorPool(pool->device->handle, pool->handle, NULL);
    pool->magic = 0;
    free(pool);
}

int32_t teyra_vk_descriptor_pool_reset(teyra_vk_descriptor_pool *pool) {
    clear_error();
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_POOL) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor pool is not valid");
    return ok_or_fail(vkResetDescriptorPool(pool->device->handle, pool->handle, 0), "vkResetDescriptorPool");
}

struct teyra_vk_descriptor_set {
    uint32_t magic;
    teyra_vk_descriptor_pool *pool;
    teyra_vk_descriptor_layout *layout;
    VkDescriptorSet handle;
};

int32_t teyra_vk_descriptor_set_alloc(teyra_vk_descriptor_pool *pool,
                                      teyra_vk_descriptor_layout *layout,
                                      teyra_vk_descriptor_set **out) {
    clear_error();
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_POOL) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor pool is not valid");
    if (layout == NULL || layout->magic != TEYRA_VK_MAGIC_LAYOUT) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor layout is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor_set_alloc needs an output handle");
    *out = NULL;
    VkDescriptorSetAllocateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    info.descriptorPool = pool->handle;
    info.descriptorSetCount = 1;
    info.pSetLayouts = &layout->handle;
    VkDescriptorSet set_handle = VK_NULL_HANDLE;
    const VkResult result = vkAllocateDescriptorSets(pool->device->handle, &info, &set_handle);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkAllocateDescriptorSets");
    teyra_vk_descriptor_set *set = (teyra_vk_descriptor_set *)calloc(1, sizeof(teyra_vk_descriptor_set));
    if (set == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "descriptor set allocation failed");
    set->magic = TEYRA_VK_MAGIC_SET;
    set->pool = pool;
    set->layout = layout;
    set->handle = set_handle;
    *out = set;
    return TEYRA_VK_OK;
}

static int32_t validate_binding(teyra_vk_descriptor_set *set, uint32_t binding, uint32_t type) {
    if (set == NULL || set->magic != TEYRA_VK_MAGIC_SET) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor set is not valid");
    uint32_t index = 0;
    while (index < set->layout->binding_count) {
        if (set->layout->bindings[index] == binding) {
            if (set->layout->types[index] != type) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor binding %u has the wrong type", binding);
            if (set->layout->counts[index] != 1) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor binding %u requires an array update", binding);
            return TEYRA_VK_OK;
        }
        index += 1;
    }
    return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor binding %u is not declared", binding);
}

int32_t teyra_vk_descriptor_set_write_uniform(teyra_vk_descriptor_set *set, uint32_t binding,
                                              teyra_vk_buffer *buffer, uint64_t offset, uint64_t size) {
    clear_error();
    const int32_t valid = validate_binding(set, binding, TEYRA_VK_BINDING_UNIFORM_BUFFER);
    if (valid != TEYRA_VK_OK) return valid;
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "uniform buffer is not valid");
    if (offset > buffer->size || (size != 0 && size > buffer->size - offset)) return fail(TEYRA_VK_INVALID_ARGUMENT, "uniform range is out of bounds");
    VkDescriptorBufferInfo buffer_info;
    buffer_info.buffer = buffer->handle;
    buffer_info.offset = offset;
    buffer_info.range = size == 0 ? VK_WHOLE_SIZE : size;
    VkWriteDescriptorSet write;
    memset(&write, 0, sizeof(write));
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set->handle;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    write.pBufferInfo = &buffer_info;
    vkUpdateDescriptorSets(set->pool->device->handle, 1, &write, 0, NULL);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_descriptor_set_write_storage(teyra_vk_descriptor_set *set, uint32_t binding,
                                              teyra_vk_buffer *buffer, uint64_t offset, uint64_t size) {
    clear_error();
    const int32_t valid = validate_binding(set, binding, TEYRA_VK_BINDING_STORAGE_BUFFER);
    if (valid != TEYRA_VK_OK) return valid;
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "storage buffer is not valid");
    if (offset > buffer->size || (size != 0 && size > buffer->size - offset)) return fail(TEYRA_VK_INVALID_ARGUMENT, "storage range is out of bounds");
    VkDescriptorBufferInfo buffer_info;
    buffer_info.buffer = buffer->handle;
    buffer_info.offset = offset;
    buffer_info.range = size == 0 ? VK_WHOLE_SIZE : size;
    VkWriteDescriptorSet write;
    memset(&write, 0, sizeof(write));
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set->handle;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    write.pBufferInfo = &buffer_info;
    vkUpdateDescriptorSets(set->pool->device->handle, 1, &write, 0, NULL);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_descriptor_set_write_texture(teyra_vk_descriptor_set *set, uint32_t binding,
                                              teyra_vk_texture *texture, teyra_vk_sampler *sampler) {
    clear_error();
    const int32_t valid = validate_binding(set, binding, TEYRA_VK_BINDING_SAMPLED_TEXTURE);
    if (valid != TEYRA_VK_OK) return valid;
    if (texture == NULL || texture->magic != TEYRA_VK_MAGIC_TEXTURE) return fail(TEYRA_VK_INVALID_ARGUMENT, "sampled texture is not valid");
    if (sampler == NULL || sampler->magic != TEYRA_VK_MAGIC_SAMPLER) return fail(TEYRA_VK_INVALID_ARGUMENT, "sampler is not valid");
    VkDescriptorImageInfo image_info;
    image_info.sampler = sampler->handle;
    image_info.imageView = texture->view;
    image_info.imageLayout = texture->owner != NULL ? texture->owner->layout : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    VkWriteDescriptorSet write;
    memset(&write, 0, sizeof(write));
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set->handle;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.pImageInfo = &image_info;
    vkUpdateDescriptorSets(set->pool->device->handle, 1, &write, 0, NULL);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_descriptor_set_write_storage_texture(teyra_vk_descriptor_set *set,
                                                      uint32_t binding,
                                                      teyra_vk_texture *texture) {
    clear_error();
    const int32_t valid = validate_binding(set, binding, TEYRA_VK_BINDING_STORAGE_TEXTURE);
    if (valid != TEYRA_VK_OK) return valid;
    if (texture == NULL || texture->magic != TEYRA_VK_MAGIC_TEXTURE) return fail(TEYRA_VK_INVALID_ARGUMENT, "storage texture is not valid");
    VkDescriptorImageInfo image_info;
    image_info.sampler = VK_NULL_HANDLE;
    image_info.imageView = texture->view;
    image_info.imageLayout = texture->owner != NULL ? texture->owner->layout : VK_IMAGE_LAYOUT_GENERAL;
    VkWriteDescriptorSet write;
    memset(&write, 0, sizeof(write));
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = set->handle;
    write.dstBinding = binding;
    write.descriptorCount = 1;
    write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
    write.pImageInfo = &image_info;
    vkUpdateDescriptorSets(set->pool->device->handle, 1, &write, 0, NULL);
    return TEYRA_VK_OK;
}

// ---------------------------------------------------------------------------
// Command pools and buffers
// ---------------------------------------------------------------------------

struct teyra_vk_command_pool {
    uint32_t magic;
    teyra_vk_device *device;
    VkCommandPool handle;
};

int32_t teyra_vk_command_pool_create(teyra_vk_device *device, teyra_vk_command_pool **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "command_pool_create needs an output handle");
    *out = NULL;
    VkCommandPoolCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    info.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    info.queueFamilyIndex = device->queue_family;
    teyra_vk_command_pool *pool = (teyra_vk_command_pool *)calloc(1, sizeof(teyra_vk_command_pool));
    if (pool == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "command pool allocation failed");
    const VkResult result = vkCreateCommandPool(device->handle, &info, NULL, &pool->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateCommandPool");
        free(pool);
        return status;
    }
    pool->magic = TEYRA_VK_MAGIC_CMDPOOL;
    pool->device = device;
    *out = pool;
    return TEYRA_VK_OK;
}

void teyra_vk_command_pool_destroy(teyra_vk_command_pool *pool) {
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_CMDPOOL) return;
    vkDestroyCommandPool(pool->device->handle, pool->handle, NULL);
    pool->magic = 0;
    free(pool);
}

int32_t teyra_vk_command_pool_reset(teyra_vk_command_pool *pool) {
    clear_error();
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_CMDPOOL) return fail(TEYRA_VK_INVALID_ARGUMENT, "command pool is not valid");
    return ok_or_fail(vkResetCommandPool(pool->device->handle, pool->handle, 0), "vkResetCommandPool");
}

struct teyra_vk_query_pool {
    uint32_t magic;
    teyra_vk_device *device;
    VkQueryPool handle;
    uint32_t type;
    uint32_t count;
};

struct teyra_vk_command_buffer {
    uint32_t magic;
    teyra_vk_command_pool *pool;
    VkCommandBuffer handle;
    int recording;
    int in_render_pass;
    VkPipelineLayout bound_layout;
    VkPipelineBindPoint bound_bind_point;
    int has_pipeline;
};

int32_t teyra_vk_command_buffer_create(teyra_vk_command_pool *pool,
                                       teyra_vk_command_buffer **out) {
    clear_error();
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_CMDPOOL) return fail(TEYRA_VK_INVALID_ARGUMENT, "command pool is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "command_buffer_create needs an output handle");
    *out = NULL;
    VkCommandBufferAllocateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    info.commandPool = pool->handle;
    info.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    info.commandBufferCount = 1;
    VkCommandBuffer handle = VK_NULL_HANDLE;
    const VkResult result = vkAllocateCommandBuffers(pool->device->handle, &info, &handle);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkAllocateCommandBuffers");
    teyra_vk_command_buffer *command = (teyra_vk_command_buffer *)calloc(1, sizeof(teyra_vk_command_buffer));
    if (command == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "command buffer allocation failed");
    command->magic = TEYRA_VK_MAGIC_CMD;
    command->pool = pool;
    command->handle = handle;
    *out = command;
    return TEYRA_VK_OK;
}

void teyra_vk_command_buffer_destroy(teyra_vk_command_buffer *command) {
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return;
    vkFreeCommandBuffers(command->pool->device->handle, command->pool->handle, 1, &command->handle);
    command->magic = 0;
    free(command);
}

static int require_recording(teyra_vk_command_buffer *command) {
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    return TEYRA_VK_OK;
}

int32_t teyra_vk_command_begin(teyra_vk_command_buffer *command, int32_t one_time_submit) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is already recording");
    VkCommandBufferBeginInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    info.flags = one_time_submit != 0 ? VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT : 0;
    const int32_t status = ok_or_fail(vkBeginCommandBuffer(command->handle, &info), "vkBeginCommandBuffer");
    if (status == TEYRA_VK_OK) {
        command->recording = 1;
        command->in_render_pass = 0;
        command->has_pipeline = 0;
        command->bound_layout = VK_NULL_HANDLE;
    }
    return status;
}

int32_t teyra_vk_command_end(teyra_vk_command_buffer *command) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    const int32_t status = ok_or_fail(vkEndCommandBuffer(command->handle), "vkEndCommandBuffer");
    if (status == TEYRA_VK_OK) {
        command->recording = 0;
        command->in_render_pass = 0;
    }
    return status;
}

int32_t teyra_vk_command_reset(teyra_vk_command_buffer *command) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    const int32_t status = ok_or_fail(vkResetCommandBuffer(command->handle, 0), "vkResetCommandBuffer");
    if (status == TEYRA_VK_OK) {
        command->recording = 0;
        command->in_render_pass = 0;
        command->has_pipeline = 0;
        command->bound_layout = VK_NULL_HANDLE;
    }
    return status;
}

static VkClearValue clear_value(const float *colors, uint32_t index, float depth, uint32_t stencil, int depth_value) {
    VkClearValue value;
    memset(&value, 0, sizeof(value));
    if (depth_value) {
        value.depthStencil.depth = depth;
        value.depthStencil.stencil = stencil;
    } else {
        value.color.float32[0] = colors != NULL ? colors[index * 4 + 0] : 0.0f;
        value.color.float32[1] = colors != NULL ? colors[index * 4 + 1] : 0.0f;
        value.color.float32[2] = colors != NULL ? colors[index * 4 + 2] : 0.0f;
        value.color.float32[3] = colors != NULL ? colors[index * 4 + 3] : 0.0f;
    }
    return value;
}

int32_t teyra_vk_cmd_begin_render_pass(teyra_vk_command_buffer *command,
                                       teyra_vk_render_pass *render_pass,
                                       teyra_vk_framebuffer *framebuffer,
                                       const float *clear_colors, uint32_t color_count,
                                       float clear_depth, uint32_t clear_stencil,
                                       int32_t has_depth) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    if (render_pass == NULL || render_pass->magic != TEYRA_VK_MAGIC_PASS) return fail(TEYRA_VK_INVALID_ARGUMENT, "render pass is not valid");
    if (framebuffer == NULL || framebuffer->magic != TEYRA_VK_MAGIC_FRAMEBUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "framebuffer is not valid");
    if (color_count != render_pass->color_count) return fail(TEYRA_VK_INVALID_ARGUMENT, "clear color count does not match the render pass");
    if (command->in_render_pass) return fail(TEYRA_VK_INVALID_ARGUMENT, "a render pass is already active");
    VkClearValue values[TEYRA_VK_MAX_COLOR_ATTACHMENTS + 1];
    uint32_t index = 0;
    while (index < color_count) { values[index] = clear_value(clear_colors, index, clear_depth, clear_stencil, 0); index += 1; }
    uint32_t value_count = color_count;
    if (has_depth != 0) { values[value_count] = clear_value(clear_colors, 0, clear_depth, clear_stencil, 1); value_count += 1; }
    VkRenderPassBeginInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    info.renderPass = render_pass->handle;
    info.framebuffer = framebuffer->handle;
    info.renderArea.offset.x = 0;
    info.renderArea.offset.y = 0;
    info.renderArea.extent.width = render_pass->color_count > 0 ? 1 : 1;
    info.clearValueCount = value_count;
    info.pClearValues = value_count > 0 ? values : NULL;
    info.renderArea.extent.width = framebuffer->width;
    info.renderArea.extent.height = framebuffer->height;
    vkCmdBeginRenderPass(command->handle, &info, VK_SUBPASS_CONTENTS_INLINE);
    command->in_render_pass = 1;
    command->has_pipeline = 0;
    command->bound_layout = VK_NULL_HANDLE;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_end_render_pass(teyra_vk_command_buffer *command) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    if (!command->in_render_pass) return fail(TEYRA_VK_INVALID_ARGUMENT, "no render pass is active");
    vkCmdEndRenderPass(command->handle);
    command->in_render_pass = 0;
    command->has_pipeline = 0;
    command->bound_layout = VK_NULL_HANDLE;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_bind_graphics_pipeline(teyra_vk_command_buffer *command,
                                            teyra_vk_pipeline *pipeline) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    if (pipeline == NULL || pipeline->magic != TEYRA_VK_MAGIC_PIPELINE) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline is not valid");
    if (pipeline->bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline is not a graphics pipeline");
    vkCmdBindPipeline(command->handle, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->handle);
    command->bound_layout = pipeline->layout;
    command->bound_bind_point = VK_PIPELINE_BIND_POINT_GRAPHICS;
    command->has_pipeline = 1;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_bind_compute_pipeline(teyra_vk_command_buffer *command,
                                           teyra_vk_pipeline *pipeline) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    if (pipeline == NULL || pipeline->magic != TEYRA_VK_MAGIC_PIPELINE) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline is not valid");
    if (pipeline->bind_point != VK_PIPELINE_BIND_POINT_COMPUTE) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline is not a compute pipeline");
    vkCmdBindPipeline(command->handle, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline->handle);
    command->bound_layout = pipeline->layout;
    command->bound_bind_point = VK_PIPELINE_BIND_POINT_COMPUTE;
    command->has_pipeline = 1;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_bind_descriptor_set(teyra_vk_command_buffer *command,
                                         teyra_vk_descriptor_set *set, uint32_t bind_point) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    if (set == NULL || set->magic != TEYRA_VK_MAGIC_SET) return fail(TEYRA_VK_INVALID_ARGUMENT, "descriptor set is not valid");
    if (!command->has_pipeline) return fail(TEYRA_VK_INVALID_ARGUMENT, "no pipeline is bound");
    if (bind_point == TEYRA_VK_BIND_GRAPHICS && command->bound_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "graphics descriptor set bound while a compute pipeline is active");
    }
    if (bind_point == TEYRA_VK_BIND_COMPUTE && command->bound_bind_point != VK_PIPELINE_BIND_POINT_COMPUTE) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "compute descriptor set bound while a graphics pipeline is active");
    }
    VkPipelineBindPoint point = bind_point == TEYRA_VK_BIND_COMPUTE ? VK_PIPELINE_BIND_POINT_COMPUTE : VK_PIPELINE_BIND_POINT_GRAPHICS;
    vkCmdBindDescriptorSets(command->handle, point, command->bound_layout, 0, 1, &set->handle, 0, NULL);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_push_constants(teyra_vk_command_buffer *command,
                                    teyra_vk_pipeline *pipeline, uint32_t stage_flags,
                                    uint32_t offset, uint32_t size, const void *data) {
    clear_error();
    if (command == NULL || command->magic != TEYRA_VK_MAGIC_CMD) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not valid");
    if (!command->recording) return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not recording");
    if (pipeline == NULL || pipeline->magic != TEYRA_VK_MAGIC_PIPELINE) return fail(TEYRA_VK_INVALID_ARGUMENT, "pipeline is not valid");
    if (data == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "push constant data is null");
    if (size > pipeline->push_constant_bytes || offset + size > pipeline->push_constant_bytes) {
        return fail(TEYRA_VK_LIMIT_EXCEEDED, "push constant range exceeds the pipeline layout");
    }
    if (size % 4 != 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "push constant size must be 4-byte aligned");
    vkCmdPushConstants(command->handle, pipeline->layout, (VkShaderStageFlags)stage_flags, offset, size, data);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_set_viewport(teyra_vk_command_buffer *command, float x, float y,
                                  float width, float height, float min_depth, float max_depth) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (width <= 0.0f || height <= 0.0f) return fail(TEYRA_VK_INVALID_ARGUMENT, "viewport size must be positive");
    VkViewport viewport;
    viewport.x = x; viewport.y = y; viewport.width = width; viewport.height = height;
    viewport.minDepth = min_depth; viewport.maxDepth = max_depth;
    vkCmdSetViewport(command->handle, 0, 1, &viewport);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_set_scissor(teyra_vk_command_buffer *command, int32_t x, int32_t y,
                                 uint32_t width, uint32_t height) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    VkRect2D scissor;
    scissor.offset.x = x; scissor.offset.y = y; scissor.extent.width = width; scissor.extent.height = height;
    vkCmdSetScissor(command->handle, 0, 1, &scissor);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_bind_vertex_buffer(teyra_vk_command_buffer *command, uint32_t binding,
                                        teyra_vk_buffer *buffer, uint64_t offset) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "vertex buffer is not valid");
    if (binding >= 16) return fail(TEYRA_VK_LIMIT_EXCEEDED, "vertex binding index exceeds 16");
    if (offset > buffer->size) return fail(TEYRA_VK_INVALID_ARGUMENT, "vertex buffer offset is out of bounds");
    VkDeviceSize offsets[1] = { (VkDeviceSize)offset };
    vkCmdBindVertexBuffers(command->handle, binding, 1, &buffer->handle, offsets);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_bind_index_buffer(teyra_vk_command_buffer *command,
                                       teyra_vk_buffer *buffer, uint64_t offset,
                                       uint32_t index_type) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "index buffer is not valid");
    if (index_type != VK_INDEX_TYPE_UINT16 && index_type != VK_INDEX_TYPE_UINT32) return fail(TEYRA_VK_INVALID_ARGUMENT, "index type is invalid");
    if (offset > buffer->size) return fail(TEYRA_VK_INVALID_ARGUMENT, "index buffer offset is out of bounds");
    vkCmdBindIndexBuffer(command->handle, buffer->handle, offset, (VkIndexType)index_type);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_draw(teyra_vk_command_buffer *command, uint32_t vertex_count,
                          uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (!command->in_render_pass) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw called outside a render pass");
    if (!command->has_pipeline || command->bound_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw called without a graphics pipeline");
    if (vertex_count == 0 || instance_count == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw count must be nonzero");
    vkCmdDraw(command->handle, vertex_count, instance_count, first_vertex, first_instance);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_draw_indexed(teyra_vk_command_buffer *command, uint32_t index_count,
                                  uint32_t instance_count, uint32_t first_index,
                                  int32_t vertex_offset, uint32_t first_instance) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (!command->in_render_pass) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw_indexed called outside a render pass");
    if (!command->has_pipeline || command->bound_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw_indexed called without a graphics pipeline");
    if (index_count == 0 || instance_count == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw_indexed count must be nonzero");
    vkCmdDrawIndexed(command->handle, index_count, instance_count, first_index, vertex_offset, first_instance);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_draw_indirect(teyra_vk_command_buffer *command,
                                   teyra_vk_buffer *buffer, uint64_t offset,
                                   uint32_t draw_count, uint32_t stride) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (!command->in_render_pass) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw_indirect called outside a render pass");
    if (!command->has_pipeline || command->bound_bind_point != VK_PIPELINE_BIND_POINT_GRAPHICS) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw_indirect called without a graphics pipeline");
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "indirect buffer is not valid");
    if (draw_count == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "draw_indirect count must be nonzero");
    if (stride == 0) stride = (uint32_t)sizeof(VkDrawIndirectCommand);
    vkCmdDrawIndirect(command->handle, buffer->handle, offset, draw_count, stride);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_dispatch(teyra_vk_command_buffer *command, uint32_t x, uint32_t y,
                              uint32_t z) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (!command->has_pipeline || command->bound_bind_point != VK_PIPELINE_BIND_POINT_COMPUTE) return fail(TEYRA_VK_INVALID_ARGUMENT, "dispatch called without a compute pipeline");
    if (x == 0 || y == 0 || z == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "dispatch group count must be nonzero");
    vkCmdDispatch(command->handle, x, y, z);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_dispatch_indirect(teyra_vk_command_buffer *command,
                                       teyra_vk_buffer *buffer, uint64_t offset) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (!command->has_pipeline || command->bound_bind_point != VK_PIPELINE_BIND_POINT_COMPUTE) return fail(TEYRA_VK_INVALID_ARGUMENT, "dispatch_indirect called without a compute pipeline");
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "indirect buffer is not valid");
    vkCmdDispatchIndirect(command->handle, buffer->handle, offset);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_copy_buffer(teyra_vk_command_buffer *command,
                                 teyra_vk_buffer *source, uint64_t source_offset,
                                 teyra_vk_buffer *destination, uint64_t destination_offset,
                                 uint64_t bytes) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (source == NULL || source->magic != TEYRA_VK_MAGIC_BUFFER || destination == NULL || destination->magic != TEYRA_VK_MAGIC_BUFFER) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "copy buffer handles are not valid");
    }
    if (bytes == 0 || source_offset > source->size || bytes > source->size - source_offset ||
        destination_offset > destination->size || bytes > destination->size - destination_offset) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "copy buffer range is out of bounds");
    }
    VkBufferCopy region;
    region.srcOffset = source_offset; region.dstOffset = destination_offset; region.size = bytes;
    vkCmdCopyBuffer(command->handle, source->handle, destination->handle, 1, &region);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_copy_buffer_to_texture(teyra_vk_command_buffer *command,
                                            teyra_vk_buffer *source, uint64_t source_offset,
                                            uint32_t bytes_per_row, uint32_t rows_per_image,
                                            teyra_vk_texture *destination,
                                            uint32_t destination_mip, uint32_t destination_layer,
                                            uint32_t x, uint32_t y, uint32_t z,
                                            uint32_t width, uint32_t height, uint32_t depth) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (source == NULL || source->magic != TEYRA_VK_MAGIC_BUFFER || destination == NULL || destination->magic != TEYRA_VK_MAGIC_TEXTURE) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "copy buffer-to-texture handles are not valid");
    }
    if (width == 0 || height == 0 || depth == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "copy extent must be nonzero");
    if (destination_mip >= destination->mip_levels || destination_layer >= destination->array_layers) return fail(TEYRA_VK_INVALID_ARGUMENT, "copy mip or layer is out of range");
    VkBufferImageCopy region;
    memset(&region, 0, sizeof(region));
    region.bufferOffset = source_offset;
    region.bufferRowLength = bytes_per_row == 0 ? 0 : 0;
    region.bufferImageHeight = rows_per_image == 0 ? 0 : 0;
    region.imageSubresource.aspectMask = destination->aspect;
    region.imageSubresource.mipLevel = destination_mip;
    region.imageSubresource.baseArrayLayer = destination_layer;
    region.imageSubresource.layerCount = 1;
    region.imageOffset.x = (int32_t)x; region.imageOffset.y = (int32_t)y; region.imageOffset.z = (int32_t)z;
    region.imageExtent.width = width; region.imageExtent.height = height; region.imageExtent.depth = depth;
    // The portable contract passes bytes per row and rows per image; Vulkan
    // expects texels per row and rows per image. Reject a non-integral pitch
    // instead of silently truncating it.
    if (bytes_per_row != 0) {
        const uint32_t texel = format_texel_bytes(destination->format);
        if (bytes_per_row % texel != 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "bytes_per_row is not texel aligned");
        region.bufferRowLength = bytes_per_row / texel;
    }
    if (rows_per_image != 0) region.bufferImageHeight = rows_per_image;
    vkCmdCopyBufferToImage(command->handle, source->handle, destination->image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_copy_texture_to_buffer(teyra_vk_command_buffer *command,
                                            teyra_vk_texture *source,
                                            uint32_t source_mip, uint32_t source_layer,
                                            uint32_t x, uint32_t y, uint32_t z,
                                            uint32_t width, uint32_t height, uint32_t depth,
                                            teyra_vk_buffer *destination,
                                            uint64_t destination_offset,
                                            uint32_t bytes_per_row, uint32_t rows_per_image) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (source == NULL || source->magic != TEYRA_VK_MAGIC_TEXTURE || destination == NULL || destination->magic != TEYRA_VK_MAGIC_BUFFER) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "copy texture-to-buffer handles are not valid");
    }
    if (width == 0 || height == 0 || depth == 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "copy extent must be nonzero");
    if (source_mip >= source->mip_levels || source_layer >= source->array_layers) return fail(TEYRA_VK_INVALID_ARGUMENT, "copy mip or layer is out of range");
    VkBufferImageCopy region;
    memset(&region, 0, sizeof(region));
    region.bufferOffset = destination_offset;
    if (bytes_per_row != 0) {
        const uint32_t texel = format_texel_bytes(source->format);
        if (bytes_per_row % texel != 0) return fail(TEYRA_VK_INVALID_ARGUMENT, "bytes_per_row is not texel aligned");
        region.bufferRowLength = bytes_per_row / texel;
    }
    if (rows_per_image != 0) region.bufferImageHeight = rows_per_image;
    region.imageSubresource.aspectMask = source->aspect;
    region.imageSubresource.mipLevel = source_mip;
    region.imageSubresource.baseArrayLayer = source_layer;
    region.imageSubresource.layerCount = 1;
    region.imageOffset.x = (int32_t)x; region.imageOffset.y = (int32_t)y; region.imageOffset.z = (int32_t)z;
    region.imageExtent.width = width; region.imageExtent.height = height; region.imageExtent.depth = depth;
    vkCmdCopyImageToBuffer(command->handle, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           destination->handle, 1, &region);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_copy_texture(teyra_vk_command_buffer *command,
                                  teyra_vk_texture *source, uint32_t source_mip,
                                  uint32_t source_layer, uint32_t source_x, uint32_t source_y,
                                  uint32_t source_z, uint32_t source_width,
                                  uint32_t source_height, uint32_t source_depth,
                                  teyra_vk_texture *destination, uint32_t destination_mip,
                                  uint32_t destination_layer, uint32_t destination_x,
                                  uint32_t destination_y, uint32_t destination_z) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (source == NULL || source->magic != TEYRA_VK_MAGIC_TEXTURE || destination == NULL || destination->magic != TEYRA_VK_MAGIC_TEXTURE) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "copy texture handles are not valid");
    }
    if (source_mip >= source->mip_levels || source_layer >= source->array_layers ||
        destination_mip >= destination->mip_levels || destination_layer >= destination->array_layers) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "copy mip or layer is out of range");
    }
    VkImageCopy region;
    memset(&region, 0, sizeof(region));
    region.srcSubresource.aspectMask = source->aspect;
    region.srcSubresource.mipLevel = source_mip;
    region.srcSubresource.baseArrayLayer = source_layer;
    region.srcSubresource.layerCount = 1;
    region.srcOffset.x = (int32_t)source_x; region.srcOffset.y = (int32_t)source_y; region.srcOffset.z = (int32_t)source_z;
    region.dstSubresource.aspectMask = destination->aspect;
    region.dstSubresource.mipLevel = destination_mip;
    region.dstSubresource.baseArrayLayer = destination_layer;
    region.dstSubresource.layerCount = 1;
    region.dstOffset.x = (int32_t)destination_x; region.dstOffset.y = (int32_t)destination_y; region.dstOffset.z = (int32_t)destination_z;
    region.extent.width = source_width; region.extent.height = source_height; region.extent.depth = source_depth;
    vkCmdCopyImage(command->handle, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_blit_texture(teyra_vk_command_buffer *command,
                                  teyra_vk_texture *source, uint32_t source_mip,
                                  uint32_t source_layer, uint32_t source_x, uint32_t source_y,
                                  uint32_t source_z, uint32_t source_width,
                                  uint32_t source_height, uint32_t source_depth,
                                  teyra_vk_texture *destination, uint32_t destination_mip,
                                  uint32_t destination_layer, uint32_t destination_x,
                                  uint32_t destination_y, uint32_t destination_z,
                                  uint32_t destination_width, uint32_t destination_height,
                                  uint32_t destination_depth, uint32_t filter) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (source == NULL || source->magic != TEYRA_VK_MAGIC_TEXTURE || destination == NULL || destination->magic != TEYRA_VK_MAGIC_TEXTURE) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "blit texture handles are not valid");
    }
    if (source_mip >= source->mip_levels || source_layer >= source->array_layers ||
        destination_mip >= destination->mip_levels || destination_layer >= destination->array_layers) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "blit mip or layer is out of range");
    }
    if (source_width == 0 || source_height == 0 || source_depth == 0 ||
        destination_width == 0 || destination_height == 0 || destination_depth == 0) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "blit extent must be nonzero");
    }
    VkImageBlit region;
    memset(&region, 0, sizeof(region));
    region.srcSubresource.aspectMask = source->aspect;
    region.srcSubresource.mipLevel = source_mip;
    region.srcSubresource.baseArrayLayer = source_layer;
    region.srcSubresource.layerCount = 1;
    region.srcOffsets[0] = (VkOffset3D){ (int32_t)source_x, (int32_t)source_y, (int32_t)source_z };
    region.srcOffsets[1] = (VkOffset3D){ (int32_t)(source_x + source_width), (int32_t)(source_y + source_height), (int32_t)(source_z + source_depth) };
    region.dstSubresource.aspectMask = destination->aspect;
    region.dstSubresource.mipLevel = destination_mip;
    region.dstSubresource.baseArrayLayer = destination_layer;
    region.dstSubresource.layerCount = 1;
    region.dstOffsets[0] = (VkOffset3D){ (int32_t)destination_x, (int32_t)destination_y, (int32_t)destination_z };
    region.dstOffsets[1] = (VkOffset3D){ (int32_t)(destination_x + destination_width), (int32_t)(destination_y + destination_height), (int32_t)(destination_z + destination_depth) };
    vkCmdBlitImage(command->handle, source->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   destination->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region,
                   filter == TEYRA_VK_FILTER_NEAREST ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_barrier_buffer(teyra_vk_command_buffer *command,
                                    teyra_vk_buffer *buffer, uint64_t offset, uint64_t size,
                                    uint64_t source_stage, uint64_t destination_stage,
                                    uint32_t source_access, uint32_t destination_access) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (buffer == NULL || buffer->magic != TEYRA_VK_MAGIC_BUFFER) return fail(TEYRA_VK_INVALID_ARGUMENT, "barrier buffer is not valid");
    if (offset > buffer->size || (size != 0 && size > buffer->size - offset)) return fail(TEYRA_VK_INVALID_ARGUMENT, "barrier buffer range is out of bounds");
    VkBufferMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    barrier.srcAccessMask = source_access;
    barrier.dstAccessMask = destination_access;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.buffer = buffer->handle;
    barrier.offset = offset;
    barrier.size = size == 0 ? VK_WHOLE_SIZE : size;
    vkCmdPipelineBarrier(command->handle, (VkPipelineStageFlags)source_stage, (VkPipelineStageFlags)destination_stage,
                         0, 0, NULL, 1, &barrier, 0, NULL);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_barrier_texture(teyra_vk_command_buffer *command,
                                     teyra_vk_texture *texture,
                                     uint64_t source_stage, uint64_t destination_stage,
                                     uint32_t source_access, uint32_t destination_access,
                                     uint32_t old_layout, uint32_t new_layout,
                                     uint32_t base_mip, uint32_t mip_count,
                                     uint32_t base_layer, uint32_t layer_count) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (texture == NULL || texture->magic != TEYRA_VK_MAGIC_TEXTURE) return fail(TEYRA_VK_INVALID_ARGUMENT, "barrier texture is not valid");
    if (mip_count == 0 || base_mip + mip_count > texture->mip_levels) return fail(TEYRA_VK_INVALID_ARGUMENT, "barrier mip range is invalid");
    if (layer_count == 0 || base_layer + layer_count > texture->array_layers) return fail(TEYRA_VK_INVALID_ARGUMENT, "barrier layer range is invalid");
    VkImageMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.srcAccessMask = source_access;
    barrier.dstAccessMask = destination_access;
    barrier.oldLayout = (VkImageLayout)old_layout;
    barrier.newLayout = (VkImageLayout)new_layout;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = texture->image;
    barrier.subresourceRange.aspectMask = texture->aspect;
    barrier.subresourceRange.baseMipLevel = base_mip;
    barrier.subresourceRange.levelCount = mip_count;
    barrier.subresourceRange.baseArrayLayer = base_layer;
    barrier.subresourceRange.layerCount = layer_count;
    vkCmdPipelineBarrier(command->handle, (VkPipelineStageFlags)source_stage, (VkPipelineStageFlags)destination_stage,
                         0, 0, NULL, 0, NULL, 1, &barrier);
    if (texture->owner != NULL) texture->owner->layout = (VkImageLayout)new_layout;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_barrier_global(teyra_vk_command_buffer *command,
                                    uint64_t source_stage, uint64_t destination_stage,
                                    uint32_t source_access, uint32_t destination_access) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    VkMemoryBarrier barrier;
    memset(&barrier, 0, sizeof(barrier));
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = source_access;
    barrier.dstAccessMask = destination_access;
    vkCmdPipelineBarrier(command->handle, (VkPipelineStageFlags)source_stage, (VkPipelineStageFlags)destination_stage,
                         0, 1, &barrier, 0, NULL, 0, NULL);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_reset_query_pool(teyra_vk_command_buffer *command,
                                      teyra_vk_query_pool *pool, uint32_t first, uint32_t count) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_QUERY) return fail(TEYRA_VK_INVALID_ARGUMENT, "query pool is not valid");
    vkCmdResetQueryPool(command->handle, pool->handle, first, count);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_write_timestamp(teyra_vk_command_buffer *command,
                                     teyra_vk_query_pool *pool, uint32_t index,
                                     uint64_t stage) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_QUERY || pool->type != VK_QUERY_TYPE_TIMESTAMP) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "timestamp query pool is not valid");
    }
    if (stage == 0) stage = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    vkCmdWriteTimestamp(command->handle, (VkPipelineStageFlagBits)stage, pool->handle, index);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_begin_query(teyra_vk_command_buffer *command,
                                 teyra_vk_query_pool *pool, uint32_t index) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_QUERY || pool->type != VK_QUERY_TYPE_OCCLUSION) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "occlusion query pool is not valid");
    }
    vkCmdBeginQuery(command->handle, pool->handle, index, 0);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_end_query(teyra_vk_command_buffer *command,
                               teyra_vk_query_pool *pool, uint32_t index) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_QUERY || pool->type != VK_QUERY_TYPE_OCCLUSION) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "occlusion query pool is not valid");
    }
    vkCmdEndQuery(command->handle, pool->handle, index);
    return TEYRA_VK_OK;
}

static PFN_vkCmdBeginDebugUtilsLabelEXT cmd_begin_label(teyra_vk_command_buffer *command) {
    return (PFN_vkCmdBeginDebugUtilsLabelEXT)vkGetInstanceProcAddr(command->pool->device->instance->handle, "vkCmdBeginDebugUtilsLabelEXT");
}
static PFN_vkCmdEndDebugUtilsLabelEXT cmd_end_label(teyra_vk_command_buffer *command) {
    return (PFN_vkCmdEndDebugUtilsLabelEXT)vkGetInstanceProcAddr(command->pool->device->instance->handle, "vkCmdEndDebugUtilsLabelEXT");
}
static PFN_vkCmdInsertDebugUtilsLabelEXT cmd_insert_label(teyra_vk_command_buffer *command) {
    return (PFN_vkCmdInsertDebugUtilsLabelEXT)vkGetInstanceProcAddr(command->pool->device->instance->handle, "vkCmdInsertDebugUtilsLabelEXT");
}

static int32_t debug_label(teyra_vk_command_buffer *command, const char *name, uint32_t red,
                           uint32_t green, uint32_t blue, uint32_t alpha, int insert) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    if (name == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "debug label name is null");
    VkDebugUtilsLabelEXT label;
    memset(&label, 0, sizeof(label));
    label.sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_LABEL_EXT;
    label.pLabelName = name;
    label.color[0] = (float)(red & 0xff) / 255.0f;
    label.color[1] = (float)(green & 0xff) / 255.0f;
    label.color[2] = (float)(blue & 0xff) / 255.0f;
    label.color[3] = (float)(alpha & 0xff) / 255.0f;
    if (insert) {
        PFN_vkCmdInsertDebugUtilsLabelEXT function = cmd_insert_label(command);
        if (function == NULL) return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "debug insert label is unavailable");
        function(command->handle, &label);
    } else {
        PFN_vkCmdBeginDebugUtilsLabelEXT function = cmd_begin_label(command);
        if (function == NULL) return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "debug begin label is unavailable");
        function(command->handle, &label);
    }
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_begin_debug_label(teyra_vk_command_buffer *command, const char *name,
                                       uint32_t red, uint32_t green, uint32_t blue,
                                       uint32_t alpha) {
    return debug_label(command, name, red, green, blue, alpha, 0);
}

int32_t teyra_vk_cmd_end_debug_label(teyra_vk_command_buffer *command) {
    clear_error();
    const int32_t ready = require_recording(command);
    if (ready != TEYRA_VK_OK) return ready;
    PFN_vkCmdEndDebugUtilsLabelEXT function = cmd_end_label(command);
    if (function == NULL) return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "debug end label is unavailable");
    function(command->handle);
    return TEYRA_VK_OK;
}

int32_t teyra_vk_cmd_insert_debug_label(teyra_vk_command_buffer *command, const char *name,
                                        uint32_t red, uint32_t green, uint32_t blue,
                                        uint32_t alpha) {
    return debug_label(command, name, red, green, blue, alpha, 1);
}

// ---------------------------------------------------------------------------
// Fences, semaphores, queries and submission
// ---------------------------------------------------------------------------

struct teyra_vk_fence {
    uint32_t magic;
    teyra_vk_device *device;
    VkFence handle;
};

int32_t teyra_vk_fence_create(teyra_vk_device *device, int32_t signalled, teyra_vk_fence **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "fence_create needs an output handle");
    *out = NULL;
    VkFenceCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    info.flags = signalled != 0 ? VK_FENCE_CREATE_SIGNALED_BIT : 0;
    teyra_vk_fence *fence = (teyra_vk_fence *)calloc(1, sizeof(teyra_vk_fence));
    if (fence == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "fence allocation failed");
    const VkResult result = vkCreateFence(device->handle, &info, NULL, &fence->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateFence");
        free(fence);
        return status;
    }
    fence->magic = TEYRA_VK_MAGIC_FENCE;
    fence->device = device;
    *out = fence;
    return TEYRA_VK_OK;
}

void teyra_vk_fence_destroy(teyra_vk_fence *fence) {
    if (fence == NULL || fence->magic != TEYRA_VK_MAGIC_FENCE) return;
    vkDestroyFence(fence->device->handle, fence->handle, NULL);
    fence->magic = 0;
    free(fence);
}

int32_t teyra_vk_fence_wait(teyra_vk_fence *fence, uint64_t timeout_ns) {
    clear_error();
    if (fence == NULL || fence->magic != TEYRA_VK_MAGIC_FENCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "fence is not valid");
    const VkResult result = vkWaitForFences(fence->device->handle, 1, &fence->handle, VK_TRUE, timeout_ns);
    if (result == VK_TIMEOUT) return fail(TEYRA_VK_TIMEOUT, "fence wait timed out");
    return ok_or_fail(result, "vkWaitForFences");
}

int32_t teyra_vk_fence_status(teyra_vk_fence *fence) {
    clear_error();
    if (fence == NULL || fence->magic != TEYRA_VK_MAGIC_FENCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "fence is not valid");
    const VkResult result = vkGetFenceStatus(fence->device->handle, fence->handle);
    if (result == VK_SUCCESS) return TEYRA_VK_OK;
    if (result == VK_NOT_READY) return TEYRA_VK_TIMEOUT;
    return status_from_vk(result, "vkGetFenceStatus");
}

int32_t teyra_vk_fence_reset(teyra_vk_fence *fence) {
    clear_error();
    if (fence == NULL || fence->magic != TEYRA_VK_MAGIC_FENCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "fence is not valid");
    return ok_or_fail(vkResetFences(fence->device->handle, 1, &fence->handle), "vkResetFences");
}

struct teyra_vk_semaphore {
    uint32_t magic;
    teyra_vk_device *device;
    VkSemaphore handle;
};

int32_t teyra_vk_semaphore_create(teyra_vk_device *device, teyra_vk_semaphore **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "semaphore_create needs an output handle");
    *out = NULL;
    VkSemaphoreCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
    teyra_vk_semaphore *semaphore = (teyra_vk_semaphore *)calloc(1, sizeof(teyra_vk_semaphore));
    if (semaphore == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "semaphore allocation failed");
    const VkResult result = vkCreateSemaphore(device->handle, &info, NULL, &semaphore->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateSemaphore");
        free(semaphore);
        return status;
    }
    semaphore->magic = TEYRA_VK_MAGIC_SEMAPHORE;
    semaphore->device = device;
    *out = semaphore;
    return TEYRA_VK_OK;
}

void teyra_vk_semaphore_destroy(teyra_vk_semaphore *semaphore) {
    if (semaphore == NULL || semaphore->magic != TEYRA_VK_MAGIC_SEMAPHORE) return;
    vkDestroySemaphore(semaphore->device->handle, semaphore->handle, NULL);
    semaphore->magic = 0;
    free(semaphore);
}

int32_t teyra_vk_queue_submit(teyra_vk_device *device, teyra_vk_command_buffer *command,
                              teyra_vk_semaphore *wait_semaphore, uint64_t wait_stage,
                              teyra_vk_semaphore *signal_semaphore, teyra_vk_fence *fence) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (command != NULL && (command->magic != TEYRA_VK_MAGIC_CMD || command->recording)) {
        return fail(TEYRA_VK_INVALID_ARGUMENT, "command buffer is not submitted in a completed state");
    }
    VkSubmitInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    VkSemaphore wait_handle = VK_NULL_HANDLE;
    VkPipelineStageFlags stages = (VkPipelineStageFlags)wait_stage;
    if (wait_semaphore != NULL) {
        if (wait_semaphore->magic != TEYRA_VK_MAGIC_SEMAPHORE) return fail(TEYRA_VK_INVALID_ARGUMENT, "wait semaphore is not valid");
        wait_handle = wait_semaphore->handle;
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &wait_handle;
        info.pWaitDstStageMask = &stages;
    }
    VkSemaphore signal_handle = VK_NULL_HANDLE;
    if (signal_semaphore != NULL) {
        if (signal_semaphore->magic != TEYRA_VK_MAGIC_SEMAPHORE) return fail(TEYRA_VK_INVALID_ARGUMENT, "signal semaphore is not valid");
        signal_handle = signal_semaphore->handle;
        info.signalSemaphoreCount = 1;
        info.pSignalSemaphores = &signal_handle;
    }
    if (command != NULL) {
        info.commandBufferCount = 1;
        info.pCommandBuffers = &command->handle;
    }
    VkFence fence_handle = VK_NULL_HANDLE;
    if (fence != NULL) {
        if (fence->magic != TEYRA_VK_MAGIC_FENCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "fence is not valid");
        fence_handle = fence->handle;
    }
    const VkResult result = vkQueueSubmit(device->queue, 1, &info, fence_handle);
    if (result == VK_ERROR_DEVICE_LOST) return fail(TEYRA_VK_DEVICE_LOST, "vkQueueSubmit reported device loss");
    return ok_or_fail(result, "vkQueueSubmit");
}

int32_t teyra_vk_queue_wait_idle(teyra_vk_device *device) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    return ok_or_fail(vkQueueWaitIdle(device->queue), "vkQueueWaitIdle");
}

int32_t teyra_vk_query_pool_create(teyra_vk_device *device, uint32_t type, uint32_t count,
                                   teyra_vk_query_pool **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "query_pool_create needs an output handle");
    *out = NULL;
    if (count == 0 || count > 4096) return fail(TEYRA_VK_LIMIT_EXCEEDED, "query count must be 1..4096");
    VkQueryType query_type = type == TEYRA_VK_QUERY_TIMESTAMP ? VK_QUERY_TYPE_TIMESTAMP : VK_QUERY_TYPE_OCCLUSION;
    if (type == TEYRA_VK_QUERY_TIMESTAMP && (device->features & TEYRA_VK_FEATURE_TIMESTAMP_QUERIES) == 0) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "device has no timestamp query support");
    }
    VkQueryPoolCreateInfo info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
    info.queryType = query_type;
    info.queryCount = count;
    teyra_vk_query_pool *pool = (teyra_vk_query_pool *)calloc(1, sizeof(teyra_vk_query_pool));
    if (pool == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "query pool allocation failed");
    const VkResult result = vkCreateQueryPool(device->handle, &info, NULL, &pool->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateQueryPool");
        free(pool);
        return status;
    }
    pool->magic = TEYRA_VK_MAGIC_QUERY;
    pool->device = device;
    pool->type = query_type;
    pool->count = count;
    *out = pool;
    return TEYRA_VK_OK;
}

void teyra_vk_query_pool_destroy(teyra_vk_query_pool *pool) {
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_QUERY) return;
    vkDestroyQueryPool(pool->device->handle, pool->handle, NULL);
    pool->magic = 0;
    free(pool);
}

int32_t teyra_vk_query_pool_results(teyra_vk_query_pool *pool, uint32_t first, uint32_t count,
                                    uint64_t *destination) {
    clear_error();
    if (pool == NULL || pool->magic != TEYRA_VK_MAGIC_QUERY) return fail(TEYRA_VK_INVALID_ARGUMENT, "query pool is not valid");
    if (destination == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "query result destination is null");
    if (count == 0 || first + count > pool->count) return fail(TEYRA_VK_INVALID_ARGUMENT, "query result range is invalid");
    const VkResult result = vkGetQueryPoolResults(pool->device->handle, pool->handle, first, count,
        (size_t)count * sizeof(uint64_t), destination, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result == VK_NOT_READY) return fail(TEYRA_VK_TIMEOUT, "query results are not ready");
    return ok_or_fail(result, "vkGetQueryPoolResults");
}

// ---------------------------------------------------------------------------
// Surface and swapchain
// ---------------------------------------------------------------------------

struct teyra_vk_surface {
    uint32_t magic;
    teyra_vk_instance *instance;
    VkSurfaceKHR handle;
};

int32_t teyra_vk_surface_create_metal(teyra_vk_instance *instance, void *metal_layer,
                                      teyra_vk_surface **out) {
    clear_error();
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "instance is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "surface_create needs an output handle");
    *out = NULL;
    if (metal_layer == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "Metal layer is null");
#if defined(__APPLE__)
    if (instance->create_metal_surface == NULL || instance->destroy_surface == NULL) {
        return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "VK_EXT_metal_surface is not available");
    }
    VkMetalSurfaceCreateInfoEXT info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT;
    info.pLayer = (const CAMetalLayer *)metal_layer;
    teyra_vk_surface *surface = (teyra_vk_surface *)calloc(1, sizeof(teyra_vk_surface));
    if (surface == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "surface allocation failed");
    const VkResult result = instance->create_metal_surface(instance->handle, &info, NULL, &surface->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateMetalSurfaceEXT");
        free(surface);
        return status;
    }
    surface->magic = TEYRA_VK_MAGIC_SURFACE;
    surface->instance = instance;
    *out = surface;
    return TEYRA_VK_OK;
#else
    return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "Metal surfaces are only available on Apple platforms");
#endif
}

void teyra_vk_surface_destroy(teyra_vk_surface *surface) {
    if (surface == NULL || surface->magic != TEYRA_VK_MAGIC_SURFACE) return;
    if (surface->instance->destroy_surface != NULL) {
        surface->instance->destroy_surface(surface->instance->handle, surface->handle, NULL);
    }
    surface->magic = 0;
    free(surface);
}

int32_t teyra_vk_surface_supported(teyra_vk_instance *instance, uint32_t device_index,
                                   teyra_vk_surface *surface, uint32_t *out) {
    clear_error();
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "surface_supported needs an output");
    *out = 0;
    if (instance == NULL || instance->magic != TEYRA_VK_MAGIC_INSTANCE) return fail(TEYRA_VK_INVALID_ARGUMENT, "instance is not valid");
    if (surface == NULL || surface->magic != TEYRA_VK_MAGIC_SURFACE) return fail(TEYRA_VK_INVALID_ARGUMENT, "surface is not valid");
    device_caps caps;
    const int32_t status = query_device(instance, device_index, &caps);
    if (status != TEYRA_VK_OK) return status;
    VkBool32 supported = VK_FALSE;
    const VkResult result = vkGetPhysicalDeviceSurfaceSupportKHR(instance->physical[device_index],
        caps.queue_family, surface->handle, &supported);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkGetPhysicalDeviceSurfaceSupportKHR");
    *out = supported != VK_FALSE ? 1u : 0u;
    return TEYRA_VK_OK;
}

struct teyra_vk_swapchain {
    uint32_t magic;
    teyra_vk_device *device;
    teyra_vk_surface *surface;
    VkSwapchainKHR handle;
    VkFormat format;
    VkColorSpaceKHR color_space;
    VkPresentModeKHR present_mode;
    VkExtent2D extent;
    uint32_t image_count;
    VkImage images[8];
    teyra_vk_texture *textures[8];
};

int32_t teyra_vk_swapchain_create(teyra_vk_device *device, teyra_vk_surface *surface,
                                  uint32_t width, uint32_t height, uint32_t format,
                                  uint32_t color_space, uint32_t present_mode,
                                  uint32_t image_count, teyra_vk_swapchain **out) {
    clear_error();
    if (device == NULL || device->magic != TEYRA_VK_MAGIC_DEVICE) return fail(TEYRA_VK_INVALID_ARGUMENT, "device is not valid");
    if (surface == NULL || surface->magic != TEYRA_VK_MAGIC_SURFACE) return fail(TEYRA_VK_INVALID_ARGUMENT, "surface is not valid");
    if (out == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "swapchain_create needs an output handle");
    *out = NULL;
    VkSurfaceCapabilitiesKHR capabilities;
    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device->physical, surface->handle, &capabilities);
    if (result != VK_SUCCESS) return status_from_vk(result, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    uint32_t format_count = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(device->physical, surface->handle, &format_count, NULL) != VK_SUCCESS || format_count == 0) {
        return fail(TEYRA_VK_SURFACE_LOST, "surface has no formats");
    }
    VkSurfaceFormatKHR *formats = (VkSurfaceFormatKHR *)calloc(format_count, sizeof(VkSurfaceFormatKHR));
    if (formats == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "surface format allocation failed");
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(device->physical, surface->handle, &format_count, formats) != VK_SUCCESS) {
        free(formats);
        return fail(TEYRA_VK_SURFACE_LOST, "surface format query failed");
    }
    int format_match = 0;
    uint32_t index = 0;
    while (index < format_count) {
        if (formats[index].format == (VkFormat)format && formats[index].colorSpace == (VkColorSpaceKHR)color_space) { format_match = 1; break; }
        index += 1;
    }
    free(formats);
    if (!format_match) return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "surface does not support format %u with color space %u", format, color_space);
    uint32_t present_count = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(device->physical, surface->handle, &present_count, NULL) != VK_SUCCESS || present_count == 0) {
        return fail(TEYRA_VK_SURFACE_LOST, "surface has no present modes");
    }
    VkPresentModeKHR *modes = (VkPresentModeKHR *)calloc(present_count, sizeof(VkPresentModeKHR));
    if (modes == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "surface present-mode allocation failed");
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(device->physical, surface->handle, &present_count, modes) != VK_SUCCESS) {
        free(modes);
        return fail(TEYRA_VK_SURFACE_LOST, "surface present-mode query failed");
    }
    int present_match = 0;
    index = 0;
    while (index < present_count) { if (modes[index] == (VkPresentModeKHR)present_mode) { present_match = 1; break; } index += 1; }
    free(modes);
    if (!present_match) return fail(TEYRA_VK_UNSUPPORTED_FEATURE, "surface does not support present mode %u", present_mode);
    VkExtent2D extent;
    extent.width = width;
    extent.height = height;
    if (extent.width == 0 || extent.height == 0) {
        if (capabilities.currentExtent.width == 0xffffffffu) return fail(TEYRA_VK_INVALID_ARGUMENT, "swapchain extent must be explicit");
        extent = capabilities.currentExtent;
    }
    if (extent.width < capabilities.minImageExtent.width || extent.width > capabilities.maxImageExtent.width ||
        extent.height < capabilities.minImageExtent.height || extent.height > capabilities.maxImageExtent.height) {
        return fail(TEYRA_VK_LIMIT_EXCEEDED, "swapchain extent is outside surface capabilities");
    }
    if (image_count == 0) image_count = capabilities.minImageCount + 1;
    if (image_count > capabilities.maxImageCount && capabilities.maxImageCount != 0) image_count = capabilities.maxImageCount;
    if (image_count < capabilities.minImageCount) image_count = capabilities.minImageCount;
    if (image_count > 8) return fail(TEYRA_VK_LIMIT_EXCEEDED, "swapchain image count exceeds 8");
    VkSwapchainCreateInfoKHR info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.surface = surface->handle;
    info.minImageCount = image_count;
    info.imageFormat = (VkFormat)format;
    info.imageColorSpace = (VkColorSpaceKHR)color_space;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = capabilities.currentTransform;
    info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    info.presentMode = (VkPresentModeKHR)present_mode;
    info.clipped = VK_TRUE;
    info.oldSwapchain = VK_NULL_HANDLE;
    teyra_vk_swapchain *swapchain = (teyra_vk_swapchain *)calloc(1, sizeof(teyra_vk_swapchain));
    if (swapchain == NULL) return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "swapchain allocation failed");
    result = vkCreateSwapchainKHR(device->handle, &info, NULL, &swapchain->handle);
    if (result != VK_SUCCESS) {
        const int32_t status = status_from_vk(result, "vkCreateSwapchainKHR");
        free(swapchain);
        return status;
    }
    uint32_t image_total = 0;
    if (vkGetSwapchainImagesKHR(device->handle, swapchain->handle, &image_total, NULL) != VK_SUCCESS || image_total > 8) {
        vkDestroySwapchainKHR(device->handle, swapchain->handle, NULL);
        free(swapchain);
        return fail(TEYRA_VK_LIMIT_EXCEEDED, "swapchain image count is unsupported");
    }
    if (vkGetSwapchainImagesKHR(device->handle, swapchain->handle, &image_total, swapchain->images) != VK_SUCCESS) {
        vkDestroySwapchainKHR(device->handle, swapchain->handle, NULL);
        free(swapchain);
        return fail(TEYRA_VK_INTERNAL, "swapchain image query failed");
    }
    swapchain->magic = TEYRA_VK_MAGIC_SWAPCHAIN;
    swapchain->device = device;
    swapchain->surface = surface;
    swapchain->format = (VkFormat)format;
    swapchain->color_space = (VkColorSpaceKHR)color_space;
    swapchain->present_mode = (VkPresentModeKHR)present_mode;
    swapchain->extent = extent;
    swapchain->image_count = image_total;
    index = 0;
    while (index < image_total) {
        teyra_vk_texture *texture = (teyra_vk_texture *)calloc(1, sizeof(teyra_vk_texture));
        if (texture == NULL) { teyra_vk_swapchain_destroy(swapchain); return fail(TEYRA_VK_OUT_OF_HOST_MEMORY, "swapchain texture allocation failed"); }
        VkImageViewCreateInfo view_info;
        memset(&view_info, 0, sizeof(view_info));
        view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        view_info.image = swapchain->images[index];
        view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view_info.format = (VkFormat)format;
        view_info.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        view_info.subresourceRange.baseMipLevel = 0;
        view_info.subresourceRange.levelCount = 1;
        view_info.subresourceRange.baseArrayLayer = 0;
        view_info.subresourceRange.layerCount = 1;
        result = vkCreateImageView(device->handle, &view_info, NULL, &texture->view);
        if (result != VK_SUCCESS) { free(texture); teyra_vk_swapchain_destroy(swapchain); return status_from_vk(result, "vkCreateImageView"); }
        texture->magic = TEYRA_VK_MAGIC_TEXTURE;
        texture->device = device;
        texture->owner = texture;
        texture->image = swapchain->images[index];
        texture->memory = VK_NULL_HANDLE;
        texture->format = (VkFormat)format;
        texture->width = extent.width;
        texture->height = extent.height;
        texture->depth = 1;
        texture->mip_levels = 1;
        texture->array_layers = 1;
        texture->sample_count = 1;
        texture->usage = info.imageUsage;
        texture->layout = VK_IMAGE_LAYOUT_UNDEFINED;
        texture->aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        texture->external = 1;
        texture->owns_view = 1;
        swapchain->textures[index] = texture;
        index += 1;
    }
    *out = swapchain;
    return TEYRA_VK_OK;
}

void teyra_vk_swapchain_destroy(teyra_vk_swapchain *swapchain) {
    if (swapchain == NULL || swapchain->magic != TEYRA_VK_MAGIC_SWAPCHAIN) return;
    uint32_t index = 0;
    while (index < swapchain->image_count) {
        if (swapchain->textures[index] != NULL) teyra_vk_texture_destroy(swapchain->textures[index]);
        index += 1;
    }
    if (swapchain->handle != VK_NULL_HANDLE) vkDestroySwapchainKHR(swapchain->device->handle, swapchain->handle, NULL);
    swapchain->magic = 0;
    free(swapchain);
}

int32_t teyra_vk_swapchain_info(teyra_vk_swapchain *swapchain, uint32_t *out, uint32_t count) {
    clear_error();
    if (swapchain == NULL || swapchain->magic != TEYRA_VK_MAGIC_SWAPCHAIN) return fail(TEYRA_VK_INVALID_ARGUMENT, "swapchain is not valid");
    if (out == NULL || count < 8) return fail(TEYRA_VK_INVALID_ARGUMENT, "swapchain_info needs eight output words");
    out[0] = (uint32_t)swapchain->format;
    out[1] = (uint32_t)swapchain->color_space;
    out[2] = (uint32_t)swapchain->present_mode;
    out[3] = swapchain->extent.width;
    out[4] = swapchain->extent.height;
    out[5] = swapchain->image_count;
    out[6] = 0;
    out[7] = 0;
    return TEYRA_VK_OK;
}

int32_t teyra_vk_swapchain_acquire(teyra_vk_swapchain *swapchain,
                                   teyra_vk_semaphore *semaphore, uint64_t timeout_ns,
                                   uint32_t *image_index, int32_t *out_of_date) {
    clear_error();
    if (swapchain == NULL || swapchain->magic != TEYRA_VK_MAGIC_SWAPCHAIN) return fail(TEYRA_VK_INVALID_ARGUMENT, "swapchain is not valid");
    if (image_index == NULL) return fail(TEYRA_VK_INVALID_ARGUMENT, "acquire needs an image index");
    VkSemaphore handle = VK_NULL_HANDLE;
    if (semaphore != NULL) {
        if (semaphore->magic != TEYRA_VK_MAGIC_SEMAPHORE) return fail(TEYRA_VK_INVALID_ARGUMENT, "acquire semaphore is not valid");
        handle = semaphore->handle;
    }
    const VkResult result = vkAcquireNextImageKHR(swapchain->device->handle, swapchain->handle, timeout_ns, handle, VK_NULL_HANDLE, image_index);
    if (out_of_date != NULL) *out_of_date = result == VK_SUBOPTIMAL_KHR ? 1 : 0;
    if (result == VK_TIMEOUT || result == VK_NOT_READY) return fail(TEYRA_VK_TIMEOUT, "swapchain acquire timed out");
    return ok_or_fail(result, "vkAcquireNextImageKHR");
}

int32_t teyra_vk_swapchain_present(teyra_vk_swapchain *swapchain,
                                   teyra_vk_semaphore *wait_semaphore, uint32_t image_index,
                                   int32_t *out_of_date) {
    clear_error();
    if (swapchain == NULL || swapchain->magic != TEYRA_VK_MAGIC_SWAPCHAIN) return fail(TEYRA_VK_INVALID_ARGUMENT, "swapchain is not valid");
    VkSemaphore handle = VK_NULL_HANDLE;
    VkPresentInfoKHR info;
    memset(&info, 0, sizeof(info));
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    if (wait_semaphore != NULL) {
        if (wait_semaphore->magic != TEYRA_VK_MAGIC_SEMAPHORE) return fail(TEYRA_VK_INVALID_ARGUMENT, "present semaphore is not valid");
        handle = wait_semaphore->handle;
        info.waitSemaphoreCount = 1;
        info.pWaitSemaphores = &handle;
    }
    VkSwapchainKHR swapchain_handle = swapchain->handle;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain_handle;
    info.pImageIndices = &image_index;
    const VkResult result = vkQueuePresentKHR(swapchain->device->queue, &info);
    if (out_of_date != NULL) *out_of_date = result == VK_SUBOPTIMAL_KHR ? 1 : 0;
    return ok_or_fail(result, "vkQueuePresentKHR");
}

teyra_vk_texture *teyra_vk_swapchain_texture(teyra_vk_swapchain *swapchain, uint32_t image_index) {
    if (swapchain == NULL || swapchain->magic != TEYRA_VK_MAGIC_SWAPCHAIN || image_index >= swapchain->image_count) return NULL;
    return swapchain->textures[image_index];
}
