//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/WebGPUTestSupport.h"
#include "WebGPU/SurfaceTable.h"
#include "WebGPU/TexturePool.h"

using namespace ipr;
using namespace ipr::webgpu;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

constexpr WGPUTextureUsage kSampledAndRendered =
    WGPUTextureUsage_CopySrc | WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;

void testPooledTexturesCarryEveryUsageOfTheirClass() {
    Device &device = sharedDevice();
    const uint64_t errors = device.errorCount();
    TexturePool pool(device.device(), device.capabilities());
    const auto texture = pool.acquireTexture(100, 30, {PixelFormat::BGRA8Unorm, TextureUsage::ShaderRead});
    CHECK(texture != nullptr);
    // The pool's 64-texel grid.
    CHECK_EQUAL(texture->width(), 128u);
    CHECK_EQUAL(texture->height(), 64u);
    CHECK_EQUAL(texture->format(), WGPUTextureFormat_BGRA8Unorm);
    CHECK_EQUAL(texture->usage(), kSampledAndRendered);
    CHECK_EQUAL(texture->allocatedBytes(), 128u * 64u * 4u);
    // Sampled and render-target requests share a class, as on Metal.
    CHECK(pool.releaseTexture(texture));
    const auto rendered = pool.acquireTexture(120, 60, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    CHECK(rendered == texture);
    // A shader-write request keeps its own class and adds storage binding.
    const auto written = pool.acquireTexture(100, 30, {PixelFormat::RGBA16Float, TextureUsage::ShaderWrite});
    CHECK(written != nullptr);
    CHECK_EQUAL(written->usage(), kSampledAndRendered | WGPUTextureUsage_StorageBinding);
    requireNoDeviceErrors(errors);
}

void testColorSamplingUsesBestFitAndHonorsExactSize() {
    Device &device = sharedDevice();
    TexturePool pool(device.device(), device.capabilities());
    const TextureDescriptor descriptor{PixelFormat::BGRA8Unorm, TextureUsage::ShaderRead};
    const auto large = pool.acquireTexture(244, 120, descriptor);
    CHECK(large && large->width() == 256 && large->height() == 128 && pool.releaseTexture(large));
    // Best-fit reuses 256x128 for 180x120 (bucket 192x128, area ratio 4/3 <= 9/4) without reallocating.
    const auto reused = pool.acquireTexture(180, 120, descriptor);
    CHECK(reused == large);
    CHECK(pool.releaseTexture(reused));
    // exactSize opts out of best-fit substitution when exact bucket dimensions are required.
    const auto exact = pool.acquireTexture(180, 120, descriptor, {.exactSize = true});
    CHECK(exact && exact != large && exact->width() == 192 && exact->height() == 128);
    CHECK(pool.releaseTexture(exact));
    CHECK(pool.acquireTexture(181, 122, descriptor, {.exactSize = true}) == exact);
}

void testExactSizeFlagPreventsBestFitSubstitution() {
    Device &device = sharedDevice();
    const uint64_t errors = device.errorCount();
    TexturePool pool(device.device(), device.capabilities());
    const TextureDescriptor descriptor{PixelFormat::RGBA16Float, TextureUsage::RenderTarget | TextureUsage::ShaderRead};
    const auto larger = pool.acquireTexture(256, 128, descriptor);
    CHECK(larger != nullptr);
    CHECK(pool.releaseTexture(larger));
    // Without exactSize, best-fit substitutes 256x128 (area 32768) for 192x128 (area 24576, 4/3 <= 3/2).
    const auto exact = pool.acquireTexture(192, 128, descriptor, {.exactSize = true});
    CHECK(exact != nullptr);
    CHECK(exact != larger);
    CHECK_EQUAL(exact->width(), 192u);
    CHECK_EQUAL(exact->height(), 128u);
    CHECK(pool.releaseTexture(exact));
    CHECK(pool.acquireTexture(192, 128, descriptor, {.exactSize = true}) == exact);
    requireNoDeviceErrors(errors);
}

void testMissingFormatsAndUsagesFail() {
    Device &device = sharedDevice();
    DeviceCapabilities capabilities = device.capabilities();
    capabilities.unorm16Formats = false;
    TexturePool pool(device.device(), capabilities);
    unsigned reports = 0;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &diagnostic) {
            reports += diagnostic.level == DiagnosticLevel::Error ? 1 : 0;
        });
        CHECK(pool.acquireTexture(64, 64, {PixelFormat::RGBA16Unorm, TextureUsage::ShaderRead}) == nullptr);
        CHECK(pool.acquireTexture(64, 64, {PixelFormat::RGBA16Unorm, TextureUsage::ShaderRead}) == nullptr);
        // 16-bit normalized formats are never storage textures.
        CHECK(pool.acquireTexture(64, 64, WGPUTextureFormat_RGBA16Unorm, TextureUsage::ShaderWrite) == nullptr);
    }
    // Reported once per condition.
    CHECK_EQUAL(reports, 2u);
}

void testMipmappedTexturesHaveExactSizeAndFullChain() {
    Device &device = sharedDevice();
    const uint64_t errors = device.errorCount();
    TexturePool pool(device.device(), device.capabilities());
    const auto texture = pool.acquireTexture(100, 30, {PixelFormat::RGBA16Float, TextureUsage::ShaderRead}, {.mipmapped = true});
    CHECK(texture != nullptr);
    CHECK_EQUAL(texture->width(), 100u);
    CHECK_EQUAL(texture->height(), 30u);
    CHECK_EQUAL(texture->mipLevelCount(), 7u);
    CHECK((texture->usage() & kSampledAndRendered) == kSampledAndRendered);
    CHECK(texture->levelView(6) != nullptr);
    CHECK(texture->levelView(7) == nullptr);
    requireNoDeviceErrors(errors);
}

