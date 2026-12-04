#include "../diagnostics_policy.h"
#pragma once
/* Loader and queue-lock adapters only. Preserve Vulkan submission semantics. */
#ifdef _WIN32
#include <windows.h>
typedef CRITICAL_SECTION pthread_mutex_t;
static int pthread_mutex_init(pthread_mutex_t* mutex,void* unused) {(void)unused;InitializeCriticalSection(mutex);return 0;}
static int pthread_mutex_lock(pthread_mutex_t* mutex) {EnterCriticalSection(mutex);return 0;}
static int pthread_mutex_unlock(pthread_mutex_t* mutex) {LeaveCriticalSection(mutex);return 0;}
static int pthread_mutex_destroy(pthread_mutex_t* mutex) {DeleteCriticalSection(mutex);return 0;}
#define RTLD_NOW 0
#define RTLD_LOCAL 0
static void* dlopen(const char* name,int flags) {(void)name;(void)flags;return (void*)LoadLibraryExW(L"vulkan-1.dll",NULL,LOAD_LIBRARY_SEARCH_SYSTEM32);}
static void* dlsym(void* module,const char* name) {return (void*)GetProcAddress((HMODULE)module,name);}
static int dlclose(void* module) {return FreeLibrary((HMODULE)module)?0:-1;}
static const char* dlerror(void) {return "Windows Vulkan loader unavailable; install the GPU driver";}
#elif defined(__APPLE__)
#include <dlfcn.h>
#include <limits.h>
#include <mach-o/dyld.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* macOS Vulkan runs through the Khronos loader and MoltenVK (a portability
 * subset over Metal). Neither is guaranteed to be on a default dyld path:
 * Homebrew lives under /opt/homebrew, and a packaged player carries its own
 * copies. Resolution order, first success wins:
 *   1. TB_VULKAN_LIBRARY, an explicit path. When set it is the only candidate,
 *      so a typo is reported instead of silently using another loader.
 *   2. Beside the executable (bundle-relative): ../Frameworks, ../lib, lib, .
 *   3. Development installs: $VULKAN_SDK/lib, /opt/homebrew/lib, /usr/local/lib.
 *   4. dyld's own search (the bare name).
 * For each directory the Khronos loader is preferred over MoltenVK itself.
 * The chosen path is also handed to SDL, which must load the same image or
 * its surface would belong to a different loader instance. */
static char tb_vk_loader_path[PATH_MAX];
static char tb_vk_loader_error[3072];

static void tb_vk_note(const char* fmt, const char* a, const char* b)
{
    size_t used = strlen(tb_vk_loader_error);
    if (used + 8 >= sizeof tb_vk_loader_error) return;
    snprintf(tb_vk_loader_error + used, sizeof tb_vk_loader_error - used, fmt, a, b);
}

static int tb_vk_executable_dir(char* out, size_t cap)
{
    char raw[PATH_MAX], real[PATH_MAX];
    uint32_t n = (uint32_t)sizeof raw;
    if (_NSGetExecutablePath(raw, &n) != 0 || !realpath(raw, real)) return 0;
    char* slash = strrchr(real, '/');
    if (!slash) return 0;
    *slash = 0;
    snprintf(out, cap, "%s", real);
    return 1;
}

static void* tb_vk_try(const char* path, int flags)
{
    void* handle = dlopen(path, flags);
    if (handle) { snprintf(tb_vk_loader_path, sizeof tb_vk_loader_path, "%s", path); return handle; }
    const char* why = dlerror();
    tb_vk_note("\n  %s: %s", path, why ? why : "failed");
    return NULL;
}

/* Points the loader at a bundled MoltenVK driver description when one ships
 * beside the executable and the user has not chosen drivers themselves. */
static void tb_vk_bundled_driver(void)
{
    if (tb_runtime_getenv("VK_DRIVER_FILES") || tb_runtime_getenv("VK_ICD_FILENAMES")) return;
    char exe[PATH_MAX], json[PATH_MAX];
    if (!tb_vk_executable_dir(exe, sizeof exe)) return;
    static const char* const where[] = {
        "%s/../Resources/vulkan/icd.d/MoltenVK_icd.json", "%s/vulkan/icd.d/MoltenVK_icd.json",
        "%s/../vulkan/icd.d/MoltenVK_icd.json", "%s/../../Resources/vulkan/icd.d/MoltenVK_icd.json" };
    for (size_t i = 0; i < sizeof where / sizeof where[0]; i++) {
        snprintf(json, sizeof json, where[i], exe);
        char real[PATH_MAX];
        if (realpath(json, real)) { setenv("VK_DRIVER_FILES", real, 0); return; }
    }
}

