//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/DeviceMemory.h"
#include "Vulkan/Texture.h"
#include "Vulkan/TextureSampling.h"
#include "Vulkan/FrameCommands.h"
#include "Vulkan/MappedBuffer.h"
#include <memory>
#include <algorithm>
#include <bit>
#include "Support/TestSupport.h"
#include <cstring>
#include <vector>

namespace ipr::vulkan {

class RendererTestAccess {
public:
    static std::unique_ptr<Texture> texture(
        VkDevice device,
        VkPhysicalDevice physicalDevice,
        VkFormat format,
        uint32_t levels,
        bool renderTarget = false,
        uint32_t width = 9,
        uint32_t height = 5
    ) {
        auto texture = std::unique_ptr<Texture>(new Texture(device));
        CHECK_EQUAL(texture->createStorage(physicalDevice, width, height, format,
            VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                (renderTarget ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : 0), levels), VK_SUCCESS);
        return texture;
    }
    static void stage(Texture &texture, VkPhysicalDevice physicalDevice, std::span<const uint8_t> pixels, size_t componentBytes) {
        CHECK_EQUAL(texture.createUploadStorage(physicalDevice, pixels, componentBytes, false), VK_SUCCESS);
    }
    static void createDescriptors(Texture &texture, const TextureSampling &sampling) {
        CHECK_EQUAL(texture.createDescriptors(sampling.layout(), sampling.samplers()), VK_SUCCESS);
    }
    static VkResult createFramebuffer(Texture &texture, VkRenderPass pass) {
        return texture.createFramebuffer(pass);
    }
    static VkFramebuffer framebufferHandle(const Texture &texture) { return texture.framebuffer_; }
    static VkImage imageHandle(const Texture &texture) { return texture.image_; }
    static void encodeUpload(Texture &texture, VkCommandBuffer commands) {
        texture.encodeUpload(commands);
    }
};

} // namespace ipr::vulkan

namespace {

struct DeviceResources {
    VkInstance instance_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkImage image_ = VK_NULL_HANDLE;
    VkDeviceMemory memory_ = VK_NULL_HANDLE;
    bool mapped_ = false;
    std::unique_ptr<ipr::vulkan::MappedBuffer> readback_;
    std::unique_ptr<ipr::vulkan::FrameCommands> commands_;
    std::unique_ptr<ipr::vulkan::Texture> texture_;
    std::unique_ptr<ipr::vulkan::TextureSampling> sampling_;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    uint32_t family_ = 0;

    void releaseStorage() {
        if (mapped_) {
            vkUnmapMemory(device_, memory_);
            mapped_ = false;
        }
        vkDestroyBuffer(device_, buffer_, nullptr);
        vkDestroyImage(device_, image_, nullptr);
        vkFreeMemory(device_, memory_, nullptr);
        buffer_ = VK_NULL_HANDLE;
        image_ = VK_NULL_HANDLE;
        memory_ = VK_NULL_HANDLE;
    }

