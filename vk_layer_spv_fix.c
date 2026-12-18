#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int32_t VkResult;
typedef uint32_t VkFlags;
typedef void* VkInstance;
typedef void* VkPhysicalDevice;
typedef void* VkDevice;
typedef void* VkShaderModule;
typedef void (*PFN_vkVoidFunction)(void);

typedef struct VkInstanceCreateInfo {
    uint32_t sType;
    const void* pNext;
} VkInstanceCreateInfo;

typedef struct VkDeviceCreateInfo {
    uint32_t sType;
    const void* pNext;
} VkDeviceCreateInfo;

typedef struct VkShaderModuleCreateInfo {
    uint32_t sType;
    const void* pNext;
    VkFlags flags;
    size_t codeSize;
    const uint32_t* pCode;
} VkShaderModuleCreateInfo;

typedef PFN_vkVoidFunction (*PFN_vkGetInstanceProcAddr)(VkInstance, const char*);
typedef PFN_vkVoidFunction (*PFN_vkGetDeviceProcAddr)(VkDevice, const char*);
typedef VkResult (*PFN_vkCreateInstance)(const VkInstanceCreateInfo*, const void*, VkInstance*);
typedef VkResult (*PFN_vkCreateDevice)(VkPhysicalDevice, const VkDeviceCreateInfo*, const void*, VkDevice*);
typedef VkResult (*PFN_vkCreateShaderModule)(VkDevice, const VkShaderModuleCreateInfo*, const void*, VkShaderModule*);

#define VK_SUCCESS 0
#define VK_ERROR_INITIALIZATION_FAILED (-3)
#define VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO 47u
#define VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO   48u
#define VK_LAYER_LINK_INFO 0u

#define SPIRV_MAGIC 0x07230203u
#define SPV_OP_FUNCTION_END 56u
#define SPV_OP_LABEL        248u

typedef struct VkLayerInstanceLink {
    struct VkLayerInstanceLink* pNext;
    PFN_vkGetInstanceProcAddr pfnNextGetInstanceProcAddr;
    PFN_vkVoidFunction pfnNextGetPhysicalDeviceProcAddr;
} VkLayerInstanceLink;

typedef struct VkLayerInstanceCreateInfo {
    uint32_t sType;
    const void* pNext;
    uint32_t function;
    union {
        VkLayerInstanceLink* pLayerInfo;
        PFN_vkVoidFunction pfnSetInstanceLoaderData;
    } u;
} VkLayerInstanceCreateInfo;

typedef struct VkLayerDeviceLink {
    struct VkLayerDeviceLink* pNext;
    PFN_vkGetInstanceProcAddr pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr pfnNextGetDeviceProcAddr;
} VkLayerDeviceLink;

typedef struct VkLayerDeviceCreateInfo {
    uint32_t sType;
    const void* pNext;
    uint32_t function;
    union {
        VkLayerDeviceLink* pLayerInfo;
        PFN_vkVoidFunction pfnSetDeviceLoaderData;
    } u;
} VkLayerDeviceCreateInfo;

static PFN_vkGetInstanceProcAddr g_next_gipa = NULL;
static PFN_vkGetDeviceProcAddr g_next_gdpa = NULL;
static PFN_vkCreateShaderModule g_next_create_shader_module = NULL;

static void spvfix_log(const char* msg, int removed, size_t old_bytes, size_t new_bytes) {
    const char* path = getenv("VMWARE_SPV_FIX_LOG");
    if (!path || !path[0]) return;
    FILE* lf = fopen(path, "a");
    if (!lf) return;
    if (removed >= 0) {
        fprintf(lf, "%s: stripped %d dead terminator(s) (%zu -> %zu bytes)\n",
                msg, removed, old_bytes, new_bytes);
    } else {
        fprintf(lf, "%s\n", msg);
    }
    fclose(lf);
}

static int is_terminator(uint32_t op) {
    /* OpBranch=249, OpBranchConditional=250, OpSwitch=251,
       OpKill=252, OpReturn=253, OpReturnValue=254, OpUnreachable=255 */
    return op >= 249u && op <= 255u;
}

/* Strip unreachable duplicate terminator instructions outside a basic block.
   Returns newly allocated sanitized SPIR-V buffer if modified, else NULL. */
static uint32_t* sanitize_spirv(const uint32_t* words, size_t count, size_t* out_count, int* out_removed) {
    if (count < 5 || words[0] != SPIRV_MAGIC) return NULL;

    int in_block = 0;
    int removed = 0;
    size_t i = 5;
    while (i < count) {
        uint32_t op = words[i] & 0xFFFFu;
        uint32_t wc = words[i] >> 16;
        if (wc == 0 || i + wc > count) return NULL;
        if (op == SPV_OP_LABEL) {
            in_block = 1;
        } else if (op == SPV_OP_FUNCTION_END) {
            in_block = 0;
        } else if (is_terminator(op)) {
            if (in_block) in_block = 0;
            else removed++;
        }
        i += wc;
    }
    if (removed == 0) return NULL;

    uint32_t* out = (uint32_t*)malloc(count * sizeof(uint32_t));
    if (!out) return NULL;

    memcpy(out, words, 5 * sizeof(uint32_t));
    size_t o = 5;
    in_block = 0;
    i = 5;
    while (i < count) {
        uint32_t op = words[i] & 0xFFFFu;
        uint32_t wc = words[i] >> 16;
        if (op == SPV_OP_LABEL) {
            in_block = 1;
            memcpy(out + o, words + i, wc * sizeof(uint32_t));
            o += wc;
        } else if (op == SPV_OP_FUNCTION_END) {
            in_block = 0;
            memcpy(out + o, words + i, wc * sizeof(uint32_t));
            o += wc;
        } else if (is_terminator(op)) {
            if (in_block) {
                in_block = 0;
                memcpy(out + o, words + i, wc * sizeof(uint32_t));
                o += wc;
            }
        } else {
            memcpy(out + o, words + i, wc * sizeof(uint32_t));
            o += wc;
        }
        i += wc;
    }

    *out_count = o;
    *out_removed = removed;
    return out;
}

