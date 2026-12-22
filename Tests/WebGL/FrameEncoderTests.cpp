//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/WebGLTestSupport.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Readback.h"
#include "WebGL/TexturePool.h"
#include <array>
#include <vector>

using namespace ipr;
using namespace ipr::webgl;
using iprtest::nearRGBA;
using iprtest::QuietDiagnostics;
using iprtest::requireNoDeviceErrors;
using iprtest::sharedDevice;

namespace {

struct EncoderFixture {
    Device &device = sharedDevice();
    TexturePool pool{device.capabilities()};
    SurfaceTable surfaces;
    FrameEncoder encoder{device, surfaces};

    EncoderFixture() {
        encoder.setValidatesUsages(true);
        encoder.setAuditsDeclarations(true);
    }

    rendering::SurfaceRef acquire(
        size_t width,
        size_t height,
        PixelFormat format = PixelFormat::BGRA8Unorm,
        TexturePoolFlags flags = {}
    ) {
        return surfaces.checkOut(
            pool.acquireTexture(width, height, {format, TextureUsage::RenderTarget | TextureUsage::ShaderRead}, flags),
            width,
            height
        );
    }

    void submit() {
        CHECK(encoder.encodeAll("at the test frame's end"));
        encoder.finishFrame();
        CommandList commands = encoder.finishCommands();
        if (commands) {
            commands.execute();
        }
        encoder.discard();
    }
};

void testClearedDrawAndLoadedDrawAndDontCareStore() {
    EncoderFixture fixture;
    const uint64_t baseline = fixture.device.errorCount();
    const rendering::SurfaceRef target = fixture.acquire(100, 30);

    const size_t op = fixture.encoder.beginDraw(
        {target, rendering::LoadAction::clear, rendering::StoreAction::store, {1, 0, 0, 1}}
    );
    fixture.encoder.endDraw(op);
    fixture.encoder.encodeAll("before reading schedule");
    const rendering::FrameSchedule &schedule = fixture.encoder.frame().schedule();
    CHECK_EQUAL(schedule.passes.size(), 1u);
    CHECK_EQUAL(schedule.transitions.size(), 1u);
    CHECK(schedule.transitions[0].after == rendering::ResourceUsage::colorAttachment);
    CHECK_FALSE(schedule.transitions[0].preservesContents);
    fixture.submit();

    const auto cleared = readTexture(fixture.device, *texture(target));
    CHECK(cleared.has_value());
    CHECK(nearRGBA(*cleared, 0, 0, {255, 0, 0, 255}, 0));
    CHECK(nearRGBA(*cleared, 127, 63, {255, 0, 0, 255}, 0));

    // Loaded draw preserves the previous frame's red pixels.
    bool ranBody = false;
    const size_t loadOp = fixture.encoder.beginDraw(
        {target, rendering::LoadAction::load, rendering::StoreAction::store, {0, 1, 0, 1}}
    );
    fixture.encoder.addDraw(loadOp, {}, [&](StateCache &, const DrawTarget &drawTarget) {
        ranBody = drawTarget.texture == texture(target) && drawTarget.width == 128 && drawTarget.height == 64;
    });
    fixture.encoder.endDraw(loadOp);
    fixture.submit();
    CHECK(ranBody);
    const auto loaded = readTexture(fixture.device, *texture(target));
    CHECK(loaded.has_value());
    CHECK(nearRGBA(*loaded, 10, 10, {255, 0, 0, 255}, 0));

    // StoreAction::dontCare invokes glInvalidateFramebuffer cleanly without GL errors.
    const rendering::SurfaceRef transient = fixture.acquire(64, 64);
    fixture.encoder.endDraw(fixture.encoder.beginDraw(
        {transient, rendering::LoadAction::clear, rendering::StoreAction::dontCare, {0, 0, 1, 1}}
    ));
    fixture.submit();

    CHECK_EQUAL(fixture.encoder.usageDefectCount(), 0u);
    CHECK_EQUAL(fixture.encoder.undeclaredAccessCount(), 0u);
    CHECK_EQUAL(fixture.encoder.uncoveredAccessCount(), 0u);
    requireNoDeviceErrors(baseline);
}

void testOpenDrawStopsEncodeAndFailsEncodeAll() {
    EncoderFixture fixture;
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    fixture.encoder.endDraw(fixture.encoder.beginDraw(
        {target, rendering::LoadAction::clear, rendering::StoreAction::store, {}}
    ));
    fixture.encoder.beginDraw({target, rendering::LoadAction::load, rendering::StoreAction::store, {}});
    fixture.encoder.encode();
    CHECK_EQUAL(fixture.encoder.frame().encodedCount(), 1u);
    unsigned reports = 0;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &) {
            ++reports;
        });
        CHECK_FALSE(fixture.encoder.encodeAll("at test end"));
    }
    CHECK_GREATER(reports, 0u);
    CHECK(fixture.encoder.frame().failed());
    fixture.encoder.discard();
}

