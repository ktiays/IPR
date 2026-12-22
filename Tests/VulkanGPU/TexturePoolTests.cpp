//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/VulkanTestSupport.h"
#include "Vulkan/PixelFormat.h"
#include "Vulkan/SurfaceTable.h"
#include "Vulkan/TexturePool.h"

using namespace ipr;
using namespace ipr::vulkan;
using iprtest::requireNoValidationIssues;
using iprtest::sharedDevice;

namespace {

void testPooledImagesShareSampledAndRenderTargetClass() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.validationIssueCount();
    TexturePool pool(device);
    const auto first = pool.acquireTexture(100, 30, {PixelFormat::BGRA8Unorm, TextureUsage::ShaderRead});
    CHECK(first != nullptr);
    CHECK_EQUAL(first->width(), 128u);
    CHECK_EQUAL(first->height(), 64u);
    const VkImageUsageFlags baseMask = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    CHECK((first->usage() & baseMask) == baseMask);
    CHECK((first->usage() & VK_IMAGE_USAGE_STORAGE_BIT) == 0);

    CHECK(pool.releaseTexture(first));
    const auto reused = pool.acquireTexture(120, 60, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    CHECK(reused == first);

    const auto storage = pool.acquireTexture(100, 30, {PixelFormat::RGBA16Float, TextureUsage::ShaderWrite});
    CHECK(storage != nullptr);
    CHECK((storage->usage() & VK_IMAGE_USAGE_STORAGE_BIT) != 0);
    requireNoValidationIssues(baseline);
}

void testMissingFormatsReportOnceAndReturnNull() {
    Device &device = sharedDevice();
    TexturePool pool(device);
    unsigned reports = 0;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &diagnostic) {
            if (diagnostic.level == DiagnosticLevel::Error) {
                ++reports;
            }
        });
        CHECK(pool.acquireTexture(64, 64, {PixelFormat::Invalid, TextureUsage::ShaderRead}) == nullptr);
        CHECK(pool.acquireTexture(64, 64, {PixelFormat::Invalid, TextureUsage::ShaderRead}) == nullptr);
        CHECK(pool.acquireTexture(64, 64, VK_FORMAT_UNDEFINED, TextureUsage::ShaderWrite) == nullptr);
    }
    CHECK_EQUAL(reports, 2u);
}

void testMipmappedImagesHaveExactExtentAndFullChain() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.validationIssueCount();
    TexturePool pool(device);
    const auto chain = pool.acquireTexture(
        100,
        30,
        {PixelFormat::RGBA16Float, TextureUsage::ShaderRead},
        {.mipmapped = true}
    );
    CHECK(chain != nullptr);
    CHECK_EQUAL(chain->width(), 100u);
    CHECK_EQUAL(chain->height(), 30u);
    CHECK_EQUAL(chain->mipLevelCount(), 7u);
    CHECK(chain->mipView(0) != VK_NULL_HANDLE);
    CHECK(chain->mipView(6) != VK_NULL_HANDLE);

    const auto subset = Image::leadingLevels(chain, 3);
    CHECK(subset != nullptr);
    CHECK_EQUAL(subset->mipLevelCount(), 3u);
    CHECK(subset->root() == chain->root());
    requireNoValidationIssues(baseline);
}

void testPersistentUseLeavesAndReturnsToPool() {
    Device &device = sharedDevice();
    TexturePool pool(device);
    const auto tex = pool.acquireTexture(64, 64, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    CHECK(pool.removeTextureForPersistentUse(tex));
    pool.endFrame();
    const auto second = pool.acquireTexture(64, 64, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    CHECK(second != tex);
    CHECK(pool.releaseTexture(second));
    CHECK(pool.returnTextureFromPersistentUse(tex));
    pool.endFrame();
    CHECK_EQUAL(pool.totalCachedTextures(), 2u);
}

void testSurfacesDescribeImagesAndAliasLeadingLevels() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.validationIssueCount();
    TexturePool pool(device);
    SurfaceTable table;
    const auto img = pool.acquireTexture(100, 30, {PixelFormat::BGRA8Unorm, TextureUsage::RenderTarget});
    const rendering::SurfaceRef surface = table.checkOut(img, 100, 30);
    const rendering::SurfaceDescription &desc = surface->description();
    CHECK_EQUAL(desc.requestedWidth, 100u);
    CHECK_EQUAL(desc.requestedHeight, 30u);
    CHECK_EQUAL(desc.allocatedWidth, 128u);
    CHECK_EQUAL(desc.allocatedHeight, 64u);
    CHECK_EQUAL(desc.format, PixelFormat::BGRA8Unorm);
    CHECK(desc.lifetime == rendering::SurfaceLifetime::frame);
    CHECK(table.surface(img) == surface);
    CHECK(surface->resourceIdentity() == img->root());
    CHECK(vulkan::image(surface) == img.get());

    table.setLifetime(img.get(), rendering::SurfaceLifetime::persistent);
    CHECK(surface->description().lifetime == rendering::SurfaceLifetime::persistent);
    CHECK_EQUAL(table.endFrame(), 0u);
    requireNoValidationIssues(baseline);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"PooledImagesShareSampledAndRenderTargetClass", testPooledImagesShareSampledAndRenderTargetClass},
        {"MissingFormatsReportOnceAndReturnNull", testMissingFormatsReportOnceAndReturnNull},
        {"MipmappedImagesHaveExactExtentAndFullChain", testMipmappedImagesHaveExactExtentAndFullChain},
        {"PersistentUseLeavesAndReturnsToPool", testPersistentUseLeavesAndReturnsToPool},
        {"SurfacesDescribeImagesAndAliasLeadingLevels", testSurfacesDescribeImagesAndAliasLeadingLevels},
    });
}