static void* tb_vulkan_dlopen(const char* unused, int flags)
{
    (void)unused;
    tb_vk_loader_error[0] = 0;
    tb_vk_loader_path[0] = 0;
    static const char* const libs[] = { "libvulkan.1.dylib", "libvulkan.dylib", "libMoltenVK.dylib" };
    const char* explicit_path = tb_runtime_getenv("TB_VULKAN_LIBRARY");
    void* handle = NULL;
    if (explicit_path && *explicit_path) {
        tb_vk_bundled_driver();
        handle = tb_vk_try(explicit_path, flags);
    } else {
        char exe[PATH_MAX], dirs[12][PATH_MAX];
        size_t count = 0;
        if (tb_vk_executable_dir(exe, sizeof exe)) {
            snprintf(dirs[count++], PATH_MAX, "%s/Frameworks", exe);
            snprintf(dirs[count++], PATH_MAX, "%s/../Frameworks", exe);
            snprintf(dirs[count++], PATH_MAX, "%s/../../Frameworks", exe);   /* Contents/MacOS/player/ inside an .app */
            snprintf(dirs[count++], PATH_MAX, "%s/../lib", exe);
            snprintf(dirs[count++], PATH_MAX, "%s/lib", exe);
            snprintf(dirs[count++], PATH_MAX, "%s", exe);
        }
        const char* sdk = tb_runtime_getenv("VULKAN_SDK");
        if (sdk && *sdk) snprintf(dirs[count++], PATH_MAX, "%s/lib", sdk);
        snprintf(dirs[count++], PATH_MAX, "/opt/homebrew/lib");
        snprintf(dirs[count++], PATH_MAX, "/usr/local/lib");
        tb_vk_bundled_driver();
        for (size_t d = 0; d < count && !handle; d++)
            for (size_t l = 0; l < sizeof libs / sizeof libs[0] && !handle; l++) {
                char path[PATH_MAX];
                snprintf(path, sizeof path, "%s/%s", dirs[d], libs[l]);
                if (access(path, R_OK) == 0) handle = tb_vk_try(path, flags);
            }
        for (size_t l = 0; l < sizeof libs / sizeof libs[0] && !handle; l++) handle = tb_vk_try(libs[l], flags);
    }
    if (handle) {
        /* SDL loads its own loader to create the Metal surface: make it the same one. */
        setenv("SDL_VULKAN_LIBRARY", tb_vk_loader_path, 0);
        tb_vk_loader_error[0] = 0;
    }
    return handle;
}

static const char* tb_vulkan_dlerror(void)
{
    static char message[sizeof tb_vk_loader_error + 512];
    snprintf(message, sizeof message,
        "no usable Vulkan loader or MoltenVK on macOS. Install them (brew install vulkan-loader molten-vk), "
        "put libvulkan.1.dylib and libMoltenVK.dylib in the app's Frameworks folder, or set TB_VULKAN_LIBRARY "
        "to a loader. Tried:%s", tb_vk_loader_error[0] ? tb_vk_loader_error : " (nothing)");
    return message;
}

/* SDL creates the window's Vulkan surface through its own loader, so it must be
 * pointed at the resolved library before the window exists. */
static void tb_apple_vulkan_prepare_sdk(void)
{
    if (!tb_runtime_getenv("SDL_VULKAN_LIBRARY")) {
        void* probe = tb_vulkan_dlopen(NULL, RTLD_NOW | RTLD_LOCAL);
        if (probe) dlclose(probe);
    }
}
#define dlopen tb_vulkan_dlopen
#define dlerror tb_vulkan_dlerror