void testCopiesAndMipmapsAndDefaultFramebufferPresentationFlip() {
    EncoderFixture fixture;
    const uint64_t baseline = fixture.device.errorCount();

    const rendering::SurfaceRef chain = fixture.acquire(4, 2, PixelFormat::BGRA8Unorm, {.mipmapped = true});
    Texture &chainTexture = *texture(chain);
    CHECK_EQUAL(chainTexture.mipLevelCount(), 3u);
    std::vector<uint8_t> level0;
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint8_t red = x < 2 ? 0 : 200;
            level0.insert(level0.end(), {red, 40, 80, 255});
        }
    }
    chainTexture.upload(0, 0, 0, 4, 2, level0.data());

    const rendering::SurfaceRef copy = fixture.acquire(64, 64);
    fixture.encoder.appendBlit({
        rendering::BlitStep::copy(chain, 2, 0, 2, 2, copy, 10, 20),
        rendering::BlitStep::generateMipmaps(chain),
    });
    fixture.submit();
    CHECK_EQUAL(fixture.encoder.invalidBlitStepCount(), 0u);
    CHECK_EQUAL(fixture.encoder.failedOperationCount(), 0u);

    const auto copied = readTexture(fixture.device, *texture(copy));
    CHECK(copied.has_value());
    CHECK(nearRGBA(*copied, 10, 20, {200, 40, 80, 255}, 0));
    CHECK(nearRGBA(*copied, 11, 21, {200, 40, 80, 255}, 0));

    const auto level1 = readTexture(fixture.device, chainTexture, 1);
    CHECK(level1.has_value());
    CHECK_EQUAL(level1->width, 2u);
    CHECK_EQUAL(level1->height, 1u);
    CHECK(nearRGBA(*level1, 0, 0, {0, 40, 80, 255}, 1));
    CHECK(nearRGBA(*level1, 1, 0, {200, 40, 80, 255}, 1));

    const auto level2 = readTexture(fixture.device, chainTexture, 2);
    CHECK(level2.has_value());
    CHECK(nearRGBA(*level2, 0, 0, {100, 40, 80, 255}, 1));

    // Verify top-left offscreen rows flip onto bottom-up FBO 0 so visual row 0 on canvas is logical row 0.
    Texture::Descriptor offscreenDesc;
    offscreenDesc.width = 128;
    offscreenDesc.height = 128;
    offscreenDesc.format = TextureFormat::RGBA8;
    offscreenDesc.usage = kTextureUsageAll;
    const auto offscreen = Texture::create(offscreenDesc);
    CHECK(offscreen != nullptr);
    std::vector<uint8_t> asymmetric(128 * 128 * 4);
    for (uint32_t y = 0; y < 128; ++y) {
        for (uint32_t x = 0; x < 128; ++x) {
            uint8_t *px = asymmetric.data() + (static_cast<size_t>(y) * 128 + x) * 4;
            if (y < 64) {
                // Top half: red.
                px[0] = 240;
                px[1] = 20;
                px[2] = 30;
                px[3] = 255;
            } else {
                // Bottom half: blue.
                px[0] = 25;
                px[1] = 45;
                px[2] = 230;
                px[3] = 255;
            }
        }
    }
    offscreen->upload(0, 0, 0, 128, 128, asymmetric.data());

    const auto canvasFBO = Texture::defaultFramebuffer(128, 128, TextureFormat::RGBA8);
    const rendering::SurfaceRef offscreenSurface = fixture.surfaces.surface(offscreen);
    const rendering::SurfaceRef canvasSurface = fixture.surfaces.surface(canvasFBO);
    fixture.encoder.appendBlit({
        rendering::BlitStep::copy(offscreenSurface, 0, 0, 128, 128, canvasSurface, 0, 0),
    });
    fixture.submit();

    const auto presented = readDefaultFramebuffer(fixture.device, 128, 128);
    CHECK(presented.has_value());
    CHECK(nearRGBA(*presented, 64, 16, {240, 20, 30, 255}, 1));
    CHECK(nearRGBA(*presented, 64, 112, {25, 45, 230, 255}, 1));

    requireNoDeviceErrors(baseline);
}

