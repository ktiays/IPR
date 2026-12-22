//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/WebGPUTestSupport.h"
#include "WebGPU/FrameEncoder.h"
#include "WebGPU/Readback.h"
#include "WebGPU/TexturePool.h"
#include <array>
#include <vector>

using namespace ipr;
using namespace ipr::webgpu;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

/// Keeps the misuse a case provokes on purpose out of the test's output.
class ExpectedMisuse {
public:
    ExpectedMisuse() : sink_([](const Diagnostic &) {}) {}

private:
    ScopedDiagnosticSink sink_;
};

/// A renderer's frame machinery, without the renderer: pool, surfaces and encoder.
struct Fixture {
    Device &device = sharedDevice();
    TexturePool pool{device.device(), device.capabilities()};
    SurfaceTable surfaces;
    FrameEncoder encoder{device, surfaces};

    rendering::SurfaceRef acquire(size_t width, size_t height, PixelFormat format = PixelFormat::BGRA8Unorm, TexturePoolFlags flags = {}) {
        return surfaces.checkOut(pool.acquireTexture(width, height, {format, TextureUsage::RenderTarget}, flags), width, height);
    }

    /// Encodes and submits the recorded frame, then starts the next one.
    void submit() {
        CHECK(encoder.encodeAll("at the test frame's end"));
        encoder.finishFrame();
        CommandBufferHandle commands = encoder.finishCommands();
        if (commands) {
            WGPUCommandBuffer buffer = commands.get();
            wgpuQueueSubmit(device.queue(), 1, &buffer);
        }
        encoder.discard();
    }
};

/// The BGRA texel at (x, y) of a read-back BGRA8 texture.
std::array<uint8_t, 4> bgra(const TextureContents &contents, uint32_t x, uint32_t y) {
    const uint8_t *texel = contents.texel(x, y);
    return {texel[0], texel[1], texel[2], texel[3]};
}

void testClearedDrawFillsTheOutput() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    const rendering::SurfaceRef target = fixture.acquire(100, 30);
    const size_t operation = fixture.encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {1, 0, 0, 1}});
    fixture.encoder.endDraw(operation);
    fixture.encoder.encodeAll("before reading the schedule");
    // The schedule's transition: the output becomes a colour attachment and its old contents go.
    const rendering::FrameSchedule &schedule = fixture.encoder.frame().schedule();
    CHECK_EQUAL(schedule.passes.size(), 1u);
    CHECK_EQUAL(schedule.transitions.size(), 1u);
    CHECK(schedule.transitions[0].after == rendering::ResourceUsage::colorAttachment);
    CHECK_FALSE(schedule.transitions[0].preservesContents);
    fixture.submit();
    const auto contents = iprtest::readTexture(fixture.device, *texture(target));
    CHECK(contents.has_value());
    CHECK(bgra(*contents, 0, 0) == (std::array<uint8_t, 4>{0, 0, 255, 255}));
    CHECK(bgra(*contents, 127, 63) == (std::array<uint8_t, 4>{0, 0, 255, 255}));
    CHECK_EQUAL(fixture.encoder.usageDefectCount(), 0u);
    requireNoDeviceErrors(errors);
}

void testLoadedDrawKeepsThePreviousFrame() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    fixture.encoder.endDraw(fixture.encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 1, 0, 1}}));
    fixture.submit();
    // The second frame loads: a draw that draws nothing leaves the first frame's pixels.
    bool drew = false;
    const size_t operation = fixture.encoder.beginDraw({target, rendering::LoadAction::load, rendering::StoreAction::store, {1, 0, 0, 1}});
    fixture.encoder.addDraw(operation, {}, [&](WGPURenderPassEncoder, const DrawTarget &drawTarget) {
        drew = drawTarget.texture == texture(target) && drawTarget.width == 64 && drawTarget.height == 64;
    });
    fixture.encoder.endDraw(operation);
    CHECK_EQUAL(fixture.encoder.frame().description().drawSteps.size(), 1u);
    fixture.submit();
    CHECK(drew);
    const auto contents = iprtest::readTexture(fixture.device, *texture(target));
    CHECK(contents.has_value());
    CHECK(bgra(*contents, 10, 10) == (std::array<uint8_t, 4>{0, 255, 0, 255}));
    requireNoDeviceErrors(errors);
}

void testOpenDrawIsNotEncoded() {
    Fixture fixture;
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    const size_t first = fixture.encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    fixture.encoder.endDraw(first);
    fixture.encoder.beginDraw({target, rendering::LoadAction::load, rendering::StoreAction::store, {}});
    fixture.encoder.encode();
    // Encoding stops at the first draw operation still open.
    CHECK_EQUAL(fixture.encoder.frame().encodedCount(), 1u);
    unsigned reports = 0;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &) {
            ++reports;
        });
        CHECK_FALSE(fixture.encoder.encodeAll("at the test's end"));
    }
    CHECK_GREATER(reports, 0u);
    CHECK(fixture.encoder.frame().failed());
    fixture.encoder.discard();
}