void testPersistentUseLeavesThePool() {
    Device &device = sharedDevice();
    TexturePool pool(device.device(), device.capabilities());
    const auto texture = pool.acquireTexture(64, 64, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    CHECK(pool.removeTextureForPersistentUse(texture));
    pool.endFrame();
    CHECK(pool.acquireTexture(64, 64, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget}) != texture);
    CHECK(pool.returnTextureFromPersistentUse(texture));
    pool.endFrame();
    CHECK_EQUAL(pool.totalCachedTextures(), 2u);
}

void testSurfacesDescribeTheirTextures() {
    Device &device = sharedDevice();
    TexturePool pool(device.device(), device.capabilities());
    SurfaceTable table;
    const auto texture = pool.acquireTexture(100, 30, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    const rendering::SurfaceRef surface = table.checkOut(texture, 100, 30);
    const rendering::SurfaceDescription &description = surface->description();
    CHECK_EQUAL(description.requestedWidth, 100u);
    CHECK_EQUAL(description.requestedHeight, 30u);
    // Core's texture-coordinate arithmetic reads the allocated extent.
    CHECK_EQUAL(description.allocatedWidth, 128u);
    CHECK_EQUAL(description.allocatedHeight, 64u);
    CHECK_EQUAL(description.format, PixelFormat::BGRA8Unorm);
    CHECK_EQUAL(description.backendFormat, static_cast<uint64_t>(WGPUTextureFormat_BGRA8Unorm));
    CHECK(description.usage == (TextureUsage::ShaderRead | TextureUsage::RenderTarget));
    CHECK(description.lifetime == rendering::SurfaceLifetime::frame);
    // One surface per texture while it is referenced; its resource identity is the texture.
    CHECK(table.surface(texture) == surface);
    CHECK(surface->resourceIdentity() == texture.get());
    CHECK(webgpu::texture(surface) == texture.get());
    table.setLifetime(texture.get(), rendering::SurfaceLifetime::persistent);
    CHECK(surface->description().lifetime == rendering::SurfaceLifetime::persistent);
    // A texture someone else created (a surface's current texture) is an external surface of its own
    // extent. Wrap each native texture once: two wrappers would be two resource identities.
    WGPUTextureDescriptor native = WGPU_TEXTURE_DESCRIPTOR_INIT;
    native.usage = WGPUTextureUsage_RenderAttachment;
    native.size = {300, 200, 1};
    native.format = WGPUTextureFormat_BGRA8Unorm;
    TextureHandle created(wgpuDeviceCreateTexture(device.device(), &native));
    const auto wrapped = Texture::wrap(created.get());
    const rendering::SurfaceRef external = table.surface(wrapped);
    CHECK(external->description().lifetime == rendering::SurfaceLifetime::external);
    CHECK_EQUAL(external->description().requestedWidth, 300u);
    CHECK(external->description().usage == TextureUsage::RenderTarget);
    CHECK_EQUAL(table.endFrame(), 0u);
}

void testPersistentSurfaceReturnDoesNotChainSurfaces() {
    Device &device = sharedDevice();
    TexturePool pool(device.device(), device.capabilities());
    SurfaceTable table;
    const TextureDescriptor descriptor{PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget | TextureUsage::ShaderRead};

    // Repeatedly checking out a pooled texture as a Surface, promoting it to persistent use, and returning
    // it via `sharedTexture(surface)` must hand the pool the Texture's own shared_ptr rather than an
    // aliasing reference to the retiring Surface (which would leak Surfaces and recurse in ~Surface()).
    for (int iteration = 0; iteration < 5000; ++iteration) {
        rendering::SurfaceRef surface = table.checkOut(pool.acquireTexture(64, 64, descriptor), 64, 64);
        CHECK(surface != nullptr);
        CHECK(pool.removeTextureForPersistentUse(sharedTexture(surface)));
        table.setLifetime(texture(surface), rendering::SurfaceLifetime::persistent);
        CHECK(pool.returnTextureFromPersistentUse(sharedTexture(surface)));
        table.setLifetime(texture(surface), rendering::SurfaceLifetime::frame);
        surface.reset();
        CHECK_EQUAL(table.endFrame(), 0u);
        CHECK_EQUAL(table.registry().liveCount(), 0u);
    }
    pool.purge();
    CHECK_EQUAL(table.registry().liveCount(), 0u);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"PooledTexturesCarryEveryUsageOfTheirClass", testPooledTexturesCarryEveryUsageOfTheirClass},
        {"ColorSamplingUsesBestFitAndHonorsExactSize", testColorSamplingUsesBestFitAndHonorsExactSize},
        {"ExactSizeFlagPreventsBestFitSubstitution", testExactSizeFlagPreventsBestFitSubstitution},
        {"MissingFormatsAndUsagesFail", testMissingFormatsAndUsagesFail},
        {"MipmappedTexturesHaveExactSizeAndFullChain", testMipmappedTexturesHaveExactSizeAndFullChain},
        {"PersistentUseLeavesThePool", testPersistentUseLeavesThePool},
        {"SurfacesDescribeTheirTextures", testSurfacesDescribeTheirTextures},
        {"PersistentSurfaceReturnDoesNotChainSurfaces", testPersistentSurfaceReturnDoesNotChainSurfaces},
    });
}