static VkResult layer_vkCreateShaderModule(
    VkDevice device,
    const VkShaderModuleCreateInfo* pCreateInfo,
    const void* pAllocator,
    VkShaderModule* pShaderModule)
{
    if (pCreateInfo && pCreateInfo->pCode && pCreateInfo->codeSize >= 20 && (pCreateInfo->codeSize % 4 == 0)) {
        size_t new_count = 0;
        int removed = 0;
        uint32_t* fixed = sanitize_spirv(pCreateInfo->pCode, pCreateInfo->codeSize / 4, &new_count, &removed);
        if (fixed) {
            spvfix_log("[vmware-spv-fix]", removed, pCreateInfo->codeSize, new_count * 4);
            VkShaderModuleCreateInfo patched = *pCreateInfo;
            patched.codeSize = new_count * 4;
            patched.pCode = fixed;
            VkResult r = g_next_create_shader_module(device, &patched, pAllocator, pShaderModule);
            free(fixed);
            return r;
        }
    }
    return g_next_create_shader_module(device, pCreateInfo, pAllocator, pShaderModule);
}

static VkLayerInstanceCreateInfo* get_instance_chain_info(const VkInstanceCreateInfo* pCreateInfo) {
    VkLayerInstanceCreateInfo* chain = (VkLayerInstanceCreateInfo*)pCreateInfo->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                      chain->function == VK_LAYER_LINK_INFO)) {
        chain = (VkLayerInstanceCreateInfo*)chain->pNext;
    }
    return chain;
}

static VkLayerDeviceCreateInfo* get_device_chain_info(const VkDeviceCreateInfo* pCreateInfo) {
    VkLayerDeviceCreateInfo* chain = (VkLayerDeviceCreateInfo*)pCreateInfo->pNext;
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO &&
                      chain->function == VK_LAYER_LINK_INFO)) {
        chain = (VkLayerDeviceCreateInfo*)chain->pNext;
    }
    return chain;
}

static VkResult layer_vkCreateInstance(
    const VkInstanceCreateInfo* pCreateInfo,
    const void* pAllocator,
    VkInstance* pInstance)
{
    VkLayerInstanceCreateInfo* chain = get_instance_chain_info(pCreateInfo);
    if (!chain || !chain->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr next_gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    g_next_gipa = next_gipa;
    PFN_vkCreateInstance next_create = (PFN_vkCreateInstance)next_gipa(NULL, "vkCreateInstance");
    if (!next_create) return VK_ERROR_INITIALIZATION_FAILED;

    spvfix_log("[vmware-spv-fix] layer active in vkCreateInstance", -1, 0, 0);
    return next_create(pCreateInfo, pAllocator, pInstance);
}

static VkResult layer_vkCreateDevice(
    VkPhysicalDevice physicalDevice,
    const VkDeviceCreateInfo* pCreateInfo,
    const void* pAllocator,
    VkDevice* pDevice)
{
    VkLayerDeviceCreateInfo* chain = get_device_chain_info(pCreateInfo);
    if (!chain || !chain->u.pLayerInfo) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr next_gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    PFN_vkGetDeviceProcAddr next_gdpa = chain->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    g_next_gdpa = next_gdpa;
    PFN_vkCreateDevice next_create = (PFN_vkCreateDevice)next_gipa(NULL, "vkCreateDevice");
    if (!next_create) return VK_ERROR_INITIALIZATION_FAILED;

    VkResult r = next_create(physicalDevice, pCreateInfo, pAllocator, pDevice);
    if (r == VK_SUCCESS && pDevice && *pDevice) {
        g_next_create_shader_module = (PFN_vkCreateShaderModule)next_gdpa(*pDevice, "vkCreateShaderModule");
    }
    return r;
}

__attribute__((visibility("default")))
PFN_vkVoidFunction spvfix_GetDeviceProcAddr(VkDevice device, const char* pName) {
    if (!pName) return NULL;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)spvfix_GetDeviceProcAddr;
    if (strcmp(pName, "vkCreateShaderModule") == 0) return (PFN_vkVoidFunction)layer_vkCreateShaderModule;
    if (g_next_gdpa) return g_next_gdpa(device, pName);
    return NULL;
}

__attribute__((visibility("default")))
PFN_vkVoidFunction spvfix_GetInstanceProcAddr(VkInstance instance, const char* pName) {
    if (!pName) return NULL;
    if (strcmp(pName, "vkGetInstanceProcAddr") == 0) return (PFN_vkVoidFunction)spvfix_GetInstanceProcAddr;
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) return (PFN_vkVoidFunction)spvfix_GetDeviceProcAddr;
    if (strcmp(pName, "vkCreateInstance") == 0) return (PFN_vkVoidFunction)layer_vkCreateInstance;
    if (strcmp(pName, "vkCreateDevice") == 0) return (PFN_vkVoidFunction)layer_vkCreateDevice;
    if (strcmp(pName, "vkCreateShaderModule") == 0) return (PFN_vkVoidFunction)layer_vkCreateShaderModule;
    if (g_next_gipa) return g_next_gipa(instance, pName);
    return NULL;
}

__attribute__((visibility("default")))
PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char* pName) {
    return spvfix_GetDeviceProcAddr(device, pName);
}

__attribute__((visibility("default")))
PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance, const char* pName) {
    return spvfix_GetInstanceProcAddr(instance, pName);
}