void testCopiesAndMipmaps() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    // Level 0 of a 4 x 2 mipmapped texture: two columns of 0 and two of 200 in blue; rows alike.
    const rendering::SurfaceRef chain = fixture.acquire(4, 2, PixelFormat::BGRA8Unorm, {.mipmapped = true});
    Texture &chainTexture = *texture(chain);
    CHECK_EQUAL(chainTexture.mipLevelCount(), 3u);
    std::vector<uint8_t> level0;
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint8_t value = x < 2 ? 0 : 200;
            level0.insert(level0.end(), {value, 40, 80, 255});
        }
    }
    WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    destination.texture = chainTexture.texture();
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = 16;
    layout.rowsPerImage = 2;
    const WGPUExtent3D extent = {4, 2, 1};
    wgpuQueueWriteTexture(fixture.device.queue(), &destination, level0.data(), level0.size(), &layout, &extent);

    // A region copy into another texture, then the chain's mipmaps.
    const rendering::SurfaceRef copy = fixture.acquire(64, 64);
    fixture.encoder.appendBlit({
        rendering::BlitStep::copy(chain, 2, 0, 2, 2, copy, 10, 20),
        rendering::BlitStep::generateMipmaps(chain),
    });
    fixture.submit();
    CHECK_EQUAL(fixture.encoder.invalidBlitStepCount(), 0u);
    CHECK_EQUAL(fixture.encoder.failedOperationCount(), 0u);

    const auto copied = iprtest::readTexture(fixture.device, *texture(copy));
    CHECK(copied.has_value());
    CHECK(bgra(*copied, 10, 20) == (std::array<uint8_t, 4>{200, 40, 80, 255}));
    CHECK(bgra(*copied, 11, 21) == (std::array<uint8_t, 4>{200, 40, 80, 255}));
    // Each texel is the mean of the 2 x 2 block above it.
    const auto level1 = iprtest::readTexture(fixture.device, chainTexture, 1);
    CHECK(level1.has_value());
    CHECK_EQUAL(level1->width, 2u);
    CHECK_EQUAL(level1->height, 1u);
    CHECK(bgra(*level1, 0, 0) == (std::array<uint8_t, 4>{0, 40, 80, 255}));
    CHECK(bgra(*level1, 1, 0) == (std::array<uint8_t, 4>{200, 40, 80, 255}));
    const auto level2 = iprtest::readTexture(fixture.device, chainTexture, 2);
    CHECK(level2.has_value());
    CHECK(bgra(*level2, 0, 0) == (std::array<uint8_t, 4>{100, 40, 80, 255}));
    requireNoDeviceErrors(errors);
}

void testInvalidBlitStepsAreNotEncoded() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    const rendering::SurfaceRef source = fixture.acquire(64, 64, PixelFormat::BGRA8Unorm);
    const rendering::SurfaceRef other = fixture.acquire(64, 64, PixelFormat::RGBA16Float);
    fixture.encoder.appendBlit({
        // Outside the source's allocated extent.
        rendering::BlitStep::copy(source, 60, 0, 8, 8, source, 0, 0),
        // Between formats `copyTextureToTexture` cannot copy.
        rendering::BlitStep::copy(source, 0, 0, 8, 8, other, 0, 0),
    });
    {
        const ExpectedMisuse expected;
        fixture.submit();
    }
    CHECK_EQUAL(fixture.encoder.invalidBlitStepCount(), 2u);
    requireNoDeviceErrors(errors);
}

void testTransitionsAreValidatedAgainstCreationUsages() {
    Fixture fixture;
    const uint64_t errors = fixture.device.errorCount();
    fixture.encoder.setValidatesUsages(true);
    // A texture created without storage binding, written by a compute dispatch.
    Texture::Descriptor descriptor;
    descriptor.width = 16;
    descriptor.height = 16;
    descriptor.format = WGPUTextureFormat_RGBA16Float;
    descriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
    const rendering::SurfaceRef sampledOnly = fixture.surfaces.surface(Texture::create(fixture.device.device(), descriptor));
    fixture.encoder.addComputeDispatch({}, {sampledOnly}, [](WGPUComputePassEncoder) {});
    // A draw that samples its own attachment: WebGPU's usage scopes forbid it.
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    const size_t operation = fixture.encoder.beginDraw({target, rendering::LoadAction::clear, rendering::StoreAction::store, {}});
    fixture.encoder.addDraw(operation, {target}, [](WGPURenderPassEncoder, const DrawTarget &) {});
    fixture.encoder.endDraw(operation);
    {
        const ExpectedMisuse expected;
        fixture.submit();
    }
    CHECK_EQUAL(fixture.encoder.usageDefectCount(), 1u);
    CHECK_EQUAL(fixture.encoder.usageConflictCount(), 1u);
    // The empty bodies bind nothing, so WebGPU itself saw no misuse.
    requireNoDeviceErrors(errors);
}

void testRequiredUsages() {
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::none), WGPUTextureUsage_None);
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::present), WGPUTextureUsage_None);
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::sampled), WGPUTextureUsage_TextureBinding);
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::colorAttachment), WGPUTextureUsage_RenderAttachment);
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::storageWrite), WGPUTextureUsage_StorageBinding);
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::transferSource), WGPUTextureUsage_CopySrc);
    CHECK_EQUAL(requiredTextureUsage(rendering::ResourceUsage::transferDestination), WGPUTextureUsage_CopyDst);
    CHECK_EQUAL(
        requiredTextureUsage(rendering::ResourceUsage::mipmapGeneration),
        WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment
    );
}

} // namespace

int main() {
    return iprtest::runTests({
        {"ClearedDrawFillsTheOutput", testClearedDrawFillsTheOutput},
        {"LoadedDrawKeepsThePreviousFrame", testLoadedDrawKeepsThePreviousFrame},
        {"OpenDrawIsNotEncoded", testOpenDrawIsNotEncoded},
        {"CopiesAndMipmaps", testCopiesAndMipmaps},
        {"InvalidBlitStepsAreNotEncoded", testInvalidBlitStepsAreNotEncoded},
        {"TransitionsAreValidatedAgainstCreationUsages", testTransitionsAreValidatedAgainstCreationUsages},
        {"RequiredUsages", testRequiredUsages},
    });
}