/* Instance flag and extensions MoltenVK needs the loader to enumerate it. */
#define TB_VK_ENUMERATE_PORTABILITY 0x00000001u
static uint32_t tb_vk_apple_instance(PFN_vkGetInstanceProcAddr gipa, VkInstanceCreateInfo* ci,
                                     const char** storage, uint32_t capacity)
{
    PFN_vkEnumerateInstanceExtensionProperties enumerate =
        (PFN_vkEnumerateInstanceExtensionProperties)gipa(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    uint32_t count = 0, n = 0;
    for (uint32_t i = 0; i < ci->enabledExtensionCount && count < capacity; i++)
        storage[count++] = ci->ppEnabledExtensionNames[i];
    VkExtensionProperties* props = NULL;
    if (enumerate && enumerate(NULL, &n, NULL) == VK_SUCCESS && n && (props = (VkExtensionProperties*)malloc(n * sizeof *props)))
        if (enumerate(NULL, &n, props) != VK_SUCCESS) n = 0;
    static const char* const wanted[] = { "VK_KHR_portability_enumeration", "VK_KHR_get_physical_device_properties2" };
    int portability = 0;
    for (size_t w = 0; w < sizeof wanted / sizeof wanted[0]; w++) {
        int have = 0, present = 0;
        for (uint32_t i = 0; props && i < n; i++) have |= strcmp(props[i].extensionName, wanted[w]) == 0;
        for (uint32_t i = 0; i < count; i++) present |= strcmp(storage[i], wanted[w]) == 0;
        if (!have) { fprintf(stderr, "[RSX vulkan] instance extension %s not advertised\n", wanted[w]); continue; }
        if (!present && count < capacity) storage[count++] = wanted[w];
        if (w == 0) portability = 1;
    }
    free(props);
    if (portability) ci->flags |= TB_VK_ENUMERATE_PORTABILITY;
    ci->enabledExtensionCount = count;
    ci->ppEnabledExtensionNames = count ? storage : NULL;
    return count;
}

/* VkPhysicalDevicePortabilitySubsetFeaturesKHR, declared here so no beta header macro is needed. */
typedef struct tb_vk_portability_features {
    VkStructureType sType; void* pNext;
    VkBool32 constantAlphaColorBlendFactors, events, imageViewFormatReinterpretation, imageViewFormatSwizzle,
        imageView2DOn3DImage, multisampleArrayImage, mutableComparisonSamplers, pointPolygons, samplerMipLodBias,
        separateStencilMaskRef, shaderSampleRateInterpolationFunctions, tessellationIsolines, tessellationPointMode,
        triangleFans, vertexAttributeAccessBeyondStride;
} tb_vk_portability_features;
#define TB_VK_PORTABILITY_FEATURES_TYPE ((VkStructureType)1000163000)

/* Records what the portability subset withholds; later steps act on these. */
static void tb_vk_apple_audit(PFN_vkGetInstanceProcAddr gipa, VkInstance instance, VkPhysicalDevice phys)
{
    PFN_vkGetPhysicalDeviceFeatures2 features2 = (PFN_vkGetPhysicalDeviceFeatures2)gipa(instance, "vkGetPhysicalDeviceFeatures2");
    if (!features2) features2 = (PFN_vkGetPhysicalDeviceFeatures2)gipa(instance, "vkGetPhysicalDeviceFeatures2KHR");
    if (!features2) { fprintf(stderr, "[RSX vulkan] portability audit unavailable: no vkGetPhysicalDeviceFeatures2\n"); return; }
    tb_vk_portability_features subset;
    memset(&subset, 0, sizeof subset);
    subset.sType = TB_VK_PORTABILITY_FEATURES_TYPE;
    VkPhysicalDeviceFeatures2 request;
    memset(&request, 0, sizeof request);
    request.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    request.pNext = &subset;
    features2(phys, &request);
    fprintf(stderr,
        "[RSX vulkan] portability subset: triangleFans=%u events=%u separateStencilMaskRef=%u pointPolygons=%u "
        "constantAlphaBlend=%u mutableComparisonSamplers=%u samplerMipLodBias=%u imageViewFormatSwizzle=%u "
        "imageViewFormatReinterpretation=%u vertexAttributeAccessBeyondStride=%u\n",
        subset.triangleFans, subset.events, subset.separateStencilMaskRef, subset.pointPolygons,
        subset.constantAlphaColorBlendFactors, subset.mutableComparisonSamplers, subset.samplerMipLodBias,
        subset.imageViewFormatSwizzle, subset.imageViewFormatReinterpretation, subset.vertexAttributeAccessBeyondStride);
}
#else
#include <dlfcn.h>
#include <pthread.h>
#endif
