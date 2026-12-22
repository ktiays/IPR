//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/WebGPUTestSupport.h"
#include "WebGPU/PixelFormat.h"
#include <cstdio>
#include <string>

using namespace ipr;
using namespace ipr::webgpu;
using iprtest::sharedDevice;

namespace {

void testDeviceReportsCapabilities() {
    Device &device = sharedDevice();
    std::printf("adapter: %s\n", device.adapterDescription().c_str());
    CHECK(device.device() != nullptr);
    CHECK(device.queue() != nullptr);
    CHECK_FALSE(device.isLost());
    const DeviceCapabilities &capabilities = device.capabilities();
    // The requested limit is the adapter's; WebGPU guarantees at least 8192.
    CHECK_GREATER_EQUAL(capabilities.maxTextureDimension2D, 8192u);
    CHECK_GREATER(capabilities.minUniformBufferOffsetAlignment, 0u);
    // A general-form backend.
    CHECK_FALSE(capabilities.supportsImageBlocks());
    CHECK_FALSE(capabilities.supportsProgrammableBlending());
    CHECK_FALSE(capabilities.supportsCornerMaskAttachment());
    CHECK_EQUAL(device.errorCount(), 0u);
}

void testFormatsFollowCapabilities() {
    const DeviceCapabilities &capabilities = sharedDevice().capabilities();
    CHECK_EQUAL(textureFormat(PixelFormat::BGRA8Unorm, capabilities), WGPUTextureFormat_BGRA8Unorm);
    CHECK_EQUAL(textureFormat(PixelFormat::RGBA16Float, capabilities), WGPUTextureFormat_RGBA16Float);
    CHECK_EQUAL(textureFormat(PixelFormat::RGBA32Float, capabilities), WGPUTextureFormat_RGBA32Float);
    CHECK_EQUAL(textureFormat(PixelFormat::Invalid, capabilities), WGPUTextureFormat_Undefined);
    // A missing format is reported as missing, never substituted.
    DeviceCapabilities without = capabilities;
    without.unorm16Formats = false;
    CHECK_EQUAL(textureFormat(PixelFormat::RGBA16Unorm, without), WGPUTextureFormat_Undefined);
    CHECK_EQUAL(textureFormat(PixelFormat::R16Unorm, without), WGPUTextureFormat_Undefined);
    DeviceCapabilities with = capabilities;
    with.unorm16Formats = true;
    CHECK_EQUAL(textureFormat(PixelFormat::RGBA16Unorm, with), WGPUTextureFormat_RGBA16Unorm);
    for (const PixelFormat format :
        {PixelFormat::BGRA8Unorm, PixelFormat::R16Unorm, PixelFormat::R32Float, PixelFormat::RGBA16Unorm, PixelFormat::RGBA16Float,
            PixelFormat::RGBA32Float}) {
        CHECK_EQUAL(corePixelFormat(textureFormat(format, with)), format);
    }
}

void testDestinationFormatsGiveWebGPUIntermediates() {
    // A canvas or surface is bgra8unorm, rgba8unorm or rgba16float: Core's intermediates are BGRA8Unorm
    // or RGBA16Float, never RGBA16Unorm.
    CHECK_EQUAL(intermediatePixelFormat(destinationPrecision(WGPUTextureFormat_BGRA8Unorm)), PixelFormat::BGRA8Unorm);
    CHECK_EQUAL(intermediatePixelFormat(destinationPrecision(WGPUTextureFormat_RGBA8Unorm)), PixelFormat::BGRA8Unorm);
    CHECK_EQUAL(intermediatePixelFormat(destinationPrecision(WGPUTextureFormat_RGBA16Float)), PixelFormat::RGBA16Float);
    CHECK_EQUAL(bytesPerTexel(WGPUTextureFormat_R8Unorm), 1u);
    CHECK_EQUAL(bytesPerTexel(WGPUTextureFormat_BGRA8Unorm), 4u);
    CHECK_EQUAL(bytesPerTexel(WGPUTextureFormat_RGBA16Float), 8u);
    CHECK_EQUAL(bytesPerTexel(WGPUTextureFormat_RGBA32Float), 16u);
}

void testStorageFormats() {
    DeviceCapabilities capabilities = sharedDevice().capabilities();
    CHECK(supportsStorage(WGPUTextureFormat_RGBA16Float, capabilities));
    CHECK(supportsStorage(WGPUTextureFormat_RGBA32Float, capabilities));
    CHECK_FALSE(supportsStorage(WGPUTextureFormat_RGBA16Unorm, capabilities));
    capabilities.bgra8UnormStorage = false;
    CHECK_FALSE(supportsStorage(WGPUTextureFormat_BGRA8Unorm, capabilities));
    capabilities.bgra8UnormStorage = true;
    CHECK(supportsStorage(WGPUTextureFormat_BGRA8Unorm, capabilities));
}

void testBlendableFormatsAndSingleChannelReadback() {
    Device &device = sharedDevice();
    const uint64_t errors = device.errorCount();
    DeviceCapabilities capabilities;
    CHECK(supportsBlending(WGPUTextureFormat_R8Unorm, capabilities));
    CHECK(supportsBlending(WGPUTextureFormat_BGRA8Unorm, capabilities));
    CHECK(supportsBlending(WGPUTextureFormat_RGBA16Float, capabilities));
    CHECK_FALSE(supportsBlending(WGPUTextureFormat_RGBA16Unorm, capabilities));
    CHECK_FALSE(supportsBlending(WGPUTextureFormat_RGBA32Float, capabilities));
    CHECK_FALSE(supportsBlending(WGPUTextureFormat_Undefined, capabilities));
    capabilities.unorm16Formats = true;
    capabilities.float32Blendable = true;
    CHECK(supportsBlending(WGPUTextureFormat_RGBA16Unorm, capabilities));
    CHECK(supportsBlending(WGPUTextureFormat_RGBA32Float, capabilities));
    CHECK_EQUAL(
        supportsBlending(device.device(), WGPUTextureFormat_RGBA32Float),
        device.capabilities().float32Blendable
    );

    // Path shadow masks and the Gaussian lookup table use R8Unorm; `allocatedBytes` and `readTexture`
    // step by its one-byte texel stride.
    Texture::Descriptor descriptor;
    descriptor.width = 4;
    descriptor.height = 4;
    descriptor.format = WGPUTextureFormat_R8Unorm;
    descriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
    descriptor.label = "IPR R8Unorm test";
    auto mask = Texture::create(device.device(), descriptor);
    CHECK(mask != nullptr);
    CHECK_EQUAL(mask->allocatedBytes(), 16u);
    uint8_t written[16] = {};
    for (uint8_t index = 0; index < 16; ++index) {
        written[index] = static_cast<uint8_t>(index * 15);
    }
    WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    destination.texture = mask->texture();
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = 4;
    layout.rowsPerImage = 4;
    const WGPUExtent3D extent = {4, 4, 1};
    wgpuQueueWriteTexture(device.queue(), &destination, written, sizeof(written), &layout, &extent);
    const auto readback = iprtest::readTexture(device, *mask);
    CHECK(readback.has_value());
    CHECK_EQUAL(readback->bytes.size(), 16u);
    for (size_t index = 0; index < 16; ++index) {
        CHECK_EQUAL(readback->bytes[index], written[index]);
    }
    iprtest::requireNoDeviceErrors(errors);
}

void testValidationErrorsBecomeDiagnostics() {
    Device &device = sharedDevice();
    const uint64_t before = device.errorCount();
    std::string reported;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &diagnostic) {
            if (diagnostic.level == DiagnosticLevel::Error) {
                reported = std::string(diagnostic.message);
            }
        });
        // More mipmap levels than a 4 x 4 texture has: a validation error.
        WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
        descriptor.usage = WGPUTextureUsage_TextureBinding;
        descriptor.size = {4, 4, 1};
        descriptor.format = WGPUTextureFormat_BGRA8Unorm;
        descriptor.mipLevelCount = 9;
        TextureHandle texture(wgpuDeviceCreateTexture(device.device(), &descriptor));
        CHECK(iprtest::waitForSubmittedWork(device));
    }
    CHECK_EQUAL(device.errorCount(), before + 1);
    CHECK(reported.find("validation") != std::string::npos);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"DeviceReportsCapabilities", testDeviceReportsCapabilities},
        {"FormatsFollowCapabilities", testFormatsFollowCapabilities},
        {"DestinationFormatsGiveWebGPUIntermediates", testDestinationFormatsGiveWebGPUIntermediates},
        {"StorageFormats", testStorageFormats},
        {"BlendableFormatsAndSingleChannelReadback", testBlendableFormatsAndSingleChannelReadback},
        {"ValidationErrorsBecomeDiagnostics", testValidationErrorsBecomeDiagnostics},
    });
}
