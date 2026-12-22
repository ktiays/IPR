//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "WebGL/SurfaceTable.h"
#include "WebGL/Texture.h"
#include "WebGL/TexturePool.h"
#include <array>
#include <vector>

using namespace ipr;
using namespace ipr::webgl;
using iprtest::nearRGBA;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

void testTextureCreationUploadAndLeadingLevelsAliasIdentity() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.errorCount();

    Texture::Descriptor descriptor;
    descriptor.width = 16;
    descriptor.height = 16;
    descriptor.format = TextureFormat::RGBA8;
    descriptor.usage = kTextureUsageAll;
    descriptor.mipLevelCount = mipLevelCount(16, 16);
    CHECK_EQUAL(descriptor.mipLevelCount, 5u);

    const auto root = Texture::create(descriptor);
    CHECK(root != nullptr);
    CHECK_EQUAL(root->owner(), root.get());

    // Upload BGRA8 (blue=32, green=128, red=240, alpha=255) -> stored as RGBA8 (240, 128, 32, 255).
    std::vector<uint8_t> bgra(4 * 4 * 4);
    for (size_t i = 0; i < 16; ++i) {
        bgra[i * 4 + 0] = 32;
        bgra[i * 4 + 1] = 128;
        bgra[i * 4 + 2] = 240;
        bgra[i * 4 + 3] = 255;
    }
    root->uploadBGRA8(2, 3, 4, 4, bgra.data());
    const auto read = readTexture(device, *root, 0);
    CHECK(read.has_value());
    CHECK(nearRGBA(*read, 2, 3, {240, 128, 32, 255}, 0));
    CHECK(nearRGBA(*read, 5, 6, {240, 128, 32, 255}, 0));
    CHECK(nearRGBA(*read, 0, 0, {0, 0, 0, 0}, 0));

    // Leading-levels view shares GL texture name and Surface resourceIdentity with its owner.
    const auto view = Texture::leadingLevels(root, 3);
    CHECK(view != nullptr);
    CHECK(view.get() != root.get());
    CHECK_EQUAL(view->texture(), root->texture());
    CHECK_EQUAL(view->mipLevelCount(), 3u);
    CHECK_EQUAL(view->owner(), root.get());

    SurfaceTable surfaces;
    const rendering::SurfaceRef rootSurface = surfaces.surface(root);
    const rendering::SurfaceRef viewSurface = surfaces.surface(view);
    CHECK(rootSurface != nullptr);
    CHECK(viewSurface != nullptr);
    CHECK(rootSurface != viewSurface);
    CHECK_EQUAL(rootSurface->resourceIdentity(), viewSurface->resourceIdentity());

    requireNoDeviceErrors(baseline);
}

