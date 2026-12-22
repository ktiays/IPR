//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Support/VulkanTestSupport.h"
#include "Vulkan/DescriptorArena.h"
#include "Vulkan/FrameEncoder.h"
#include "Vulkan/TexturePool.h"
#include <array>
#include <vector>

using namespace ipr;
using namespace ipr::vulkan;
using iprtest::requireNoValidationIssues;
using iprtest::sharedDevice;

namespace {

class ExpectedMisuse {
public:
    ExpectedMisuse() : sink_([](const Diagnostic &) {}) {}

private:
    ScopedDiagnosticSink sink_;
};

struct Fixture {
    Device &device = sharedDevice();
    TexturePool pool{device};
    SurfaceTable surfaces;
    DescriptorArena descriptors{device};
    FrameEncoder encoder{device, surfaces, descriptors};

    rendering::SurfaceRef acquire(
        size_t width,
        size_t height,
        PixelFormat format = PixelFormat::BGRA8Unorm,
        TexturePoolFlags flags = {}
    ) {
        return surfaces.checkOut(
            pool.acquireTexture(width, height, {format, TextureUsage::RenderTarget}, flags),
            width,
            height
        );
    }

    void submit() {
        CHECK(encoder.encodeAll("at the test frame's end"));
        encoder.finishFrame(false);
        VkCommandBuffer cmd = encoder.takeCommandBuffer();
        if (cmd != VK_NULL_HANDLE) {
            Device::SubmissionOptions options;
            options.waitForCompletion = true;
            CHECK_GREATER(device.submitCommands(cmd, options), 0u);
        }
        descriptors.endFrame();
        encoder.discard();
    }
};

void testClearedDrawFillsTheOutput() {
    Fixture fixture;
    const uint64_t baseline = fixture.device.validationIssueCount();
    const rendering::SurfaceRef target = fixture.acquire(100, 30);
    const size_t operation = fixture.encoder.beginDraw({
        target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {1, 0, 0, 1},
    });
    fixture.encoder.endDraw(operation);
    fixture.encoder.encodeAll("before reading the schedule");

    const rendering::FrameSchedule &schedule = fixture.encoder.frame().schedule();
    CHECK_EQUAL(schedule.passes.size(), 1u);
    CHECK_EQUAL(schedule.transitions.size(), 1u);
    CHECK(schedule.transitions[0].after == rendering::ResourceUsage::colorAttachment);
    CHECK_FALSE(schedule.transitions[0].preservesContents);
    fixture.submit();

    const auto contents = iprtest::readImageLevel(fixture.device, *vulkan::image(target));
    CHECK(contents.has_value());
    CHECK(contents->rgba(0, 0) == (std::array<uint8_t, 4>{255, 0, 0, 255}));
    CHECK(contents->rgba(127, 63) == (std::array<uint8_t, 4>{255, 0, 0, 255}));
    CHECK_EQUAL(fixture.encoder.usageDefectCount(), 0u);
    requireNoValidationIssues(baseline);
}

void testLoadedDrawKeepsThePreviousFrame() {
    Fixture fixture;
    const uint64_t baseline = fixture.device.validationIssueCount();
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    fixture.encoder.endDraw(fixture.encoder.beginDraw({
        target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {0, 1, 0, 1},
    }));
    fixture.submit();

    bool drew = false;
    const size_t operation = fixture.encoder.beginDraw({
        target,
        rendering::LoadAction::load,
        rendering::StoreAction::store,
        {1, 0, 0, 1},
    });
    fixture.encoder.addDraw(operation, {}, [&](VkCommandBuffer, const DrawTarget &drawTarget, AuditRecord *) {
        drew = drawTarget.image == vulkan::image(target) && drawTarget.width == 64 && drawTarget.height == 64;
    });
    fixture.encoder.endDraw(operation);
    CHECK_EQUAL(fixture.encoder.frame().description().drawSteps.size(), 1u);
    fixture.submit();
    CHECK(drew);

    const auto contents = iprtest::readImageLevel(fixture.device, *vulkan::image(target));
    CHECK(contents.has_value());
    CHECK(contents->rgba(10, 10) == (std::array<uint8_t, 4>{0, 255, 0, 255}));
    requireNoValidationIssues(baseline);
}

void testOpenDrawSuspendsEncodingUntilClosed() {
    Fixture fixture;
    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    const size_t first = fixture.encoder.beginDraw({
        target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
    });
    fixture.encoder.endDraw(first);
    fixture.encoder.beginDraw({
        target,
        rendering::LoadAction::load,
        rendering::StoreAction::store,
        {},
    });
    fixture.encoder.encode();
    CHECK_EQUAL(fixture.encoder.frame().encodedCount(), 1u);

    unsigned reports = 0;
    {
        ScopedDiagnosticSink sink([&](const Diagnostic &) { ++reports; });
        CHECK_FALSE(fixture.encoder.encodeAll("at the test's end"));
    }
    CHECK_GREATER(reports, 0u);
    CHECK(fixture.encoder.frame().failed());
    fixture.encoder.discard();
}

void testCopiesAndMipmaps() {
    Fixture fixture;
    const uint64_t baseline = fixture.device.validationIssueCount();
    const rendering::SurfaceRef chain = fixture.acquire(4, 2, PixelFormat::BGRA8Unorm, {.mipmapped = true});
    Image &chainImage = *vulkan::image(chain);
    CHECK_EQUAL(chainImage.mipLevelCount(), 3u);

    const bool bgra = chainImage.format() == VK_FORMAT_B8G8R8A8_UNORM;
    std::vector<uint8_t> level0;
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const uint8_t red = 80;
            const uint8_t green = 40;
            const uint8_t blue = x < 2 ? 0 : 200;
            if (bgra) {
                level0.insert(level0.end(), {blue, green, red, 255});
            } else {
                level0.insert(level0.end(), {red, green, blue, 255});
            }
        }
    }
    CHECK(iprtest::writeImageLevel(fixture.device, chainImage, level0.data(), level0.size(), 0));

    const rendering::SurfaceRef copy = fixture.acquire(64, 64);
    fixture.encoder.appendBlit({
        rendering::BlitStep::copy(chain, 2, 0, 2, 2, copy, 10, 20),
        rendering::BlitStep::generateMipmaps(chain),
    });
    fixture.submit();
    CHECK_EQUAL(fixture.encoder.invalidBlitStepCount(), 0u);
    CHECK_EQUAL(fixture.encoder.failedOperationCount(), 0u);

    const auto copied = iprtest::readImageLevel(fixture.device, *vulkan::image(copy));
    CHECK(copied.has_value());
    CHECK(copied->rgba(10, 20) == (std::array<uint8_t, 4>{80, 40, 200, 255}));
    CHECK(copied->rgba(11, 21) == (std::array<uint8_t, 4>{80, 40, 200, 255}));

    const auto level1 = iprtest::readImageLevel(fixture.device, chainImage, 1);
    CHECK(level1.has_value());
    CHECK_EQUAL(level1->width, 2u);
    CHECK_EQUAL(level1->height, 1u);
    CHECK(level1->rgba(0, 0) == (std::array<uint8_t, 4>{80, 40, 0, 255}));
    CHECK(level1->rgba(1, 0) == (std::array<uint8_t, 4>{80, 40, 200, 255}));

    const auto level2 = iprtest::readImageLevel(fixture.device, chainImage, 2);
    CHECK(level2.has_value());
    CHECK(level2->rgba(0, 0) == (std::array<uint8_t, 4>{80, 40, 100, 255}));
    requireNoValidationIssues(baseline);
}

