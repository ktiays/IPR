//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/VulkanTestSupport.h"
#include "Vulkan/PixelFormat.h"
#include <cstdio>
#include <string>

using namespace ipr;
using namespace ipr::vulkan;
using iprtest::requireNoValidationIssues;
using iprtest::sharedDevice;

namespace {

void testDeviceReportsCapabilities() {
    Device &device = sharedDevice();
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(device.physicalDevice(), &properties);
    std::printf(
        "device: %s (validation=%d)\n",
        properties.deviceName,
        device.enablesValidation() ? 1 : 0
    );
    CHECK(device.instance() != VK_NULL_HANDLE);
    CHECK(device.physicalDevice() != VK_NULL_HANDLE);
    CHECK(device.device() != VK_NULL_HANDLE);
    CHECK(device.queue() != VK_NULL_HANDLE);
    const DeviceCapabilities &capabilities = device.capabilities();
    CHECK_GREATER_EQUAL(capabilities.maxTextureDimension2D, 4096u);
    CHECK_GREATER_EQUAL(capabilities.minUniformBufferOffsetAlignment, 1u);
    CHECK_GREATER_EQUAL(capabilities.minStorageBufferOffsetAlignment, 1u);
    CHECK_EQUAL(device.validationIssueCount(), 0u);
}

void testFormatsFollowCapabilities() {
    const DeviceCapabilities &capabilities = sharedDevice().capabilities();
    const VkFormat eightBit = imageFormat(PixelFormat::BGRA8Unorm, capabilities);
    CHECK(eightBit == VK_FORMAT_B8G8R8A8_UNORM || eightBit == VK_FORMAT_R8G8B8A8_UNORM);
    CHECK_EQUAL(imageFormat(PixelFormat::RGBA16Float, capabilities), VK_FORMAT_R16G16B16A16_SFLOAT);
    CHECK_EQUAL(imageFormat(PixelFormat::Invalid, capabilities), VK_FORMAT_UNDEFINED);
    CHECK_EQUAL(corePixelFormat(eightBit), PixelFormat::BGRA8Unorm);
    CHECK_EQUAL(corePixelFormat(VK_FORMAT_R16G16B16A16_SFLOAT), PixelFormat::RGBA16Float);

    // Unsupported formats report VK_FORMAT_UNDEFINED rather than silently substituting.
    DeviceCapabilities empty;
    CHECK_EQUAL(imageFormat(PixelFormat::RGBA16Unorm, empty), VK_FORMAT_UNDEFINED);
    CHECK_EQUAL(imageFormat(PixelFormat::RGBA32Float, empty), VK_FORMAT_UNDEFINED);
}

void testDestinationPrecisionAndTexelBytes() {
    CHECK_EQUAL(destinationPrecision(VK_FORMAT_B8G8R8A8_UNORM), DestinationPrecision::Unorm8);
    CHECK_EQUAL(destinationPrecision(VK_FORMAT_R8G8B8A8_UNORM), DestinationPrecision::Unorm8);
    CHECK_EQUAL(destinationPrecision(VK_FORMAT_R16G16B16A16_UNORM), DestinationPrecision::Unorm16);
    CHECK_EQUAL(destinationPrecision(VK_FORMAT_R16G16B16A16_SFLOAT), DestinationPrecision::Float16);
    CHECK_EQUAL(destinationPrecision(VK_FORMAT_R32G32B32A32_SFLOAT), DestinationPrecision::Float32);

    CHECK_EQUAL(bytesPerPixel(VK_FORMAT_R8_UNORM), 1u);
    CHECK_EQUAL(bytesPerPixel(VK_FORMAT_R16_UNORM), 2u);
    CHECK_EQUAL(bytesPerPixel(VK_FORMAT_B8G8R8A8_UNORM), 4u);
    CHECK_EQUAL(bytesPerPixel(VK_FORMAT_R8G8B8A8_UNORM), 4u);
    CHECK_EQUAL(bytesPerPixel(VK_FORMAT_R16G16B16A16_SFLOAT), 8u);
    CHECK_EQUAL(bytesPerPixel(VK_FORMAT_R32G32B32A32_SFLOAT), 16u);
}

void testSingleChannelUploadAndReadback() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.validationIssueCount();

    Image::Descriptor descriptor;
    descriptor.width = 4;
    descriptor.height = 4;
    descriptor.format = VK_FORMAT_R8_UNORM;
    descriptor.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto mask = Image::create(device, descriptor);
    CHECK(mask != nullptr);
    CHECK_GREATER_EQUAL(mask->allocatedBytes(), 16u);

    uint8_t written[16] = {};
    for (uint8_t index = 0; index < 16; ++index) {
        written[index] = static_cast<uint8_t>(index * 15);
    }
    CHECK(iprtest::writeImageLevel(device, *mask, written, sizeof(written)));
    const auto readback = iprtest::readImageLevel(device, *mask);
    CHECK(readback.has_value());
    CHECK_EQUAL(readback->bytes.size(), 16u);
    for (size_t index = 0; index < 16; ++index) {
        CHECK_EQUAL(readback->bytes[index], written[index]);
    }
    requireNoValidationIssues(baseline);
}

void testFenceGatedRetirementWaitsForSubmission() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.validationIssueCount();

    // When idle with no open command buffer, retirement executes immediately.
    bool idleRetired = false;
    device.retire([&] { idleRetired = true; }, 512);
    CHECK(idleRetired);
    CHECK_EQUAL(device.retiredInFlightBytes(), 0u);

    // While a command buffer is recording, retirement waits until that submission's fence signals.
    VkCommandBuffer cmd = device.beginCommands();
    CHECK(cmd != VK_NULL_HANDLE);
    bool retired = false;
    device.retire([&] { retired = true; }, 1024);
    CHECK_FALSE(retired);

    Device::SubmissionOptions options;
    options.waitForCompletion = true;
    const uint64_t serial = device.submitCommands(cmd, options);
    CHECK_GREATER(serial, 0u);
    CHECK(retired);
    CHECK_EQUAL(device.retiredInFlightBytes(), 0u);
    requireNoValidationIssues(baseline);
}

void testReentrantRetirementInsideCleanupCallback() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.validationIssueCount();

    int outerCount = 0;
    int innerCount = 0;
    int trailingCount = 0;

    VkCommandBuffer cmd = device.beginCommands();
    CHECK(cmd != VK_NULL_HANDLE);
    device.retire([&] { ++outerCount; }, 128);
    device.retire([&] {
        device.retire([&] { ++innerCount; }, 64);
    }, 256);
    device.retire([&] { ++trailingCount; }, 128);

    Device::SubmissionOptions options;
    options.waitForCompletion = true;
    const uint64_t serial = device.submitCommands(cmd, options);
    CHECK_GREATER(serial, 0u);
    CHECK_EQUAL(outerCount, 1);
    CHECK_EQUAL(innerCount, 1);
    CHECK_EQUAL(trailingCount, 1);
    CHECK_EQUAL(device.retiredInFlightBytes(), 0u);
    requireNoValidationIssues(baseline);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"DeviceReportsCapabilities", testDeviceReportsCapabilities},
        {"FormatsFollowCapabilities", testFormatsFollowCapabilities},
        {"DestinationPrecisionAndTexelBytes", testDestinationPrecisionAndTexelBytes},
        {"SingleChannelUploadAndReadback", testSingleChannelUploadAndReadback},
        {"FenceGatedRetirementWaitsForSubmission", testFenceGatedRetirementWaitsForSubmission},
        {"ReentrantRetirementInsideCleanupCallback", testReentrantRetirementInsideCleanupCallback},
    });
}
