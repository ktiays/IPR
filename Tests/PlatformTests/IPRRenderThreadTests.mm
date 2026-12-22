//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#import "PlatformTests/IPRTestSupport.h"
#include "Diagnostics/Diagnostics.h"
#include "Metal/Filters/FilterRegistry.h"
#include "Metal/LayerRenderer.h"
#include "Metal/RenderThread.h"
#include "Scene/BlurFilter.h"
#include "Scene/LayerOutput.h"
#include "Scene/ShapeLayer.h"

#include <atomic>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

/// An output the render thread draws into; the test reads it once the thread is idle.
class ThreadOutput : public ipr::metal::RenderOutput {
public:
    std::atomic<bool> drawableAvailable{true};
    std::atomic<int> failures{0};
    std::function<void()> beforeDraw;

    void render(ipr::metal::RenderContext &context, const std::function<void(id<MTLTexture>)> &draw) override {
        {
            std::lock_guard lock(mutex_);
            ++attempts_;
        }
        if (beforeDraw) {
            beforeDraw();
        }
        if (failures.load() > 0) {
            --failures;
            throw std::runtime_error("encoding failed");
        }
        if (!drawableAvailable.load()) {
            return;
        }
        auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                             width:(NSUInteger)context.drawablePixelSize.width
                                                                            height:(NSUInteger)context.drawablePixelSize.height
                                                                         mipmapped:NO];
        descriptor.storageMode = MTLStorageModeShared;
        descriptor.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
        id<MTLTexture> texture = [context.device newTextureWithDescriptor:descriptor];
        draw(texture);
        std::lock_guard lock(mutex_);
        texture_ = texture;
        ++frames_;
    }

    size_t attempts() {
        std::lock_guard lock(mutex_);
        return attempts_;
    }

    size_t frames() {
        std::lock_guard lock(mutex_);
        return frames_;
    }

    id<MTLTexture> texture() {
        std::lock_guard lock(mutex_);
        return texture_;
    }

    std::vector<uint8_t> pixels() {
        id<MTLTexture> texture = this->texture();
        std::vector<uint8_t> result(texture.width * texture.height * 4);
        [texture getBytes:result.data()
              bytesPerRow:texture.width * 4
               fromRegion:MTLRegionMake2D(0, 0, texture.width, texture.height)
              mipmapLevel:0];
        return result;
    }

private:
    std::mutex mutex_;
    id<MTLTexture> texture_ = nil;
    size_t attempts_ = 0;
    size_t frames_ = 0;
};

/// A client filter whose type provides no render copy: a render thread cannot receive it.
class CopylessFilter : public ipr::Filter {};

/// A client filter with a render copy whose pass factory does not declare frozen input.
class UnfrozenFilter : public ipr::Filter {
public:
    UnfrozenFilter() = default;

    std::shared_ptr<ipr::Filter> makeCopy() const override { return std::make_shared<UnfrozenFilter>(*this); }

    void copyParameters(const ipr::Filter &) override {}
};

class PassthroughPass : public ipr::metal::FilterPass {
public:
    std::optional<ipr::metal::FilterOutput> apply(const ipr::metal::FilterInputs &inputs, ipr::metal::RenderContext &) override {
        if (!inputs.result) {
            return std::nullopt;
        }
        return ipr::metal::FilterOutput{inputs.result->surface, inputs.result->encoding};
    }
};

std::unique_ptr<ipr::metal::FilterPass> createPassthroughPass(const ipr::Filter &) {
    return std::make_unique<PassthroughPass>();
}

struct Scene {
    std::shared_ptr<ipr::Layer> root;
    std::shared_ptr<ipr::ShapeLayer> shape;
};

Scene makeScene() {
    Scene scene;
    scene.root = std::make_shared<ipr::Layer>();
    scene.root->setBounds({0, 0, 32, 32});
    scene.shape = std::make_shared<ipr::ShapeLayer>();
    scene.shape->setBounds({0, 0, 32, 32});
    scene.shape->setPosition({16, 16});
    ipr::path::Data path;
    path.moveTo({4, 4});
    path.lineTo({24, 4});
    path.lineTo({24, 24});
    path.lineTo({4, 24});
    path.close();
    scene.shape->setPath(path);
    scene.shape->setFillColor({1, 0, 0, 1});
    scene.root->addSublayer(scene.shape);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(1);
    scene.root->setFilters({blur});
    return scene;
}

std::unique_ptr<ipr::metal::RenderThread> makeRenderThread(const std::shared_ptr<ThreadOutput> &output) {
    return std::make_unique<ipr::metal::RenderThread>(MTLCreateSystemDefaultDevice(), [output](ipr::metal::LayerRenderer &renderer) {
        renderer.setOutput(output);
    });
}