void testInvalidBlitStepsAreNotEncoded() {
    Fixture fixture;
    const uint64_t baseline = fixture.device.validationIssueCount();
    const rendering::SurfaceRef source = fixture.acquire(64, 64, PixelFormat::BGRA8Unorm);
    const rendering::SurfaceRef other = fixture.acquire(64, 64, PixelFormat::RGBA16Float);
    fixture.encoder.appendBlit({
        rendering::BlitStep::copy(source, 60, 0, 8, 8, source, 0, 0),
        rendering::BlitStep::copy(source, 0, 0, 8, 8, other, 0, 0),
    });
    {
        const ExpectedMisuse expected;
        fixture.submit();
    }
    CHECK_EQUAL(fixture.encoder.invalidBlitStepCount(), 2u);
    requireNoValidationIssues(baseline);
}

void testTransitionsAreValidatedAgainstCreationUsages() {
    Fixture fixture;
    const uint64_t baseline = fixture.device.validationIssueCount();
    fixture.encoder.setValidatesUsages(true);

    Image::Descriptor descriptor;
    descriptor.width = 16;
    descriptor.height = 16;
    descriptor.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    descriptor.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    const rendering::SurfaceRef sampledOnly = fixture.surfaces.surface(Image::create(fixture.device, descriptor));
    fixture.encoder.addComputeDispatch({}, {sampledOnly}, [](VkCommandBuffer, AuditRecord *) {});

    const rendering::SurfaceRef target = fixture.acquire(64, 64);
    const size_t operation = fixture.encoder.beginDraw({
        target,
        rendering::LoadAction::clear,
        rendering::StoreAction::store,
        {},
    });
    fixture.encoder.addDraw(operation, {target}, [](VkCommandBuffer, const DrawTarget &, AuditRecord *) {});
    fixture.encoder.endDraw(operation);
    {
        const ExpectedMisuse expected;
        fixture.submit();
    }
    CHECK_EQUAL(fixture.encoder.usageDefectCount(), 1u);
    CHECK_EQUAL(fixture.encoder.usageConflictCount(), 1u);
    requireNoValidationIssues(baseline);
}

void testRequiredImageUsages() {
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::none), 0u);
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::present), 0u);
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::sampled), VK_IMAGE_USAGE_SAMPLED_BIT);
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::colorAttachment), VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::storageWrite), VK_IMAGE_USAGE_STORAGE_BIT);
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::transferSource), VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    CHECK_EQUAL(requiredImageUsage(rendering::ResourceUsage::transferDestination), VK_IMAGE_USAGE_TRANSFER_DST_BIT);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"ClearedDrawFillsTheOutput", testClearedDrawFillsTheOutput},
        {"LoadedDrawKeepsThePreviousFrame", testLoadedDrawKeepsThePreviousFrame},
        {"OpenDrawSuspendsEncodingUntilClosed", testOpenDrawSuspendsEncodingUntilClosed},
        {"CopiesAndMipmaps", testCopiesAndMipmaps},
        {"InvalidBlitStepsAreNotEncoded", testInvalidBlitStepsAreNotEncoded},
        {"TransitionsAreValidatedAgainstCreationUsages", testTransitionsAreValidatedAgainstCreationUsages},
        {"RequiredImageUsages", testRequiredImageUsages},
    });
}
