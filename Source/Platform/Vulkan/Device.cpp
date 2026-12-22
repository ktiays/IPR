//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/Device.h"
#include "Diagnostics/Diagnostics.h"
#include "Vulkan/Enumeration.h"
#include <algorithm>
#include <array>
#include <cstring>

#if defined(__ANDROID__)
#include <vulkan/vulkan_android.h>
#endif

namespace ipr::vulkan {

namespace {

constexpr const char *kCategory = "VulkanDevice";

constexpr std::array<VkFormat, 10> kQueriedFormats = {
    VK_FORMAT_R8_UNORM,
    VK_FORMAT_R16_UNORM,
    VK_FORMAT_R16G16_SFLOAT,
    VK_FORMAT_R32_SFLOAT,
    VK_FORMAT_B8G8R8A8_UNORM,
    VK_FORMAT_R8G8B8A8_UNORM,
    VK_FORMAT_A2B10G10R10_UNORM_PACK32,
    VK_FORMAT_R16G16B16A16_UNORM,
    VK_FORMAT_R16G16B16A16_SFLOAT,
    VK_FORMAT_R32G32B32A32_SFLOAT,
};

bool hasExtension(const std::vector<VkExtensionProperties> &extensions, const char *name) {
    return std::any_of(extensions.begin(), extensions.end(), [&](const VkExtensionProperties &property) {
        return std::strcmp(property.extensionName, name) == 0;
    });
}

} // namespace

VkFormatFeatureFlags DeviceCapabilities::optimalFeatures(VkFormat format) const {
    const auto found = optimalFormatFeatures.find(static_cast<uint32_t>(format));
    return found != optimalFormatFeatures.end() ? found->second : 0;
}

bool DeviceCapabilities::supportsFormat(VkFormat format, VkImageUsageFlags usage, bool blendedAttachment) const {
    if (format == VK_FORMAT_UNDEFINED || usage == 0) {
        return false;
    }
    const VkFormatFeatureFlags features = optimalFeatures(format);
    if ((usage & VK_IMAGE_USAGE_SAMPLED_BIT) && !(features & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        return false;
    }
    if ((usage & VK_IMAGE_USAGE_STORAGE_BIT) && !(features & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
        return false;
    }
    if ((usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && !(features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) {
        return false;
    }
    if (blendedAttachment && !(features & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT)) {
        return false;
    }
    if ((usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) && features != 0) {
        // Vulkan 1.0 implies transfer support on optimal color/sampled images unless VK_KHR_maintenance1
        // advertises explicit transfer flags; check explicit flags only if either transfer bit is set.
        const VkFormatFeatureFlags transferMask = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if ((features & transferMask) != 0 && !(features & VK_FORMAT_FEATURE_TRANSFER_SRC_BIT)) {
            return false;
        }
    }
    if ((usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT) && features != 0) {
        const VkFormatFeatureFlags transferMask = VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if ((features & transferMask) != 0 && !(features & VK_FORMAT_FEATURE_TRANSFER_DST_BIT)) {
            return false;
        }
    }
    return features != 0;
}

bool DeviceCapabilities::supportsLinearFiltering(VkFormat format) const {
    return (optimalFeatures(format) & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
}

bool DeviceCapabilities::supportsLinearBlit(VkFormat format) const {
    const VkFormatFeatureFlags required =
        VK_FORMAT_FEATURE_BLIT_SRC_BIT |
        VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    return (optimalFeatures(format) & required) == required;
}

VKAPI_ATTR VkBool32 VKAPI_CALL Device::receiveValidation(
    VkDebugUtilsMessageSeverityFlagBitsEXT,
    VkDebugUtilsMessageTypeFlagsEXT,
    const VkDebugUtilsMessengerCallbackDataEXT *data,
    void *userData
) {
    auto &owner = *static_cast<Device *>(userData);
    ++owner.validationIssueCount_;
    const char *idName = (data && data->pMessageIdName) ? data->pMessageIdName : "Validation";
    const char *text = (data && data->pMessage) ? data->pMessage : "";
    const std::string formatted = diagnostics::message(idName, ": ", text);
    bool first = false;
    {
        std::lock_guard<std::mutex> lock(owner.validationMutex_);
        first = owner.validationMessages_.insert(formatted).second;
    }
    if (first) {
        IPR_REPORT_ERROR("VulkanValidation", formatted);
    }
    return VK_FALSE;
}

std::shared_ptr<Device> Device::create(const Options &options) {
    std::shared_ptr<Device> instance(new Device());
    if (!instance->initialize(options)) {
        return nullptr;
    }
    return instance;
}

Device::~Device() {
    if (device_ != VK_NULL_HANDLE) {
        waitUntilIdle();
        for (VkCommandBuffer buffer : freeCommandBuffers_) {
            vkFreeCommandBuffers(device_, commandPool_, 1, &buffer);
        }
        freeCommandBuffers_.clear();
        for (VkFence fence : freeFences_) {
            vkDestroyFence(device_, fence, nullptr);
        }
        freeFences_.clear();
        for (const auto &[count, queryPool] : freeTimestampPools_) {
            (void)count;
            if (queryPool != VK_NULL_HANDLE) {
                vkDestroyQueryPool(device_, queryPool, nullptr);
            }
        }
        freeTimestampPools_.clear();
        for (const auto &[key, sampler] : samplers_) {
            if (sampler != VK_NULL_HANDLE) {
                vkDestroySampler(device_, sampler, nullptr);
            }
        }
        samplers_.clear();
        if (pipelineCache_ != VK_NULL_HANDLE) {
            vkDestroyPipelineCache(device_, pipelineCache_, nullptr);
            pipelineCache_ = VK_NULL_HANDLE;
        }
        if (commandPool_ != VK_NULL_HANDLE) {
            vkDestroyCommandPool(device_, commandPool_, nullptr);
            commandPool_ = VK_NULL_HANDLE;
        }
        imageMemory_.destroy();
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (messenger_ != VK_NULL_HANDLE && instance_ != VK_NULL_HANDLE) {
        const auto destroyMessenger = reinterpret_cast<PFN_vkDestroyDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkDestroyDebugUtilsMessengerEXT")
        );
        if (destroyMessenger) {
            destroyMessenger(instance_, messenger_, nullptr);
        }
        messenger_ = VK_NULL_HANDLE;
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE;
    }
}

bool Device::initialize(const Options &options) {
    enablesValidation_ = options.enablesValidation;

    VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    application.pApplicationName = "IPR";
    application.pEngineName = "IPR";
    application.apiVersion = VK_API_VERSION_1_0;
    const auto enumerateVersion = reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion")
    );
    if (enumerateVersion) {
        uint32_t version = VK_API_VERSION_1_0;
        if (enumerateVersion(&version) == VK_SUCCESS) {
            application.apiVersion = std::min(version, uint32_t(VK_API_VERSION_1_1));
        }
    }

    std::vector<VkExtensionProperties> availableInstanceExtensions;
    if (enumerate(availableInstanceExtensions, [](uint32_t *count, VkExtensionProperties *values) {
            return vkEnumerateInstanceExtensionProperties(nullptr, count, values);
        }) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkEnumerateInstanceExtensionProperties failed");
        return false;
    }

    std::vector<const char *> instanceExtensions;
    if (options.enablesSurfaceExtensions) {
        if (hasExtension(availableInstanceExtensions, VK_KHR_SURFACE_EXTENSION_NAME)) {
            instanceExtensions.push_back(VK_KHR_SURFACE_EXTENSION_NAME);
        }
        #if defined( VK_KHR_android_surface )
        if (hasExtension(availableInstanceExtensions, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
            instanceExtensions.push_back(VK_KHR_ANDROID_SURFACE_EXTENSION_NAME);
        }
        #endif
        #if defined( VK_EXT_surface_maintenance1 )
        const std::array<const char *, 3> maintenanceExtensions = {
            VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME,
            VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME,
            VK_KHR_GET_PHYSICAL_DEVICE_PROPERTIES_2_EXTENSION_NAME,
        };
        const bool hasSurfaceMaintenance = std::all_of(
            maintenanceExtensions.begin(),
            maintenanceExtensions.end(),
            [&](const char *name) { return hasExtension(availableInstanceExtensions, name); }
        );
        if (hasSurfaceMaintenance) {
            capabilities_.supportsSurfaceMaintenance = true;
            instanceExtensions.insert(instanceExtensions.end(), maintenanceExtensions.begin(), maintenanceExtensions.end());
            if (hasExtension(availableInstanceExtensions, VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME)) {
                instanceExtensions.push_back(VK_KHR_EXTERNAL_FENCE_CAPABILITIES_EXTENSION_NAME);
            }
        }
        #endif
    }

    const char *validationLayer = "VK_LAYER_KHRONOS_validation";
    VkDebugUtilsMessengerCreateInfoEXT messengerInfo{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
    const VkValidationFeatureEnableEXT syncValidation = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
    VkValidationFeaturesEXT validationFeatures{VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT};
    if (enablesValidation_) {
        std::vector<VkLayerProperties> layers;
        if (enumerate(layers, [](uint32_t *count, VkLayerProperties *values) {
                return vkEnumerateInstanceLayerProperties(count, values);
            }) != VK_SUCCESS) {
            IPR_REPORT_ERROR(kCategory, "vkEnumerateInstanceLayerProperties failed");
            return false;
        }
        const bool layerPresent = std::any_of(layers.begin(), layers.end(), [&](const VkLayerProperties &layer) {
            return std::strcmp(layer.layerName, validationLayer) == 0;
        });
        if (!layerPresent) {
            IPR_REPORT_ERROR(kCategory, "Requested VK_LAYER_KHRONOS_validation is unavailable");
            return false;
        }
        bool hasDebugUtils = hasExtension(availableInstanceExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        bool hasValidationFeatures = hasExtension(availableInstanceExtensions, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
        std::vector<VkExtensionProperties> layerExtensions;
        if (enumerate(layerExtensions, [&](uint32_t *count, VkExtensionProperties *values) {
                return vkEnumerateInstanceExtensionProperties(validationLayer, count, values);
            }) == VK_SUCCESS) {
            hasDebugUtils = hasDebugUtils || hasExtension(layerExtensions, VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
            hasValidationFeatures = hasValidationFeatures || hasExtension(layerExtensions, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);
        }
        if (!hasDebugUtils || !hasValidationFeatures) {
            IPR_REPORT_ERROR(kCategory, "Requested validation requires debug utils and synchronization validation features");
            return false;
        }
        instanceExtensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        instanceExtensions.push_back(VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME);

        messengerInfo.messageSeverity =
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        messengerInfo.messageType =
            VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
            VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        messengerInfo.pfnUserCallback = &Device::receiveValidation;
        messengerInfo.pUserData = this;

        validationFeatures.pNext = &messengerInfo;
        validationFeatures.enabledValidationFeatureCount = 1;
        validationFeatures.pEnabledValidationFeatures = &syncValidation;
    }

    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &application;
    instanceInfo.enabledExtensionCount = static_cast<uint32_t>(instanceExtensions.size());
    instanceInfo.ppEnabledExtensionNames = instanceExtensions.data();
    if (enablesValidation_) {
        instanceInfo.enabledLayerCount = 1;
        instanceInfo.ppEnabledLayerNames = &validationLayer;
        instanceInfo.pNext = &validationFeatures;
    }
    if (vkCreateInstance(&instanceInfo, nullptr, &instance_) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkCreateInstance failed");
        return false;
    }

    if (enablesValidation_) {
        const auto createMessenger = reinterpret_cast<PFN_vkCreateDebugUtilsMessengerEXT>(
            vkGetInstanceProcAddr(instance_, "vkCreateDebugUtilsMessengerEXT")
        );
        if (!createMessenger || createMessenger(instance_, &messengerInfo, nullptr, &messenger_) != VK_SUCCESS) {
            IPR_REPORT_ERROR(kCategory, "vkCreateDebugUtilsMessengerEXT failed");
            return false;
        }
        IPR_TRACE("VulkanValidation", "Khronos validation enabled (including synchronization)");
    }

    std::vector<VkPhysicalDevice> physicalDevices;
    if (enumerate(physicalDevices, [&](uint32_t *count, VkPhysicalDevice *values) {
            return vkEnumeratePhysicalDevices(instance_, count, values);
        }) != VK_SUCCESS || physicalDevices.empty()) {
        IPR_REPORT_ERROR(kCategory, "no Vulkan physical device is available");
        return false;
    }

    // Prefer discrete or integrated GPUs over software devices when multiple exist.
    int bestScore = -1;
    uint32_t chosenTimestampValidBits = 0;
    for (VkPhysicalDevice candidate : physicalDevices) {
        std::vector<VkQueueFamilyProperties> families;
        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        if (familyCount == 0) {
            continue;
        }
        families.resize(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());

        std::optional<uint32_t> chosenFamily;
        const VkQueueFlags requiredFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
        for (uint32_t index = 0; index < familyCount; ++index) {
            if ((families[index].queueFlags & requiredFlags) == requiredFlags && families[index].queueCount > 0) {
                chosenFamily = index;
                break;
            }
        }
        if (!chosenFamily) {
            continue;
        }
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(candidate, &properties);
        int score = 1;
        if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            score = 4;
        } else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) {
            score = 3;
        } else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU) {
            score = 2;
        }
        if (score > bestScore) {
            bestScore = score;
            physicalDevice_ = candidate;
            queueFamilyIndex_ = *chosenFamily;
            chosenTimestampValidBits = families[*chosenFamily].timestampValidBits;
        }
    }
    if (physicalDevice_ == VK_NULL_HANDLE) {
        IPR_REPORT_ERROR(kCategory, "no graphics+compute Vulkan queue family is available");
        return false;
    }

    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(physicalDevice_, &properties);
    vkGetPhysicalDeviceMemoryProperties(physicalDevice_, &memoryProperties_);
    for (uint32_t index = 0; index < memoryProperties_.memoryTypeCount; ++index) {
        if ((memoryProperties_.memoryTypes[index].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) != 0) {
            capabilities_.supportsLazilyAllocatedMemory = true;
            break;
        }
    }

    capabilities_.maxTextureDimension2D = properties.limits.maxImageDimension2D;
    capabilities_.minUniformBufferOffsetAlignment =
        std::max<uint32_t>(1u, static_cast<uint32_t>(properties.limits.minUniformBufferOffsetAlignment));
    capabilities_.minStorageBufferOffsetAlignment =
        std::max<uint32_t>(1u, static_cast<uint32_t>(properties.limits.minStorageBufferOffsetAlignment));
    capabilities_.optimalBufferCopyOffsetAlignment =
        std::max<uint32_t>(4u, static_cast<uint32_t>(properties.limits.optimalBufferCopyOffsetAlignment));
    capabilities_.optimalBufferCopyRowPitchAlignment =
        std::max<uint32_t>(4u, static_cast<uint32_t>(properties.limits.optimalBufferCopyRowPitchAlignment));
    capabilities_.maxStorageBufferRange = properties.limits.maxStorageBufferRange;
    capabilities_.maxSamplerAnisotropy = std::max(1.0f, properties.limits.maxSamplerAnisotropy);
    capabilities_.timestampPeriodNS = properties.limits.timestampPeriod;
    capabilities_.timestampValidBits = chosenTimestampValidBits;
    capabilities_.supportsTimestamps =
        properties.limits.timestampPeriod > 0.0f && chosenTimestampValidBits > 0;

    for (VkFormat format : kQueriedFormats) {
        VkFormatProperties formatProperties{};
        vkGetPhysicalDeviceFormatProperties(physicalDevice_, format, &formatProperties);
        capabilities_.optimalFormatFeatures[static_cast<uint32_t>(format)] = formatProperties.optimalTilingFeatures;
    }

    VkPhysicalDeviceFeatures supportedFeatures{};
    vkGetPhysicalDeviceFeatures(physicalDevice_, &supportedFeatures);
    VkPhysicalDeviceFeatures enabledFeatures{};
    if (supportedFeatures.dualSrcBlend) {
        enabledFeatures.dualSrcBlend = VK_TRUE;
        capabilities_.supportsDualSourceBlend = true;
    }
    if (supportedFeatures.independentBlend) {
        enabledFeatures.independentBlend = VK_TRUE;
        capabilities_.supportsIndependentBlend = true;
    }
    if (supportedFeatures.samplerAnisotropy) {
        enabledFeatures.samplerAnisotropy = VK_TRUE;
        capabilities_.supportsSamplerAnisotropy = true;
    }

    std::vector<VkExtensionProperties> deviceExtensions;
    if (enumerate(deviceExtensions, [&](uint32_t *count, VkExtensionProperties *values) {
            return vkEnumerateDeviceExtensionProperties(physicalDevice_, nullptr, count, values);
        }) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkEnumerateDeviceExtensionProperties failed");
        return false;
    }

    std::vector<const char *> enabledDeviceExtensions;
    if (options.enablesSurfaceExtensions && hasExtension(deviceExtensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
        enabledDeviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    }

    auto getFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2KHR>(
        vkGetInstanceProcAddr(instance_, "vkGetPhysicalDeviceFeatures2KHR")
    );
    if (!getFeatures2) {
        getFeatures2 = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2KHR>(
            vkGetInstanceProcAddr(instance_, "vkGetPhysicalDeviceFeatures2")
        );
    }

    void *devicePNext = nullptr;
    #if defined( VK_EXT_swapchain_maintenance1 )
    VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT swapchainMaintenanceFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT
    };
    if (getFeatures2 && capabilities_.supportsSurfaceMaintenance &&
        hasExtension(deviceExtensions, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2KHR features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR};
        features2.pNext = &swapchainMaintenanceFeatures;
        getFeatures2(physicalDevice_, &features2);
        if (swapchainMaintenanceFeatures.swapchainMaintenance1 == VK_TRUE) {
            capabilities_.supportsPresentationFences = true;
            enabledDeviceExtensions.push_back(VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME);
            swapchainMaintenanceFeatures.pNext = devicePNext;
            devicePNext = &swapchainMaintenanceFeatures;
        }
    }
    #endif

    #if defined( VK_EXT_rasterization_order_attachment_access )
    VkPhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT rasterOrderFeatures{
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_FEATURES_EXT
    };
    if (getFeatures2 &&
        hasExtension(deviceExtensions, VK_EXT_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2KHR features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2_KHR};
        features2.pNext = &rasterOrderFeatures;
        getFeatures2(physicalDevice_, &features2);
        if (rasterOrderFeatures.rasterizationOrderColorAttachmentAccess == VK_TRUE) {
            rasterOrderFeatures.rasterizationOrderDepthAttachmentAccess = VK_FALSE;
            rasterOrderFeatures.rasterizationOrderStencilAttachmentAccess = VK_FALSE;
            capabilities_.supportsRasterizationOrderColorAttachmentAccess = true;
            enabledDeviceExtensions.push_back(VK_EXT_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME);
            rasterOrderFeatures.pNext = devicePNext;
            devicePNext = &rasterOrderFeatures;
        }
    }
    #endif

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = queueFamilyIndex_;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;

    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = static_cast<uint32_t>(enabledDeviceExtensions.size());
    deviceInfo.ppEnabledExtensionNames = enabledDeviceExtensions.data();
    deviceInfo.pEnabledFeatures = &enabledFeatures;
    deviceInfo.pNext = devicePNext;

    if (vkCreateDevice(physicalDevice_, &deviceInfo, nullptr, &device_) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkCreateDevice failed");
        return false;
    }
    vkGetDeviceQueue(device_, queueFamilyIndex_, 0, &queue_);
    imageMemory_.initialize(device_, memoryProperties_);

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = queueFamilyIndex_;
    if (vkCreateCommandPool(device_, &poolInfo, nullptr, &commandPool_) != VK_SUCCESS) {
        IPR_REPORT_ERROR(kCategory, "vkCreateCommandPool failed");
        return false;
    }

    VkPipelineCacheCreateInfo cacheInfo{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    (void)vkCreatePipelineCache(device_, &cacheInfo, nullptr, &pipelineCache_);

    return createSamplers();
}

bool Device::createSamplers() {
    for (VkFilter minFilter : {VK_FILTER_NEAREST, VK_FILTER_LINEAR}) {
        for (VkFilter magFilter : {VK_FILTER_NEAREST, VK_FILTER_LINEAR}) {
            for (VkSamplerMipmapMode mipmapMode : {VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_MIPMAP_MODE_LINEAR}) {
                for (bool clampToZeroMip : {false, true}) {
                    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
                    info.magFilter = magFilter;
                    info.minFilter = minFilter;
                    info.mipmapMode = mipmapMode;
                    info.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                    info.minLod = 0.0f;
                    info.maxLod = clampToZeroMip ? 0.25f : VK_LOD_CLAMP_NONE;
                    VkSampler created = VK_NULL_HANDLE;
                    if (vkCreateSampler(device_, &info, nullptr, &created) != VK_SUCCESS) {
                        IPR_REPORT_ERROR(kCategory, "vkCreateSampler failed");
                        return false;
                    }
                    samplers_.emplace(SamplerKey{minFilter, magFilter, mipmapMode, clampToZeroMip}, created);
                }
            }
        }
    }
    return true;
}

VkSampler Device::sampler(
    VkFilter minFilter,
    VkFilter magFilter,
    VkSamplerMipmapMode mipmapMode,
    bool clampToZeroMip
) const {
    const auto found = samplers_.find(SamplerKey{minFilter, magFilter, mipmapMode, clampToZeroMip});
    return found != samplers_.end() ? found->second : VK_NULL_HANDLE;
}

bool Device::supportsSurface(VkSurfaceKHR surface) const {
    if (physicalDevice_ == VK_NULL_HANDLE || surface == VK_NULL_HANDLE) {
        return false;
    }
    VkBool32 supported = VK_FALSE;
    if (vkGetPhysicalDeviceSurfaceSupportKHR(physicalDevice_, queueFamilyIndex_, surface, &supported) != VK_SUCCESS) {
        return false;
    }
    return supported == VK_TRUE;
}

VkCommandBuffer Device::beginCommands() {
    pollCompletedSubmissions();

    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    if (!freeCommandBuffers_.empty()) {
        commandBuffer = freeCommandBuffers_.back();
        freeCommandBuffers_.pop_back();
        if (vkResetCommandBuffer(commandBuffer, 0) != VK_SUCCESS) {
            vkFreeCommandBuffers(device_, commandPool_, 1, &commandBuffer);
            commandBuffer = VK_NULL_HANDLE;
        }
    }
    if (commandBuffer == VK_NULL_HANDLE) {
        VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocateInfo.commandPool = commandPool_;
        allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocateInfo.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device_, &allocateInfo, &commandBuffer) != VK_SUCCESS) {
            IPR_REPORT_ERROR(kCategory, "vkAllocateCommandBuffers failed");
            return VK_NULL_HANDLE;
        }
    }

    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (vkBeginCommandBuffer(commandBuffer, &beginInfo) != VK_SUCCESS) {
        freeCommandBuffers_.push_back(commandBuffer);
        IPR_REPORT_ERROR(kCategory, "vkBeginCommandBuffer failed");
        return VK_NULL_HANDLE;
    }
    activeCommandBuffer_ = commandBuffer;
    return commandBuffer;
}

uint64_t Device::submitCommands(
    VkCommandBuffer commandBuffer,
    const SubmissionOptions &options,
    VkResult *outResult
) {
    if (commandBuffer == VK_NULL_HANDLE) {
        if (outResult) {
            *outResult = VK_ERROR_INITIALIZATION_FAILED;
        }
        return 0;
    }
    if (activeCommandBuffer_ == commandBuffer) {
        activeCommandBuffer_ = VK_NULL_HANDLE;
    }
    const VkResult endResult = vkEndCommandBuffer(commandBuffer);
    if (endResult != VK_SUCCESS) {
        freeCommandBuffers_.push_back(commandBuffer);
        if (!inFlight_.empty()) {
            for (StagedCleanup &item : activeCleanups_) {
                retiredInFlightBytes_ += item.bytes;
                inFlight_.back().retiredBytes += item.bytes;
                inFlight_.back().cleanups.push_back(std::move(item));
            }
            activeCleanups_.clear();
        } else {
            runCleanups(activeCleanups_);
        }
        if (outResult) {
            *outResult = endResult;
        }
        IPR_REPORT_ERROR(kCategory, "vkEndCommandBuffer failed: ", int(endResult));
        return 0;
    }

    VkFence fence = VK_NULL_HANDLE;
    if (!freeFences_.empty()) {
        fence = freeFences_.back();
        freeFences_.pop_back();
        vkResetFences(device_, 1, &fence);
    } else {
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        if (vkCreateFence(device_, &fenceInfo, nullptr, &fence) != VK_SUCCESS) {
            freeCommandBuffers_.push_back(commandBuffer);
            if (outResult) {
                *outResult = VK_ERROR_OUT_OF_HOST_MEMORY;
            }
            IPR_REPORT_ERROR(kCategory, "vkCreateFence failed");
            return 0;
        }
    }

    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &commandBuffer;
    if (options.waitSemaphore != VK_NULL_HANDLE) {
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &options.waitSemaphore;
        submitInfo.pWaitDstStageMask = &options.waitStage;
    }
    if (options.signalSemaphore != VK_NULL_HANDLE) {
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &options.signalSemaphore;
    }

    const VkResult submitResult = vkQueueSubmit(queue_, 1, &submitInfo, fence);
    if (outResult) {
        *outResult = submitResult;
    }
    if (submitResult != VK_SUCCESS) {
        freeFences_.push_back(fence);
        freeCommandBuffers_.push_back(commandBuffer);
        if (!inFlight_.empty()) {
            for (StagedCleanup &item : activeCleanups_) {
                retiredInFlightBytes_ += item.bytes;
                inFlight_.back().retiredBytes += item.bytes;
                inFlight_.back().cleanups.push_back(std::move(item));
            }
            activeCleanups_.clear();
        } else {
            runCleanups(activeCleanups_);
        }
        IPR_REPORT_ERROR(kCategory, "vkQueueSubmit failed: ", int(submitResult));
        return 0;
    }

    const uint64_t serial = ++nextSubmissionSerial_;
    InFlightSubmission submission;
    submission.serial = serial;
    submission.commandBuffer = commandBuffer;
    submission.fence = fence;
    for (StagedCleanup &item : activeCleanups_) {
        submission.retiredBytes += item.bytes;
        retiredInFlightBytes_ += item.bytes;
        submission.cleanups.push_back(std::move(item));
    }
    activeCleanups_.clear();
    inFlight_.push_back(std::move(submission));

    if (options.waitForCompletion) {
        vkWaitForFences(device_, 1, &fence, VK_TRUE, UINT64_MAX);
        pollCompletedSubmissions();
    }
    return serial;
}

void Device::discardCommands(VkCommandBuffer commandBuffer) {
    if (commandBuffer == VK_NULL_HANDLE) {
        return;
    }
    if (activeCommandBuffer_ == commandBuffer) {
        activeCommandBuffer_ = VK_NULL_HANDLE;
    }
    vkEndCommandBuffer(commandBuffer);
    freeCommandBuffers_.push_back(commandBuffer);
    if (!inFlight_.empty()) {
        for (StagedCleanup &item : activeCleanups_) {
            retiredInFlightBytes_ += item.bytes;
            inFlight_.back().retiredBytes += item.bytes;
            inFlight_.back().cleanups.push_back(std::move(item));
        }
        activeCleanups_.clear();
    } else {
        runCleanups(activeCleanups_);
    }
}

bool Device::submitImmediate(const std::function<void(VkCommandBuffer)> &record) {
    // Save active recording state so immediate static uploads do not clobber an active frame buffer.
    VkCommandBuffer savedActive = activeCommandBuffer_;
    std::vector<StagedCleanup> savedCleanups = std::move(activeCleanups_);
    activeCommandBuffer_ = VK_NULL_HANDLE;
    activeCleanups_.clear();

    VkCommandBuffer cmd = beginCommands();
    if (cmd == VK_NULL_HANDLE) {
        activeCommandBuffer_ = savedActive;
        activeCleanups_ = std::move(savedCleanups);
        return false;
    }
    record(cmd);
    SubmissionOptions options;
    options.waitForCompletion = true;
    VkResult result = VK_SUCCESS;
    const uint64_t serial = submitCommands(cmd, options, &result);

    activeCommandBuffer_ = savedActive;
    for (StagedCleanup &item : savedCleanups) {
        activeCleanups_.push_back(std::move(item));
    }
    return serial != 0 && result == VK_SUCCESS;
}

void Device::retire(std::function<void()> cleanup, uint64_t bytes) {
    if (!cleanup) {
        return;
    }
    if (device_ == VK_NULL_HANDLE) {
        cleanup();
        return;
    }
    if (activeCommandBuffer_ != VK_NULL_HANDLE) {
        activeCleanups_.push_back({std::move(cleanup), bytes});
        return;
    }
    pollCompletedSubmissions();
    if (!inFlight_.empty()) {
        inFlight_.back().retiredBytes += bytes;
        retiredInFlightBytes_ += bytes;
        inFlight_.back().cleanups.push_back({std::move(cleanup), bytes});
        return;
    }
    cleanup();
}

void Device::pollCompletedSubmissions() {
    if (pollingSubmissions_ || inFlight_.empty()) {
        return;
    }
    struct PollingGuard {
        bool &flag;
        ~PollingGuard() {
            flag = false;
        }
    };
    pollingSubmissions_ = true;
    PollingGuard guard{pollingSubmissions_};

    while (!inFlight_.empty()) {
        std::vector<InFlightSubmission> completed;
        size_t completedCount = 0;
        while (completedCount < inFlight_.size()) {
            InFlightSubmission &submission = inFlight_[completedCount];
            const VkResult status = vkGetFenceStatus(device_, submission.fence);
            if (status != VK_SUCCESS) {
                break;
            }
            if (retiredInFlightBytes_ >= submission.retiredBytes) {
                retiredInFlightBytes_ -= submission.retiredBytes;
            } else {
                retiredInFlightBytes_ = 0;
            }
            freeCommandBuffers_.push_back(submission.commandBuffer);
            freeFences_.push_back(submission.fence);
            completed.push_back(std::move(submission));
            ++completedCount;
        }
        if (completedCount == 0) {
            break;
        }
        inFlight_.erase(inFlight_.begin(), inFlight_.begin() + static_cast<ptrdiff_t>(completedCount));
        for (InFlightSubmission &submission : completed) {
            runCleanups(submission.cleanups);
        }
    }
}

bool Device::waitUntilIdle() {
    if (device_ == VK_NULL_HANDLE) {
        return true;
    }
    const VkResult result = vkDeviceWaitIdle(device_);
    while (!inFlight_.empty() || !activeCleanups_.empty()) {
        std::vector<InFlightSubmission> completed = std::move(inFlight_);
        inFlight_.clear();
        retiredInFlightBytes_ = 0;
        for (InFlightSubmission &submission : completed) {
            freeCommandBuffers_.push_back(submission.commandBuffer);
            freeFences_.push_back(submission.fence);
        }
        for (InFlightSubmission &submission : completed) {
            runCleanups(submission.cleanups);
        }
        runCleanups(activeCleanups_);
    }
    return result == VK_SUCCESS;
}

void Device::runCleanups(std::vector<StagedCleanup> &cleanups) {
    std::vector<StagedCleanup> local = std::move(cleanups);
    cleanups.clear();
    for (StagedCleanup &entry : local) {
        if (entry.action) {
            auto action = std::move(entry.action);
            action();
        }
    }
}

VkQueryPool Device::acquireTimestampQueryPool(uint32_t queryCount) {
    if (device_ == VK_NULL_HANDLE || queryCount == 0 || !capabilities_.supportsTimestamps) {
        return VK_NULL_HANDLE;
    }
    for (size_t index = 0; index < freeTimestampPools_.size(); ++index) {
        if (freeTimestampPools_[index].first == queryCount) {
            VkQueryPool pool = freeTimestampPools_[index].second;
            freeTimestampPools_.erase(freeTimestampPools_.begin() + static_cast<ptrdiff_t>(index));
            return pool;
        }
    }
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = queryCount;
    VkQueryPool created = VK_NULL_HANDLE;
    if (vkCreateQueryPool(device_, &info, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return created;
}

void Device::recycleTimestampQueryPool(VkQueryPool pool, uint32_t queryCount) {
    if (pool == VK_NULL_HANDLE) {
        return;
    }
    if (device_ == VK_NULL_HANDLE) {
        return;
    }
    freeTimestampPools_.emplace_back(queryCount, pool);
}

} // namespace ipr::vulkan