    ~DeviceResources() {
        if (device_) {
            vkDeviceWaitIdle(device_);
            commands_.reset();
            texture_.reset();
            vkDestroyRenderPass(device_, renderPass_, nullptr);
            sampling_.reset();
            readback_.reset();
            releaseStorage();
            vkDestroyDevice(device_, nullptr);
        }
        if (instance_) {
            vkDestroyInstance(instance_, nullptr);
        }
    }
};

VkPhysicalDevice createDevice(DeviceResources &resources) {
    VkInstanceCreateInfo instance{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    CHECK_EQUAL(vkCreateInstance(&instance, nullptr, &resources.instance_), VK_SUCCESS);
    uint32_t count = 0;
    CHECK_EQUAL(vkEnumeratePhysicalDevices(resources.instance_, &count, nullptr), VK_SUCCESS);
    CHECK_GREATER(count, 0u);
    std::vector<VkPhysicalDevice> devices(count);
    CHECK_EQUAL(vkEnumeratePhysicalDevices(resources.instance_, &count, devices.data()), VK_SUCCESS);
    const auto physical = devices.front();
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, nullptr);
    std::vector<VkQueueFamilyProperties> queues(count);
    vkGetPhysicalDeviceQueueFamilyProperties(physical, &count, queues.data());
    uint32_t family = 0;
    while (family < count && (!queues[family].queueCount || !(queues[family].queueFlags & VK_QUEUE_GRAPHICS_BIT))) {
        ++family;
    }
    CHECK_LESS(family, count);
    float priority = 1;
    VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue.queueFamilyIndex = family;
    queue.queueCount = 1;
    queue.pQueuePriorities = &priority;
    VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    device.queueCreateInfoCount = 1;
    device.pQueueCreateInfos = &queue;
    CHECK_EQUAL(vkCreateDevice(physical, &device, nullptr, &resources.device_), VK_SUCCESS);
    resources.family_ = family;
    return physical;
}

void nativeAllocation() {
    DeviceResources resources;
    const auto physical = createDevice(resources);
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
    for (unsigned iteration = 0; iteration < 16; ++iteration) {
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = 4096;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        CHECK_EQUAL(vkCreateBuffer(resources.device_, &buffer, nullptr, &resources.buffer_), VK_SUCCESS);
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(resources.device_, resources.buffer_, &requirements);
        CHECK_EQUAL(ipr::vulkan::allocateDeviceMemory(resources.device_, memoryProperties, requirements,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, resources.memory_), VK_SUCCESS);
        CHECK_EQUAL(vkBindBufferMemory(resources.device_, resources.buffer_, resources.memory_, 0), VK_SUCCESS);
        void *mapped = nullptr;
        CHECK_EQUAL(vkMapMemory(resources.device_, resources.memory_, 0, buffer.size, 0, &mapped), VK_SUCCESS);
        resources.mapped_ = true;
        std::memset(mapped, int(iteration + 1), size_t(buffer.size));
        for (size_t index = 0; index < buffer.size; ++index) {
            CHECK_EQUAL(static_cast<unsigned char *>(mapped)[index], iteration + 1);
        }
        resources.releaseStorage();
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = VK_FORMAT_R8G8B8A8_UNORM;
        image.extent = {16, 16, 1};
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        CHECK_EQUAL(vkCreateImage(resources.device_, &image, nullptr, &resources.image_), VK_SUCCESS);
        vkGetImageMemoryRequirements(resources.device_, resources.image_, &requirements);
        CHECK_EQUAL(ipr::vulkan::allocateDeviceMemory(resources.device_, memoryProperties, requirements,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, resources.memory_), VK_SUCCESS);
        CHECK_EQUAL(vkBindImageMemory(resources.device_, resources.image_, resources.memory_, 0), VK_SUCCESS);
        resources.releaseStorage();
    }
}

void nativeUploadFormat(
    VkFormat pixelFormat,
    size_t componentBytes,
    size_t inputBytes,
    uint32_t width = 9,
    uint32_t height = 5,
    bool spatialPattern = false
) {
    DeviceResources resources;
    const auto physical = createDevice(resources);
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(physical, &properties);
    VkFormatProperties format{};
    vkGetPhysicalDeviceFormatProperties(physical, pixelFormat, &format);
    const VkFormatFeatureFlags required = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
    CHECK_EQUAL(format.optimalTilingFeatures & required, required);
    const uint32_t levels = std::bit_width(std::max(width, height));
    resources.texture_ = ipr::vulkan::RendererTestAccess::texture(resources.device_, physical, pixelFormat, levels, false, width, height);
    resources.sampling_ = std::make_unique<ipr::vulkan::TextureSampling>(resources.device_);
    CHECK_EQUAL(resources.sampling_->create(), VK_SUCCESS);
    ipr::vulkan::RendererTestAccess::createDescriptors(*resources.texture_, *resources.sampling_);
    const size_t pixelBytes = 4 * componentBytes;
    // An affine color field has a closed-form value at each destination texel center.
    // The chosen dimensions and coefficients keep every expected normalized value integral;
    // no recursive copy of the production blit implementation is used as the reference.
    const auto color = [spatialPattern](double x, double y) -> std::array<uint16_t, 4> {
        if (spatialPattern) {
            return {uint16_t(16 * x), uint16_t(16 * y), uint16_t(8 * x + 8 * y), 255};
        }
        return {31, 63, 95, 127};
    };
    std::vector<uint8_t> input(size_t(width) * height * 4 * inputBytes);
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const auto channels = color(x, y);
            constexpr size_t kBGRA[] = {2, 1, 0, 3};
            for (size_t channel = 0; channel < 4; ++channel) {
                const uint16_t value = channels[kBGRA[channel]] * (inputBytes == 1 ? 1 : 257);
                std::memcpy(input.data() + ((size_t(y) * width + x) * 4 + channel) * inputBytes, &value, inputBytes);
            }
        }
    }
    ipr::vulkan::RendererTestAccess::stage(*resources.texture_, physical, input, inputBytes);
    resources.readback_ = std::make_unique<ipr::vulkan::MappedBuffer>(resources.device_);
    CHECK_EQUAL(resources.readback_->create(physical, 4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT), VK_SUCCESS);
    resources.commands_ = std::make_unique<ipr::vulkan::FrameCommands>(resources.device_);
    CHECK_EQUAL(resources.commands_->create(resources.family_), VK_SUCCESS);
    const auto commands = resources.commands_->buffer();
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    CHECK_EQUAL(vkBeginCommandBuffer(commands, &begin), VK_SUCCESS);
    ipr::vulkan::RendererTestAccess::encodeUpload(*resources.texture_, commands);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image = ipr::vulkan::RendererTestAccess::imageHandle(*resources.texture_);
    barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
    std::vector<VkBufferImageCopy> copies;
    VkDeviceSize bytes = 0;
    for (uint32_t level = 0; level < levels; ++level) {
        VkBufferImageCopy copy{};
        copy.bufferOffset = bytes;
        copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, level, 0, 1};
        copy.imageExtent = {std::max(1u, width >> level), std::max(1u, height >> level), 1};
        bytes += copy.imageExtent.width * copy.imageExtent.height * pixelBytes;
        copies.push_back(copy);
    }
    vkCmdCopyImageToBuffer(commands, barrier.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        resources.readback_->handle(), uint32_t(copies.size()), copies.data());
    VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
    vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
        0, 1, &host, 0, nullptr, 0, nullptr);
    CHECK_EQUAL(vkEndCommandBuffer(commands), VK_SUCCESS);

    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &commands;
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(resources.device_, resources.family_, 0, &queue);
    CHECK_EQUAL(vkQueueSubmit(queue, 1, &submit, resources.commands_->completionFence()), VK_SUCCESS);
    CHECK_EQUAL(vkWaitForFences(resources.device_, 1, &resources.commands_->completionFence(), VK_TRUE, UINT64_MAX), VK_SUCCESS);
    const auto *mapped = static_cast<const unsigned char *>(resources.readback_->contents());
    for (const auto &copy : copies) {
        for (uint32_t y = 0; y < copy.imageExtent.height; ++y) {
            for (uint32_t x = 0; x < copy.imageExtent.width; ++x) {
                const auto expected = color((x + 0.5) * width / copy.imageExtent.width - 0.5,
                    (y + 0.5) * height / copy.imageExtent.height - 0.5);
                for (size_t channel = 0; channel < 4; ++channel) {
                    const auto offset = copy.bufferOffset +
                        (size_t(y) * copy.imageExtent.width + x) * pixelBytes + channel * componentBytes;
                    uint16_t actual = 0;
                    std::memcpy(&actual, mapped + offset, componentBytes);
                    CHECK_EQUAL(actual, expected[channel] * (componentBytes == 1 ? 1 : 257));
                }
            }
        }
    }
}