void testTexturePoolBucketingReusePersistenceAndEviction() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.errorCount();
    TexturePool pool(device.capabilities());

    // 100 x 50 buckets up to 128 x 64.
    auto first = pool.acquireTexture(100, 50, TextureFormat::RGBA8, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
    CHECK(first != nullptr);
    CHECK_EQUAL(first->width(), 128u);
    CHECK_EQUAL(first->height(), 64u);
    const GLuint firstName = first->texture();

    CHECK(pool.releaseTexture(first));
    first.reset();

    auto reused = pool.acquireTexture(120, 60, TextureFormat::RGBA8, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
    CHECK(reused != nullptr);
    CHECK_EQUAL(reused->texture(), firstName);

    // Mipmapped textures use exact dimensions and never alias ordinary pooled textures.
    auto mip = pool.acquireTexture(
        100,
        50,
        TextureFormat::RGBA8,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead,
        {.mipmapped = true}
    );
    CHECK(mip != nullptr);
    CHECK_EQUAL(mip->width(), 100u);
    CHECK_EQUAL(mip->height(), 50u);
    CHECK_GREATER(mip->mipLevelCount(), 1u);
    CHECK(mip->texture() != firstName);

    // Persistent removal and return.
    CHECK(pool.removeTextureForPersistentUse(reused));
    CHECK(pool.returnTextureFromPersistentUse(reused));
    reused.reset();
    pool.releaseTexture(mip);
    mip.reset();

    // Idle textures are protected for the 4-frame working-set window and evicted once unused across it.
    pool.setByteBudget(1);
    uint64_t totalEvicted = 0;
    for (int frame = 0; frame < 4; ++frame) {
        totalEvicted += pool.endFrame(0).evictedTextures;
    }
    CHECK_GREATER(totalEvicted, 0u);
    CHECK_EQUAL(pool.totalCachedTextures(), 0u);

    requireNoDeviceErrors(baseline);
}

void testRepeatedTextureUploadAfterSwitchingActiveTextureUnit() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.errorCount();

    Texture::Descriptor descriptor;
    descriptor.width = 8;
    descriptor.height = 8;
    descriptor.format = TextureFormat::RGBA8;
    descriptor.usage = kTextureUsageAll;
    const auto first = Texture::create(descriptor);
    const auto second = Texture::create(descriptor);
    CHECK(first != nullptr);
    CHECK(second != nullptr);

    const std::vector<uint8_t> red(8 * 8 * 4, 0);
    std::vector<uint8_t> green(8 * 8 * 4, 0);
    std::vector<uint8_t> blue(8 * 8 * 4, 0);
    for (size_t i = 0; i < 64; ++i) {
        green[i * 4 + 1] = 255;
        green[i * 4 + 3] = 255;
        blue[i * 4 + 2] = 255;
        blue[i * 4 + 3] = 255;
    }

    first->upload(0, 0, 0, 8, 8, red.data());
    second->upload(0, 0, 0, 8, 8, green.data());
    // Upload to `first` once so `first` stays cached on the upload unit, then bind `second` on unit 0 so
    // `GL_ACTIVE_TEXTURE` moves away from the upload unit.
    first->upload(0, 0, 0, 8, 8, red.data());
    second->bindForSampling(0);
    // A second upload into `first` must still target `first`, never whatever is bound to unit 0.
    first->upload(0, 0, 0, 8, 8, blue.data());

    const auto readFirst = readTexture(device, *first, 0);
    const auto readSecond = readTexture(device, *second, 0);
    CHECK(readFirst.has_value());
    CHECK(readSecond.has_value());
    CHECK(nearRGBA(*readFirst, 4, 4, {0, 0, 255, 255}, 0));
    CHECK(nearRGBA(*readSecond, 4, 4, {0, 255, 0, 255}, 0));

    requireNoDeviceErrors(baseline);
}

void testPersistentSurfaceReturnDoesNotChainSurfaces() {
    Device &device = sharedDevice();
    const uint64_t baseline = device.errorCount();
    TexturePool pool(device.capabilities());
    SurfaceTable table;

    for (int iteration = 0; iteration < 5000; ++iteration) {
        rendering::SurfaceRef surface = table.checkOut(
            pool.acquireTexture(64, 64, TextureFormat::RGBA8, TextureUsage::RenderTarget | TextureUsage::ShaderRead),
            64,
            64
        );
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

    requireNoDeviceErrors(baseline);
}

} // namespace

namespace iprtest {

void registerTextureAndPoolTests(std::vector<NamedSuiteCase> &cases) {
    cases.push_back({"TextureAndPool", "TextureCreationUploadAndLeadingLevelsAliasIdentity", testTextureCreationUploadAndLeadingLevelsAliasIdentity});
    cases.push_back({"TextureAndPool", "TexturePoolBucketingReusePersistenceAndEviction", testTexturePoolBucketingReusePersistenceAndEviction});
    cases.push_back({"TextureAndPool", "RepeatedTextureUploadAfterSwitchingActiveTextureUnit", testRepeatedTextureUploadAfterSwitchingActiveTextureUnit});
    cases.push_back({"TextureAndPool", "PersistentSurfaceReturnDoesNotChainSurfaces", testPersistentSurfaceReturnDoesNotChainSurfaces});
}

} // namespace iprtest
