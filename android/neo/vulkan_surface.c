// SPDX-License-Identifier: GPL-3.0-only
#include <vulkan/vulkan.h>
#include <string.h>
#include <dlfcn.h>

// RenderPearl draws landscape pixels without pre-rotating its projection.
// Use Android compositor rotation when supported by the surface.
static VkResult VKAPI_CALL surface_caps(VkPhysicalDevice gpu, VkSurfaceKHR surface,
                                        VkSurfaceCapabilitiesKHR *caps) {
    VkResult result = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, caps);
    if (result == VK_SUCCESS && (caps->supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)) {
        caps->currentTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    }
    return result;
}

PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char *name) {
    PFN_vkGetInstanceProcAddr resolve = dlsym(RTLD_NEXT, "vkGetInstanceProcAddr");
    if (!resolve) return NULL;
    PFN_vkVoidFunction fn = resolve(instance, name);
    if (fn && !strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"))
        return (PFN_vkVoidFunction)surface_caps;
    return fn;
}