void nativeFramebufferFormats() {
    for (auto format : {VK_FORMAT_R16G16B16A16_UNORM, VK_FORMAT_R16G16B16A16_SFLOAT, VK_FORMAT_R32G32B32A32_SFLOAT}) {
        DeviceResources resources;
        const auto physical = createDevice(resources);
        resources.texture_ = ipr::vulkan::RendererTestAccess::texture(resources.device_, physical, format, 1, true);
        VkAttachmentDescription attachment{};
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color;
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = 1;
        info.pAttachments = &attachment;
        info.subpassCount = 1;
        info.pSubpasses = &subpass;
        VkRenderPass candidate = VK_NULL_HANDLE;
        CHECK_EQUAL(vkCreateRenderPass(resources.device_, &info, nullptr, &candidate), VK_SUCCESS);
        resources.renderPass_ = candidate;
        auto sampled = ipr::vulkan::RendererTestAccess::texture(resources.device_, physical, format, 1);
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*sampled, resources.renderPass_), VK_ERROR_INITIALIZATION_FAILED);
        sampled.reset();
        CHECK_EQUAL(ipr::vulkan::RendererTestAccess::createFramebuffer(*resources.texture_, resources.renderPass_), VK_SUCCESS);
        resources.commands_ = std::make_unique<ipr::vulkan::FrameCommands>(resources.device_);
        CHECK_EQUAL(resources.commands_->create(resources.family_), VK_SUCCESS);
        resources.readback_ = std::make_unique<ipr::vulkan::MappedBuffer>(resources.device_);
        CHECK_EQUAL(resources.readback_->create(physical, 4096, VK_BUFFER_USAGE_TRANSFER_DST_BIT), VK_SUCCESS);
        VkQueue queue = VK_NULL_HANDLE;
        vkGetDeviceQueue(resources.device_, resources.family_, 0, &queue);
        const auto &commands = *resources.commands_;
        // Negative and over-one values must survive floating-point attachment storage.
        const std::array<std::array<float, 4>, 2> colors{{{-0.5f, 0.25f, 2.f, 1.f}, {1.5f, -2.f, 0.125f, 0.75f}}};
        const std::array<std::array<uint16_t, 4>, 2> half{{{0xb800, 0x3400, 0x4000, 0x3c00}, {0x3e00, 0xc000, 0x3000, 0x3a00}}};
        for (unsigned iteration = 0; iteration < 4; ++iteration) {
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            CHECK_EQUAL(vkBeginCommandBuffer(commands.buffer(), &begin), VK_SUCCESS);
            VkClearValue clear{};
            std::copy(colors[iteration % 2].begin(), colors[iteration % 2].end(), clear.color.float32);
            VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            pass.renderPass = resources.renderPass_;
            pass.framebuffer = ipr::vulkan::RendererTestAccess::framebufferHandle(*resources.texture_);
            pass.renderArea.extent = {9, 5};
            pass.clearValueCount = 1;
            pass.pClearValues = &clear;
            vkCmdBeginRenderPass(commands.buffer(), &pass, VK_SUBPASS_CONTENTS_INLINE);
            VkClearAttachment rectangle{};
            rectangle.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            std::copy(colors[1 - iteration % 2].begin(), colors[1 - iteration % 2].end(), rectangle.clearValue.color.float32);
            const VkClearRect region{{{2, 1}, {4, 3}}, 0, 1};
            vkCmdClearAttachments(commands.buffer(), 1, &rectangle, 1, &region);
            vkCmdEndRenderPass(commands.buffer());
            VkImageMemoryBarrier image{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            image.image = ipr::vulkan::RendererTestAccess::imageHandle(*resources.texture_);
            image.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            image.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            image.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            image.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            image.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            image.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            image.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            vkCmdPipelineBarrier(commands.buffer(), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                0, 0, nullptr, 0, nullptr, 1, &image);
            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = {9, 5, 1};
            vkCmdCopyImageToBuffer(commands.buffer(), image.image, image.newLayout, resources.readback_->handle(), 1, &copy);
            VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
            vkCmdPipelineBarrier(commands.buffer(), VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                0, 1, &host, 0, nullptr, 0, nullptr);
            CHECK_EQUAL(vkEndCommandBuffer(commands.buffer()), VK_SUCCESS);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &commands.buffer();
            CHECK_EQUAL(vkQueueSubmit(queue, 1, &submit, commands.completionFence()), VK_SUCCESS);
            CHECK_EQUAL(vkWaitForFences(resources.device_, 1, &commands.completionFence(), VK_TRUE, 5000000000ull), VK_SUCCESS);
            const auto *bytes = static_cast<const uint8_t *>(resources.readback_->contents());
            for (unsigned y = 0; y < 5; ++y) {
                for (unsigned x = 0; x < 9; ++x) {
                    const unsigned colorIndex = (x >= 2 && x < 6 && y >= 1 && y < 4) ? 1 - iteration % 2 : iteration % 2;
                    for (unsigned channel = 0; channel < 4; ++channel) {
                        const size_t component = (y * 9 + x) * 4 + channel;
                        if (format == VK_FORMAT_R32G32B32A32_SFLOAT) {
                            float value;
                            std::memcpy(&value, bytes + component * sizeof(value), sizeof(value));
                            CHECK_EQUAL(value, colors[colorIndex][channel]);
                        } else {
                            uint16_t value;
                            std::memcpy(&value, bytes + component * sizeof(value), sizeof(value));
                            if (format == VK_FORMAT_R16G16B16A16_SFLOAT) {
                                CHECK_EQUAL(value, half[colorIndex][channel]);
                            } else {
                                const auto expected = uint16_t(std::round(std::clamp(colors[colorIndex][channel], 0.f, 1.f) * 65535.f));
                                CHECK_EQUAL(value, expected);
                            }
                        }
                    }
                }
            }
            CHECK_EQUAL(vkResetCommandBuffer(commands.buffer(), 0), VK_SUCCESS);
            CHECK_EQUAL(vkResetFences(resources.device_, 1, &commands.completionFence()), VK_SUCCESS);
        }
    }
}