std::vector<uint8_t> renderSynchronously(const std::shared_ptr<ipr::Layer> &root) {
    ipr::metal::LayerRenderer renderer(MTLCreateSystemDefaultDevice());
    renderer.setWaitsForCompletion(true);
    auto output = std::make_shared<ThreadOutput>();
    renderer.setOutput(output);
    renderer.setLayer(root);
    renderer.renderIfNeeded();
    return output->pixels();
}

size_t pixelOffset(size_t x, size_t y, size_t width) {
    return (y * width + x) * 4;
}

} // namespace

@interface IPRRenderThreadTests : XCTestCase
@end

@implementation IPRRenderThreadTests

- (void)testFramesMatchTheSynchronousRenderer {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    const auto expected = renderSynchronously(scene.root);
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertTrue(output->pixels() == expected);
    scene.shape->setFillColor({0, 1, 0, 1});
    XCTAssertTrue(thread->needsCommit());
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 2u);
    XCTAssertTrue(output->pixels() == renderSynchronously(scene.root));
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 2u);
}

/// A live output drawn under a scale that changes with every commit is re-captured at a size a
/// fraction of a point different each frame. That is not a change of its content, so every commit
/// draws one frame, not one and a second for the captured size.
- (void)testLiveOutputUnderAChangingScaleDrawsOneFramePerCommit {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto container = std::make_shared<ipr::Layer>();
    container->setBounds({0, 0, 32, 32});
    container->setPosition({16, 16});
    auto source = std::make_shared<ipr::ShapeLayer>();
    source->setBounds({0, 0, 12, 12});
    source->setPosition({8, 8});
    ipr::path::Data path;
    path.moveTo({1, 1});
    path.lineTo({11, 1});
    path.lineTo({11, 11});
    path.close();
    source->setPath(path);
    source->setFillColor({0, 0, 1, 1});
    auto consumer = std::make_shared<ipr::Layer>();
    consumer->setBounds({0, 0, 12, 12});
    consumer->setPosition({22, 22});
    consumer->setContent(std::make_shared<ipr::LayerOutputContent>(
        std::make_shared<ipr::LayerOutput>(source, ipr::LayerOutputUpdateMode::Live)
    ));
    container->addSublayer(source);
    container->addSublayer(consumer);
    scene.root->addSublayer(container);
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    for (size_t commit = 1; commit <= 6; ++commit) {
        const double factor = 1 + 0.0137 * (double)commit;
        container->setTransform(ipr::Transform3D::scale(factor, factor));
        thread->commitIfNeeded();
        thread->waitUntilIdle();
        XCTAssertEqual(output->frames(), 1 + commit, @"commit %zu", commit);
    }
}

- (void)testRapidCommitsAreMergedIntoTheMailbox {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    size_t requests = 0;
    thread->setCommitRequestHandler([&requests] { ++requests; });
    thread->setLayer(scene.root);
    dispatch_semaphore_t release = dispatch_semaphore_create(0);
    thread->perform([release](ipr::metal::LayerRenderer &) {
        dispatch_semaphore_wait(release, DISPATCH_TIME_FOREVER);
    });
    thread->commitIfNeeded();
    scene.shape->setFillColor({0, 1, 0, 1});
    thread->commitIfNeeded();
    scene.shape->setFillColor({0, 0, 1, 1});
    thread->commitIfNeeded();
    XCTAssertGreaterThanOrEqual(thread->mergedCommits(), 1u);
    XCTAssertEqual(requests, 3u);
    dispatch_semaphore_signal(release);
    thread->waitUntilIdle();
    XCTAssertLessThanOrEqual(output->frames(), 2u);
    const auto pixels = output->pixels();
    const size_t center = pixelOffset(14, 14, 32);
    XCTAssertGreaterThan(pixels[center], 200);
    XCTAssertLessThan(pixels[center + 2], 50);
    XCTAssertTrue(pixels == renderSynchronously(scene.root));
}

- (void)testTeardownWaitsForTheFrameBeingEncoded {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    dispatch_semaphore_t entered = dispatch_semaphore_create(0);
    output->beforeDraw = [entered] {
        dispatch_semaphore_signal(entered);
        usleep(100 * 1000);
    };
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    dispatch_semaphore_wait(entered, DISPATCH_TIME_FOREVER);
    thread.reset();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertEqual(output.use_count(), 1);
    scene.shape->setFillColor({0, 1, 0, 1});
}