void testInvalidBlitsUsageConflictsAndUndeclaredReadsAreDetected() {
    EncoderFixture fixture;
    const uint64_t baseline = fixture.device.errorCount();
    const rendering::SurfaceRef source = fixture.acquire(64, 64, PixelFormat::BGRA8Unorm);
    const rendering::SurfaceRef floatTex = fixture.acquire(64, 64, PixelFormat::RGBA16Float);
    const rendering::SurfaceRef undeclared = fixture.acquire(64, 64, PixelFormat::BGRA8Unorm);

    {
        QuietDiagnostics quiet;
        fixture.encoder.appendBlit({
            // Out of bounds.
            rendering::BlitStep::copy(source, 60, 0, 8, 8, floatTex, 0, 0),
            // Format mismatch.
            rendering::BlitStep::copy(source, 0, 0, 8, 8, floatTex, 0, 0),
            // Self copy within one texture.
            rendering::BlitStep::copy(source, 0, 0, 8, 8, source, 16, 16),
        });
        fixture.submit();
    }
    CHECK_EQUAL(fixture.encoder.invalidBlitStepCount(), 3u);

    // Self-sampling render attachment triggers usageConflictCount; undeclared sampling triggers undeclaredAccessCount.
    {
        QuietDiagnostics quiet;
        const size_t feedbackOp = fixture.encoder.beginDraw(
            {source, rendering::LoadAction::clear, rendering::StoreAction::store, {}}
        );
        fixture.encoder.addDraw(feedbackOp, {source}, [undeclared](StateCache &, const DrawTarget &) {
            texture(undeclared)->bindForSampling(0);
        });
        fixture.encoder.endDraw(feedbackOp);
        fixture.submit();
    }
    CHECK_EQUAL(fixture.encoder.usageConflictCount(), 1u);
    CHECK_EQUAL(fixture.encoder.undeclaredAccessCount(), 1u);
    CHECK_EQUAL(fixture.encoder.uncoveredAccessCount(), 1u);

    requireNoDeviceErrors(baseline);
}

} // namespace

namespace iprtest {

void registerFrameEncoderTests(std::vector<NamedSuiteCase> &cases) {
    cases.push_back({"FrameEncoder", "ClearedDrawAndLoadedDrawAndDontCareStore", testClearedDrawAndLoadedDrawAndDontCareStore});
    cases.push_back({"FrameEncoder", "OpenDrawStopsEncodeAndFailsEncodeAll", testOpenDrawStopsEncodeAndFailsEncodeAll});
    cases.push_back({"FrameEncoder", "CopiesAndMipmapsAndDefaultFramebufferPresentationFlip", testCopiesAndMipmapsAndDefaultFramebufferPresentationFlip});
    cases.push_back({"FrameEncoder", "InvalidBlitsUsageConflictsAndUndeclaredReadsAreDetected", testInvalidBlitsUsageConflictsAndUndeclaredReadsAreDetected});
}

} // namespace iprtest