void nativeCommandReuse() {
    DeviceResources resources;
    createDevice(resources);
    resources.commands_ = std::make_unique<ipr::vulkan::FrameCommands>(resources.device_);
    CHECK_EQUAL(resources.commands_->create(resources.family_), VK_SUCCESS);
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(resources.device_, resources.family_, 0, &queue);
    const auto &commands = *resources.commands_;
    for (unsigned iteration = 0; iteration < 16; ++iteration) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        CHECK_EQUAL(vkBeginCommandBuffer(commands.buffer(), &begin), VK_SUCCESS);
        CHECK_EQUAL(vkEndCommandBuffer(commands.buffer()), VK_SUCCESS);
        VkSubmitInfo submissions[2]{};
        submissions[0].sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submissions[0].signalSemaphoreCount = 1;
        submissions[0].pSignalSemaphores = &commands.imageAcquired();
        submissions[1].sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submissions[1].waitSemaphoreCount = 1;
        submissions[1].pWaitSemaphores = &commands.imageAcquired();
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        submissions[1].pWaitDstStageMask = &stage;
        submissions[1].commandBufferCount = 1;
        submissions[1].pCommandBuffers = &commands.buffer();
        CHECK_EQUAL(vkQueueSubmit(queue, 2, submissions, commands.completionFence()), VK_SUCCESS);
        CHECK_EQUAL(vkWaitForFences(resources.device_, 1, &commands.completionFence(), VK_TRUE, 5000000000ull), VK_SUCCESS);
        CHECK_EQUAL(vkResetCommandBuffer(commands.buffer(), 0), VK_SUCCESS);
        CHECK_EQUAL(vkResetFences(resources.device_, 1, &commands.completionFence()), VK_SUCCESS);
    }
}

void nativeUpload() {
    nativeUploadFormat(VK_FORMAT_R8G8B8A8_UNORM, 1, 1);
    nativeUploadFormat(VK_FORMAT_R16G16B16A16_UNORM, 2, 1);
    nativeUploadFormat(VK_FORMAT_R16G16B16A16_UNORM, 2, 2);
}

void nativeSpatialUpload() {
    for (const auto size : {std::array<uint32_t, 2>{9, 5}, {1, 9}, {9, 1}}) {
        nativeUploadFormat(VK_FORMAT_R8G8B8A8_UNORM, 1, 1, size[0], size[1], true);
        nativeUploadFormat(VK_FORMAT_R16G16B16A16_UNORM, 2, 1, size[0], size[1], true);
        nativeUploadFormat(VK_FORMAT_R16G16B16A16_UNORM, 2, 2, size[0], size[1], true);
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"Native staging and image allocations", nativeAllocation},
        {"Native upload and mipmap readback", nativeUpload},
        {"Native spatial and one-dimensional mipmap readback", nativeSpatialUpload},
        {"Native command, fence and semaphore reuse", nativeCommandReuse},
        {"Native normalized and floating-point framebuffer formats", nativeFramebufferFormats},
    });
}