- (void)testResizeAndRenderScaleReachTheRenderThread {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->texture().width, 32u);
    scene.root->setBounds({0, 0, 48, 40});
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->texture().width, 48u);
    XCTAssertEqual(output->texture().height, 40u);
    thread->perform([](ipr::metal::LayerRenderer &renderer) {
        renderer.setRenderScale(2);
    });
    thread->waitUntilIdle();
    XCTAssertEqual(output->texture().width, 96u);
    XCTAssertEqual(output->texture().height, 80u);
    XCTAssertEqual(output->frames(), 3u);
}

- (void)testSuspendedThreadAppliesCommitsWithoutDrawing {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    thread->setSuspended(true);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    scene.shape->setFillColor({0, 1, 0, 1});
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->attempts(), 0u);
    XCTAssertGreaterThan(thread->appliedCommitVersion(), 0u);
    thread->setSuspended(false);
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertTrue(output->pixels() == renderSynchronously(scene.root));
}

// A host that hides its view may drop the frame being encoded; ending suspension draws again even
// without a new commit.
- (void)testResumingDrawsWithoutANewCommit {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    thread->setSuspended(true);
    thread->waitUntilIdle();
    thread->setSuspended(false);
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 2u);
    XCTAssertTrue(output->pixels() == renderSynchronously(scene.root));
}

- (void)testMissingDrawableKeepsTheCommitUntilWoken {
    IPR_REQUIRE_METAL();
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    output->drawableAvailable = false;
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->attempts(), 1u);
    XCTAssertEqual(output->frames(), 0u);
    scene.shape->setFillColor({0, 1, 0, 1});
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 0u);
    output->drawableAvailable = true;
    thread->waker()();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertTrue(output->pixels() == renderSynchronously(scene.root));
}

- (void)testEncodeFailureIsReportedAndTheFrameRetried {
    IPR_REQUIRE_METAL();
    std::mutex mutex;
    std::vector<std::string> errors;
    ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Error) {
            std::lock_guard lock(mutex);
            errors.emplace_back(diagnostic.message);
        }
    });
    auto scene = makeScene();
    auto output = std::make_shared<ThreadOutput>();
    output->failures = 1;
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 0u);
    {
        std::lock_guard lock(mutex);
        XCTAssertEqual(errors.size(), 1u);
        XCTAssertTrue(!errors.empty() && errors.front().find("encoding failed") != std::string::npos);
    }
    thread->wake();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertTrue(output->pixels() == renderSynchronously(scene.root));
    thread.reset();
}

- (void)testFilterWithoutRenderCopyIsNotDrawn {
    IPR_REQUIRE_METAL();
    std::mutex mutex;
    std::vector<std::string> errors;
    ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Error) {
            std::lock_guard lock(mutex);
            errors.emplace_back(diagnostic.message);
        }
    });
    auto scene = makeScene();
    scene.root->setFilters({});
    scene.shape->setFilters({std::make_shared<CopylessFilter>()});
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertEqual(output->pixels()[pixelOffset(14, 14, 32) + 3], 0);
    thread.reset();
    std::lock_guard lock(mutex);
    XCTAssertFalse(errors.empty());
}

- (void)testFactoriesWithoutFrozenInputAreNotUsedOnTheRenderThread {
    IPR_REQUIRE_METAL();
    std::mutex mutex;
    std::vector<std::string> misuses;
    ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
        if (diagnostic.level == ipr::DiagnosticLevel::Misuse) {
            std::lock_guard lock(mutex);
            misuses.emplace_back(diagnostic.message);
        }
    });
    auto scene = makeScene();
    scene.root->setFilters({});
    scene.shape->setFilters({std::make_shared<UnfrozenFilter>()});
    auto output = std::make_shared<ThreadOutput>();
    auto thread = makeRenderThread(output);
    static bool registered = false;
    if (!registered) {
        registered = true;
        ipr::metal::registerFilterPassFactory({
            .matches = ipr::metal::matchesFilter<UnfrozenFilter>,
            .create = createPassthroughPass,
            .frozenInput = false,
        });
#if defined(IPR_DEBUG)
        std::lock_guard lock(mutex);
        XCTAssertEqual(misuses.size(), 1u);
#endif
    }
    XCTAssertFalse(ipr::metal::registeredFilterPassFactoriesAcceptFrozenInput());
    const auto synchronous = renderSynchronously(scene.root);
    XCTAssertGreaterThan(synchronous[pixelOffset(14, 14, 32) + 3], 200);
    thread->setLayer(scene.root);
    thread->commitIfNeeded();
    thread->waitUntilIdle();
    XCTAssertEqual(output->frames(), 1u);
    XCTAssertEqual(output->pixels()[pixelOffset(14, 14, 32) + 3], 0);
}

@end
