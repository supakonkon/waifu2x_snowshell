// 試験用のVulkanレイヤー（Linux側で読む）。ソフトウェアVulkanをGPUに見せかけ、故障も起こす。
// FAKEGPU_NAMES   "名前=種類;名前=種類"  デバイスの並び順に付ける。種類は 1=内蔵 2=単体 4=CPU
// FAKEGPU_CONTROL 制御ファイル。1行の "allow N"（以後N回の投入の後、デバイス喪失）、
//                 "maxalloc N"（Nバイトを超える確保を失敗させる）、"gone"（Vulkanを開始できない）、
//                 "swap"（Real-CUGANのエンジンだけGPUの並びを逆にする）、"twins"（全部を最後のGPUと同じ名前にする）、
//                 "slow"（エンジンのGPU探索を30秒止める）、"ok"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>
#define EXPORT __attribute__((visibility("default")))

static PFN_vkGetInstanceProcAddr nextInstance;
static PFN_vkGetDeviceProcAddr nextDevice;
static VkInstance instance;
static VkDevice device;
static VkPhysicalDevice devices[8];
static uint32_t deviceCount;
static unsigned long submits;

static int control(const char* word, unsigned long* value) {
    const char* path = getenv("FAKEGPU_CONTROL");
    FILE* f = path ? fopen(path, "r") : NULL;
    char line[64] = "";
    if (f) { if (!fgets(line, sizeof line, f)) line[0] = 0; fclose(f); }
    const size_t n = strlen(word);
    if (strncmp(line, word, n)) return 0;
    if (value) *value = strtoul(line + n, NULL, 10);
    return 1;
}

static int in_realcugan(void) {
    char command[1024] = "";
    FILE* f = fopen("/proc/self/cmdline", "r");
    if (f) { const size_t n = fread(command, 1, sizeof command - 1, f); command[n] = 0; fclose(f); }
    return strstr(command, "realcugan-ncnn-vulkan.exe") != NULL;
}

static void rename_device(VkPhysicalDevice d, VkPhysicalDeviceProperties* p) {
    const char* s = getenv("FAKEGPU_NAMES");
    const int swap = control("swap", NULL) && in_realcugan(), twins = control("twins", NULL);
    for (uint32_t i = 0; s && i < deviceCount; ++i) {
        const char *equal = strchr(s, '='), *next = strchr(s, ';');
        if (!equal) return;
        if (twins ? i + 1 == deviceCount : devices[swap ? deviceCount - 1 - i : i] == d) {
            snprintf(p->deviceName, sizeof p->deviceName, "%.*s", (int)(equal - s), s);
            p->deviceType = (VkPhysicalDeviceType)atoi(equal + 1);
            return;
        }
        s = next ? next + 1 : NULL;
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL EnumeratePhysicalDevices(VkInstance i, uint32_t* count, VkPhysicalDevice* out) {
    const VkResult r = ((PFN_vkEnumeratePhysicalDevices)nextInstance(i, "vkEnumeratePhysicalDevices"))(i, count, out);
    if (out) { deviceCount = *count > 8 ? 8 : *count; memcpy(devices, out, deviceCount * sizeof *out); }
    return r;
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties(VkPhysicalDevice d, VkPhysicalDeviceProperties* p) {
    ((PFN_vkGetPhysicalDeviceProperties)nextInstance(instance, "vkGetPhysicalDeviceProperties"))(d, p);
    rename_device(d, p);
}
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceProperties2(VkPhysicalDevice d, VkPhysicalDeviceProperties2* p) {
    ((PFN_vkGetPhysicalDeviceProperties2)nextInstance(instance, "vkGetPhysicalDeviceProperties2"))(d, p);
    rename_device(d, &p->properties);
}
// ncnnは探索のときに呼び、本体は呼ばない
static VKAPI_ATTR void VKAPI_CALL GetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice d, uint32_t* count, VkQueueFamilyProperties* p) {
    if (control("slow", NULL)) sleep(30);
    ((PFN_vkGetPhysicalDeviceQueueFamilyProperties)nextInstance(instance, "vkGetPhysicalDeviceQueueFamilyProperties"))(d, count, p);
}
static VKAPI_ATTR VkResult VKAPI_CALL QueueSubmit(VkQueue q, uint32_t n, const VkSubmitInfo* s, VkFence f) {
    unsigned long allowed;
    if (control("allow", &allowed) && ++submits > allowed) return VK_ERROR_DEVICE_LOST;
    return ((PFN_vkQueueSubmit)nextDevice(device, "vkQueueSubmit"))(q, n, s, f);
}
static VKAPI_ATTR VkResult VKAPI_CALL AllocateMemory(VkDevice d, const VkMemoryAllocateInfo* a, const VkAllocationCallbacks* c, VkDeviceMemory* m) {
    unsigned long limit;
    if (control("maxalloc", &limit) && a->allocationSize > limit) return VK_ERROR_OUT_OF_DEVICE_MEMORY;
    return ((PFN_vkAllocateMemory)nextDevice(d, "vkAllocateMemory"))(d, a, c, m);
}

static VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* c, VkInstance* out) {
    VkLayerInstanceCreateInfo* link = (VkLayerInstanceCreateInfo*)info->pNext;
    while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) link = (VkLayerInstanceCreateInfo*)link->pNext;
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    if (control("gone", NULL)) return VK_ERROR_INCOMPATIBLE_DRIVER;
    nextInstance = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult r = ((PFN_vkCreateInstance)nextInstance(NULL, "vkCreateInstance"))(info, c, out);
    if (r == VK_SUCCESS) instance = *out;
    return r;
}
static VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice p, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* c, VkDevice* out) {
    VkLayerDeviceCreateInfo* link = (VkLayerDeviceCreateInfo*)info->pNext;
    while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) link = (VkLayerDeviceCreateInfo*)link->pNext;
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    PFN_vkGetInstanceProcAddr gip = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    nextDevice = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult r = ((PFN_vkCreateDevice)gip(instance, "vkCreateDevice"))(p, info, c, out);
    if (r == VK_SUCCESS) device = *out;
    return r;
}

EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL fakegpu_GetDeviceProcAddr(VkDevice d, const char* name);
EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL fakegpu_GetInstanceProcAddr(VkInstance i, const char* name) {
#define HOOK(f) if (!strcmp(name, "vk" #f)) return (PFN_vkVoidFunction)f
    HOOK(CreateInstance); HOOK(CreateDevice); HOOK(EnumeratePhysicalDevices); HOOK(GetPhysicalDeviceProperties); HOOK(GetPhysicalDeviceProperties2); HOOK(GetPhysicalDeviceQueueFamilyProperties);
    if (!strcmp(name, "vkGetPhysicalDeviceProperties2KHR")) return (PFN_vkVoidFunction)GetPhysicalDeviceProperties2;
    HOOK(QueueSubmit); HOOK(AllocateMemory);
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (PFN_vkVoidFunction)fakegpu_GetInstanceProcAddr;
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)fakegpu_GetDeviceProcAddr;
    return nextInstance ? nextInstance(i, name) : NULL;
}
EXPORT VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL fakegpu_GetDeviceProcAddr(VkDevice d, const char* name) {
    HOOK(QueueSubmit); HOOK(AllocateMemory);
    if (!strcmp(name, "vkGetDeviceProcAddr")) return (PFN_vkVoidFunction)fakegpu_GetDeviceProcAddr;
    return nextDevice(d, name);
}
