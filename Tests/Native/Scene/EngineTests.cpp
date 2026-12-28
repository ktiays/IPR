//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Layer.h"
#include "Rendering/LayerRenderer.h"
#include "Rendering/RenderContext.h"
#include "Rendering/TexturePoolStorage.h"
#include "Rendering/Projection.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/RasterGeometry.h"
#include "Rendering/RasterCache.h"
#include "Rendering/SDFField.h"
#include "Scene/LayerContent.h"
#include "Scene/Filter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/ColorAddFilter.h"
#include "Scene/ColorBrightnessFilter.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/AlphaSmoothThresholdFilter.h"
#include "Scene/MultiplyColorFilter.h"
#include "Scene/OpacityPairFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Scene/VariableBlurFilter.h"
#include "Scene/SDFLayer.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Rendering/GlassBackgroundRender.h"
#include "Scene/ShapeLayer.h"
#include "Scene/ShapeContent.h"
#include "Scene/ImageContent.h"
#include "Scene/BackdropLayer.h"
#include <numbers>
#include "Path/Path.h"
#include "Rendering/ContentEncoding.h"
#include "Scene/GlassConfiguration.h"
#include "Scene/GlassVisualization.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/FrameMetrics.h"
#include <string>
#include <utility>
#include <vector>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <iostream>
#include <stdexcept>
#include <type_traits>

class TestImageSource : public ipr::ImageSource {
public:
    ipr::Size pixelSize() const override { return {20, 10}; }
    bool complete = false;
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.assign(complete ? width * height * 4 : 1, 255);
        return true;
    }
};

/// A 20 x 10 image whose pixels encode their coordinates: blue is the column, green the row.
class CoordinateImageSource : public ipr::ImageSource {
public:
    ipr::Size pixelSize() const override { return {20, 10}; }
    bool rasterize(size_t width, size_t height, ipr::Size, std::vector<uint8_t> &pixels) const override {
        pixels.assign(width * height * 4, 255);
        for (size_t y = 0; y < height; ++y) {
            for (size_t x = 0; x < width; ++x) {
                pixels[(y * width + x) * 4] = static_cast<uint8_t>(x);
                pixels[(y * width + x) * 4 + 1] = static_cast<uint8_t>(y);
            }
        }
        return true;
    }
};

/// A renderer over the core lifecycle alone: the platform layer decides whether an output exists.
class TestRenderer : public ipr::LayerRenderer {
public:
    unsigned frames = 0;
    unsigned rootChanges = 0;
    unsigned contentChanges = 0;
    bool hasOutput = false;
    std::function<void()> draw;
private:
    void rootLayerDidChange() override { ++rootChanges; }
    void layerDidChange(ipr::Layer &, ipr::LayerChange change) override {
        if (change == ipr::LayerChange::Content) {
            ++contentChanges;
        }
    }
    bool renderFrame() override {
        if (!hasOutput) {
            return false;
        }
        ++frames;
        if (draw) {
            draw();
        }
        return true;
    }
};

#include "Support/TestSupport.h"
using iprtest::require;

static void checkRasterCache() {
    ipr::rendering::RasterCache<int> cache;
    auto first = std::make_shared<ipr::Layer>();
    auto second = std::make_shared<ipr::Layer>();
    auto third = std::make_shared<ipr::Layer>();
    ipr::rendering::RasterCacheKey key{1, {0, 0, 10, 10, true}, 2};
    unsigned retained = 0;
    const auto retain = [&]() {
        ++retained;
        return std::make_shared<int>(42);
    };
    const auto advance = [&]() { cache.beginFrame([](const auto &) { return true; }); };
    const uint64_t halfBudget = cache.budget / 2;
    advance();
    cache.store(first, key, halfBudget, retain);
    require(!cache.find(first, key) && retained == 0 && cache.bytes() == 0,
        "first raster observation leaves ownership with the pool");
    advance();
    cache.store(first, key, halfBudget, retain);
    auto submitted = cache.find(first, key);
    require(submitted && retained == 1 && cache.bytes() == halfBudget,
        "second stable raster observation acquires ownership");
    auto moved = key;
    moved.raster.pixelMinX = 1;
    require(cache.find(first, moved) == submitted, "a raster moved by whole pixels keeps its key");
    auto changed = key;
    changed.raster.phaseX = 0.5;
    require(!cache.find(first, changed), "subpixel alignment participates in the raster key");
    cache.store(second, key, halfBudget, retain);
    cache.store(second, key, halfBudget, retain);
    advance();
    require(cache.find(first, key) != nullptr, "a cache hit refreshes its eviction age");
    cache.store(third, key, halfBudget, retain);
    cache.store(third, key, halfBudget, retain);
    require(cache.find(first, key) && !cache.find(second, key) && cache.find(third, key),
        "budget eviction removes the least recently used raster");
    cache.beginFrame([&](const auto &layer) { return layer == third; });
    require(cache.bytes() == halfBudget && *submitted == 42,
        "tree pruning releases cache ownership without invalidating submitted resources");
    cache.store(third, changed, halfBudget, retain);
    require(cache.bytes() == 0 && !cache.find(third, changed),
        "changed keys discard the old raster and restart observation");
    cache.store(third, changed, halfBudget, []() { return std::shared_ptr<int>(); });
    cache.store(third, changed, halfBudget, retain);
    require(!cache.find(third, changed), "failed ownership transfer restarts stable-frame observation");
    cache.store(third, changed, halfBudget, retain);
    require(cache.find(third, changed) != nullptr, "ownership transfer can recover on later stable frames");
    const auto before = retained;
    cache.store(first, key, cache.budget + 1, retain);
    require(retained == before && cache.bytes() == halfBudget, "oversized rasters never acquire ownership");
    cache.clear();
    require(cache.bytes() == 0 && !cache.find(third, changed), "cache reset releases all owned rasters");
}

static void checkObservers() {
    auto root = std::make_shared<ipr::Layer>();
    auto child = std::make_shared<ipr::Layer>();
    root->addSublayer(child);
    TestRenderer first;
    TestRenderer second;
    first.setLayer(root);
    second.setLayer(root);
    child->setContent(std::make_shared<ipr::LayerContent>());
    require(first.contentChanges == 1 && second.contentChanges == 1, "both renderers receive scene mutations");
    first.setLayer(nullptr);
    child->setContent(nullptr);
    require(first.contentChanges == 1 && second.contentChanges == 2, "detaching one renderer preserves the other subscription");
    first.setLayer(child);
    child->setContent(std::make_shared<ipr::LayerContent>());
    require(first.contentChanges == 2 && second.contentChanges == 3, "nested renderer roots both receive changes");

    ipr::ChangeObservers<> observers;
    int firstOwner = 0;
    int secondOwner = 0;
    int thirdOwner = 0;
    unsigned calls = 0;
    observers.set(&firstOwner, [&] {
        observers.remove(&secondOwner);
        observers.set(&thirdOwner, [&] { ++calls; });
        observers.remove(&firstOwner);
    });
    observers.set(&secondOwner, [&] { calls += 100; });
    observers.notify();
    require(calls == 0, "removal cancels pending delivery and additions wait until the next delivery");
    observers.notify();
    require(calls == 1, "new observers receive subsequent changes");
}

int main() {
    // The observer deliveries counted here are those of a renderer drawing the model; under scene
    // commits they reach the render tree when a frame applies the commit (SceneCommitTests).
#if defined(_MSC_VER)
    _putenv_s("IPR_SCENE_COMMIT", "");
#else
    unsetenv("IPR_SCENE_COMMIT");
#endif
    try {
        checkRasterCache();
        checkObservers();
        {
            using namespace ipr::rendering;
            auto layerOwner = std::make_shared<ipr::Layer>();
            auto &layer = *layerOwner;
            auto blur = std::make_shared<ipr::BlurFilter>();
            blur->setRadius(2);
            layer.setFilters({blur});
            const ProjectionBounds local{ProjectionBoundsKind::Finite, {0, 0, 10, 10}};
            LayerGeometry geometry(local, {ProjectionBoundsKind::Finite, {20, 20, 0, 0}});
            // The Gaussian's domain grows by 3.0 × its radius.
            require(!geometry.applyFiltersAndClip(layer) && geometry.boundingBox().rect == ipr::Rect(-6.0, -6.0, 22.0, 22.0),
                "zero-area content contributes nothing, wherever it lies");
            layer.setClipToBounds(true);
            LayerGeometry clipped(local, {ProjectionBoundsKind::Finite, {-10, -10, 40, 40}});
            clipped.applyFiltersAndClip(layer);
            require(clipped.boundingBox().rect == local.rect, "clipping follows filter growth");
            LayerGeometry empty(ProjectionBounds{}, ProjectionBounds{});
            empty.applyFiltersAndClip(layer);
            require(empty.boundingBox().kind == ProjectionBoundsKind::Empty, "empty geometry is not expanded by filters");

            auto backdropOwner = std::make_shared<ipr::BackdropLayer>();
            auto &backdrop = *backdropOwner;
            backdrop.setFilters({blur});
            LayerGeometry capture(local, {});
            require(!capture.applyFiltersAndClip(backdrop) && capture.boundingBox().rect == local.rect,
                "blur growth within the input margin preserves the backdrop window");
            // Two displacements of 20 grow the domain by 40 against an input margin of 20.
            auto first = std::make_shared<ipr::DisplacementMapFilter>();
            first->setAmount(20);
            auto second = std::make_shared<ipr::DisplacementMapFilter>();
            second->setAmount(20);
            backdrop.setFilters({first, second});
            LayerGeometry croppedCapture(local, {});
            require(croppedCapture.applyFiltersAndClip(backdrop) && croppedCapture.boundingBox().rect == local.rect,
                "backdrop output beyond the input margin is reported and remains cropped");

            ipr::Layer child;
            child.setAnchorPoint({0, 0});
            ipr::Transform3D eye;
            eye.m14 = 1;
            eye.m44 = 0.5;
            child.setTransform(eye);
            LayerGeometry crossing(local, {});
            crossing.includeSublayer(child, {ProjectionBoundsKind::Finite, {-1, -1, 2, 2}});
            require(crossing.boundingBox().kind == ProjectionBoundsKind::Unbounded,
                "a child crossing the eye produces an unbounded parent envelope");
            layer.setFilters({});
            crossing.applyFiltersAndClip(layer);
            require(crossing.boundingBox().rect == local.rect, "clipping bounds an eye-crossing child envelope");
        }
        {
            ipr::Layer layer;
            layer.setBounds({-2, -3, 10, 20});
            layer.setClipToBounds(true);
            ipr::RenderContext context;
            context.renderScale = 2;
            context.mapping = ipr::rendering::ContextMapping::translation({3.25, 4.5});
            context.opacity = 0.25;
            context.clipRect = ipr::Rect(0, 0, 1, 1);
            const auto raster = ipr::rendering::rasterRectForEdges(2, 3, 12, 23, 2, 16384);
            context.configureOffscreen(layer, raster);
            require(context.mapping.offset == ipr::Point{1.25, 1.5} && context.targetSize == ipr::Size{10, 20} &&
                context.drawablePixelSize == ipr::Size{20, 40} && context.opacity == 1,
                "offscreen state preserves integer allocation extent and resets local opacity");
            require(context.clipRect == ipr::Rect(-0.75, -1.5, 10, 20),
                "offscreen isolation replaces the enclosing clip instead of intersecting it");
            ipr::RenderContext inherited = context;
            layer.setBounds({100, 100, 10, 10});
            inherited.clipToLayer(layer);
            require(inherited.clipRect && std::isinf(inherited.clipRect->origin.x) &&
                context.clipRect == ipr::Rect(-0.75, -1.5, 10, 20),
                "disjoint child clipping remains empty and does not change the enclosing context");
            layer.setClipToBounds(false);
            inherited.configureOffscreen(layer, raster);
            require(!inherited.clipRect, "an unclipped offscreen pass restores unbounded clipping");
            layer.setClipToBounds(true);
            layer.setBounds({1e308, 0, 1e307, 1});
            require(ipr::rendering::layerClipBounds(layer, {}).value() == layer.bounds() &&
                std::isinf(ipr::rendering::layerClipBounds(layer, {}, std::nullopt)->origin.x),
                "isolated clipping preserves extreme bounds while inherited clipping keeps its numeric envelope");
        }
        // Portable core value contracts must compile without platform frameworks.
        static_assert(sizeof(ipr::RenderContentKind) == sizeof(uint8_t));
        static_assert(sizeof(ipr::GlassVisualization) == sizeof(intptr_t));
        const auto encoding = ipr::colorEncoding();
        require(encoding.kind == ipr::RenderContentKind::Color && !encoding.empty,
            "color encoding preserves its public representation");
        const auto refraction = ipr::defaultGlassInnerRefraction();
        require(refraction.amount == -12 && refraction.height == 20,
            "portable glass parameters retain the established defaults");

        {
            using ipr::rendering::TexturePoolKey;
            ipr::rendering::TexturePoolStorage<std::shared_ptr<size_t>> pool;
            auto metrics = std::make_shared<ipr::FrameMetrics>();
            pool.setFrameMetrics(metrics);
            auto allocate = [](TexturePoolKey key) { return std::make_shared<size_t>(key.width * key.height * 4); };
            auto bytes = [](const std::shared_ptr<size_t> &resource) { return *resource; };
            const TexturePoolKey request{17, 11, 37, 9};
            const TexturePoolKey allocated{64, 64, 37, 9};   // the 64-pixel allocation grid
            auto first = pool.acquire(request, allocate, bytes);
            auto second = pool.acquire(request, allocate, bytes);
            require(first != second && *first == 16384, "grid-rounded resources remain exclusive while checked out");
            pool.release(allocated, first);
            require(!pool.removeForPersistentUse(allocated, first), "released resources cannot transfer into persistent ownership");
            auto reused = pool.acquire(request, allocate, bytes);
            require(reused == first && metrics->poolHits == 1, "matching free allocation is reused");
            require(pool.removeForPersistentUse(allocated, first), "checked-out resource can leave the pool");
            pool.endFrame();
            require(pool.acquire(request, allocate, bytes) == second, "persistent resource is excluded from frame-end reuse");
            require(metrics->poolAcquisitions == 4 && metrics->poolAllocations == 2 && metrics->poolAllocatedBytes == 32768,
                "common storage preserves allocation and reuse metrics");
            pool.acquire({17, 11, 38, 9}, allocate, bytes);
            pool.acquire({17, 11, 37, 10}, allocate, bytes);
            require(pool.count() == 3, "backend format and usage keys retain separate buckets");
            require(pool.totalBytes(bytes) == 49152, "backend-provided byte sizes are summed without format assumptions");
            auto failed = pool.acquire({65, 11, 37, 9}, [](TexturePoolKey) { return std::shared_ptr<size_t>{}; }, bytes);
            require(!failed && pool.count() == 3, "allocation failures are not cached");
            require(!pool.acquire({0, 11, 37, 9}, allocate, bytes), "empty requests do not allocate");
            for (size_t frame = 0; frame + 1 < decltype(pool)::kFreeLifetimeFrames; ++frame) {
                pool.endFrame();
            }
            require(pool.count() == 3, "resources survive the free lifetime's first three collects");
            pool.endFrame();
            require(pool.count() == 0 && *first == 16384, "idle eviction does not destroy externally retained resources");
            std::weak_ptr<size_t> released;
            {
                auto resource = pool.acquire(request, allocate, bytes);
                released = resource;
            }
            require(!released.expired(), "storage retains allocations after caller references are dropped");
            pool.purge();
            require(released.expired() && pool.count() == 0, "purge releases storage ownership");
            require(ipr::rendering::normalizedTextureDimension(1) == 64 &&
                ipr::rendering::normalizedTextureDimension(64) == 64 &&
                ipr::rendering::normalizedTextureDimension(65) == 128 &&
                ipr::rendering::normalizedTextureDimension(1025) == 1088 &&
                ipr::rendering::normalizedTextureDimension(2049) == 2112,
                "sizes round up to the 64-pixel texture allocation grid");
        }

        {
            using namespace ipr::rendering;
            const auto identity = translation(0, 0);
            const ProjectionBounds rectangle{ProjectionBoundsKind::Finite, {10, 20, -8, -12}};
            auto bounds = projectedBounds(rectangle, identity);
            require(bounds.kind == ProjectionBoundsKind::Finite && bounds.rect == ipr::Rect{2, 8, 8, 12},
                "projected bounds standardize negative extents");
            const ProjectionBounds unbounded{ProjectionBoundsKind::Unbounded, {}};
            require(projectedBounds(unbounded, identity).kind == ProjectionBoundsKind::Unbounded,
                "unbounded input remains unbounded under an invertible projection");
            require(projectedBounds(unbounded, ProjectionMatrix{}).kind == ProjectionBoundsKind::Empty,
                "singular projections reject unbounded input before propagation");
            require(visibleBounds(rectangle, identity, {}).kind == ProjectionBoundsKind::Empty,
                "empty clipping remains distinct from unbounded clipping");
            ProjectionMatrix eye{1, 0, 1, 0, 1, 0, 0, 0, 0.5};
            const ProjectionBounds crossing{ProjectionBoundsKind::Finite, {-1, -1, 2, 2}};
            require(projectedBounds(crossing, eye).kind == ProjectionBoundsKind::Unbounded,
                "bounds crossing the eye remain unbounded before clipping");
            bounds = visibleBounds(crossing, eye, {ProjectionBoundsKind::Finite, {-2, -2, 4, 4}});
            require(bounds.kind == ProjectionBoundsKind::Finite && bounds.rect.origin.x >= -2.000001 &&
                bounds.rect.origin.y >= -2.000001 && maxX(bounds.rect) <= 2.000001 && maxY(bounds.rect) <= 2.000001,
                "homogeneous clipping bounds the eye-crossing allocation");
            auto behind = identity;
            behind[8] = -1;
            require(projectedBounds(rectangle, behind).kind == ProjectionBoundsKind::Empty,
                "geometry behind the eye is not projected");
            ipr::Layer layer;
            layer.setBounds({5, 7, 20, 10});
            layer.setAnchorPoint({0.25, 0.75});
            layer.setPosition({30, 40});
            require(frameForLayer(layer).rect == ipr::Rect{25, 32.5, 20, 10}, "native frame respects its anchor");
            layer.setTransform(ipr::Transform3D::scale(2, 2));
            require(frameForLayer(layer).rect == ipr::Rect{20, 25, 40, 20},
                "native transformed frame includes bounds origin and anchor");
            require(frameForLayer(layer, {}).kind == ProjectionBoundsKind::Empty,
                "platform empty bounds remain empty in a transformed frame");
        }

        ipr::RenderContext originalContext;
        originalContext.targetSize = {0.1, 0.2};
        originalContext.renderScale = 3;
        originalContext.drawablePixelSize = {1, 2};
        originalContext.frameMetrics = std::make_shared<ipr::FrameMetrics>();
        auto passContext = originalContext;
        passContext.mapping = ipr::rendering::ContextMapping::translation({7, 8});
        passContext.clipRect = ipr::Rect{1, 2, 3, 4};
        passContext.opacity = 0.25;
        passContext.frameMetrics->sequence = 9;
        require(originalContext.mapping == ipr::rendering::ContextMapping{} && !originalContext.clipRect && originalContext.opacity == 1,
            "pass geometry is copied independently without platform types");
        require(originalContext.frameMetrics->sequence == 9, "passes share their frame record");
        require(passContext.drawablePixelSize == ipr::Size{1, 2}, "pixel allocation is preserved independently of logical size");
        passContext.clipRect = ipr::Rect{};
        require(passContext.clipRect.has_value(), "empty clipping remains distinct from unbounded clipping");

        auto renderedRoot = std::make_shared<ipr::Layer>();
        auto renderedChild = std::make_shared<ipr::Layer>();
        auto renderedContent = std::make_shared<ipr::LayerContent>();
        renderedChild->setContent(renderedContent);
        renderedRoot->addSublayer(renderedChild);
        unsigned wakeups = 0;
        {
            TestRenderer backend;
            ipr::LayerRenderer &renderer = backend;
            renderer.setRedrawHandler([&]() { ++wakeups; });
            renderer.setNeedsRedraw();
            renderer.renderIfNeeded();
            require(renderer.needsRedraw() && backend.frames == 0, "missing root preserves pending redraw");
            renderer.setLayer(renderedRoot);
            renderer.renderIfNeeded();
            require(renderer.needsRedraw() && backend.frames == 0, "missing output preserves pending redraw");
            backend.hasOutput = true;
            renderer.setNeedsRedraw();
            backend.draw = [&]() {
                if (backend.frames == 1) {
                    renderedContent->didChange();
                }
            };
            renderer.renderIfNeeded();
            require(renderer.needsRedraw() && backend.contentChanges == 1,
                "content changes during rendering reach the backend and remain pending");
            renderer.renderIfNeeded();
            renderer.renderIfNeeded();
            require(!renderer.needsRedraw() && backend.frames == 2, "unchanged scenes remain idle");
            const auto previousWakeups = wakeups;
            renderer.setLayer(renderedRoot);
            renderer.setRenderScale(1);
            require(wakeups == previousWakeups && backend.rootChanges == 1, "equal configuration does not request work");
            renderer.setRenderScale(2);
            require(renderer.renderScale() == 2 && renderer.needsRedraw(), "scale belongs to the common renderer");
            renderer.renderIfNeeded();
            renderer.setLayer(std::make_shared<ipr::Layer>());
            renderer.renderIfNeeded();
            renderedContent->didChange();
            require(!renderer.needsRedraw(), "replaced roots no longer invalidate their former renderer");
            renderer.setLayer(renderedRoot);
        }
        const auto wakeupsAfterDestruction = wakeups;
        renderedContent->didChange();
        require(wakeups == wakeupsAfterDestruction, "renderer destruction detaches its scene callback");

        auto imageSource = std::make_shared<TestImageSource>();
        auto image = std::make_shared<ipr::ImageContent>(imageSource);
        std::vector<uint8_t> pixels;
        require(!image->copyPixels(20, 10, pixels) && pixels.empty(), "short image output is rejected and cleared before retry");
        imageSource->complete = true;
        require(image->copyPixels(20, 10, pixels) && pixels.size() == 800, "valid image input can be retried");
        require(!image->copyPixels(std::numeric_limits<size_t>::max(), 10, pixels) && pixels.empty(),
            "image byte-size overflow is rejected before calling the input");
        require(image->setScale(2) && image->contentSize(3) == ipr::Size{30, 15},
            "native image dimensions combine source and render scales");
        require(image->rasterSize(3) == ipr::Size{20, 10}, "source pixels remain independent of display scale");
        require(!image->setScale(0) && image->scale() == 2, "invalid scale does not change image metadata");
        // A region of whole pixels is cut from the whole raster by default; regions reaching
        // outside the image or with partial pixels are refused.
        auto coordinates = std::make_shared<ipr::ImageContent>(std::make_shared<CoordinateImageSource>());
        require(coordinates->rasterizesRegions(), "a whole-pixel image renders regions");
        require(coordinates->copyRegionPixels({3, 2, 5, 4}, pixels) && pixels.size() == 5 * 4 * 4 &&
            pixels[0] == 3 && pixels[1] == 2 && pixels[(3 * 5 + 4) * 4] == 7 && pixels[(3 * 5 + 4) * 4 + 1] == 5,
            "a region holds the image's pixels at its own origin");
        require(!coordinates->copyRegionPixels({18, 0, 4, 4}, pixels) && pixels.empty(), "a region past the image is refused");
        require(!coordinates->copyRegionPixels({0.5, 0, 4, 4}, pixels) && pixels.empty(), "a region of partial pixels is refused");
        auto intrinsicLayer = std::make_shared<ipr::ShapeLayer>();
        intrinsicLayer->setBounds({0, 0, 20, 10});
        // An ellipse rasterizes at the layer's size; a solid rectangle over the bounds would take
        // a small uniform raster instead (LayerTests).
        intrinsicLayer->setPath(ipr::Path::ellipse({0, 0, 20, 10}).data());
        auto intrinsic = ipr::contentForLayer(intrinsicLayer);
        require(intrinsic == intrinsicLayer->content() && intrinsic == ipr::contentForLayer(intrinsicLayer),
            "intrinsic content has one native identity without a backend");
        require(intrinsic->contentSize(2) == ipr::Size{40, 20}, "native shape content reports scaled dimensions");
        intrinsicLayer.reset();
        require(intrinsic->contentSize(2) == ipr::emptyContentSize, "intrinsic content does not retain its layer");
        auto root = std::make_shared<ipr::Layer>();
        auto child = std::make_shared<ipr::Layer>();
        root->addSublayer(child);
        auto filter = std::make_shared<ipr::Filter>();
        auto content = std::make_shared<ipr::LayerContent>();
        child->setFilters({filter});
        child->setContent(content);
        unsigned redraws = 0;
        unsigned contentChanges = 0;
        root->setRenderingChangeHandler([&](ipr::Layer &layer, ipr::LayerChange change) {
            require(&layer == child.get(), "invalidation preserves the changed layer identity");
            ++redraws;
            if (change == ipr::LayerChange::Content) {
                ++contentChanges;
            }
        });
        filter->didChange();
        require(redraws == 1, "filter mutation reaches the native renderer without a bridge");
        content->didChange();
        require(contentChanges == 1, "content mutation invalidates its native owner");
        child->setFilters({});
        child->setContent(nullptr);
        const auto detachedCount = redraws;
        filter->didChange();
        content->didChange();
        require(redraws == detachedCount, "replaced resources stop invalidating their old owner");
        root->setRenderingChangeHandler({});

        auto blur = std::make_shared<ipr::BlurFilter>();
        child->setFilters({blur});
        auto revision = child->rasterRevision();
        blur->setRadius(4);
        require(child->rasterRevision() == revision + 1, "native blur invalidates its owner");
        require(!blur->setRadius(4), "unchanged parameters do not invalidate again");
        require(blur->outputBounds({10, 20, 30, 40}) == ipr::Rect(10 - 12.0, 20 - 12.0, 30 + 24.0, 40 + 24.0),
            "the blur's domain grows by 3.0 sigma");
        auto colorMatrix = std::make_shared<ipr::ColorMatrixFilter>();
        child->setFilters({colorMatrix});
        revision = child->rasterRevision();
        require(colorMatrix->colorMatrix().isIdentity(), "native color matrix defaults to identity");
        ipr::ColorMatrix tint;
        tint.m25 = 0.5f;
        require(colorMatrix->setColorMatrix(tint) && child->rasterRevision() == revision + 1,
            "native color matrix invalidates its owner");
        require(!colorMatrix->setColorMatrix(tint), "an unchanged matrix does not invalidate again");
        ipr::ColorMatrix invalid = tint;
        invalid.m44 = std::numeric_limits<float>::quiet_NaN();
        require(!colorMatrix->setColorMatrix(invalid) && colorMatrix->colorMatrix() == tint,
            "a non-finite matrix entry is rejected and the previous matrix kept");
        require(colorMatrix->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && colorMatrix->inputMargin() == 0,
            "native color matrix keeps the input extent");
        require(colorMatrix->allowsRasterCaching(), "native color matrix output may be cached");
        const float nan = std::numeric_limits<float>::quiet_NaN();
        auto colorAdd = std::make_shared<ipr::ColorAddFilter>();
        child->setFilters({colorAdd});
        revision = child->rasterRevision();
        require(colorAdd->color() == ipr::Color{0, 0, 0, 0} && colorAdd->premultipliedColor() == ipr::Color{0, 0, 0, 0},
            "native color add defaults to adding nothing");
        require(colorAdd->setColor({0.5f, 0.25f, 0, 0.5f}) && child->rasterRevision() == revision + 1, "native color add invalidates its owner");
        require(!colorAdd->setColor({0.5f, 0.25f, 0, 0.5f}), "an unchanged color does not invalidate again");
        require(colorAdd->premultipliedColor() == ipr::Color{0.25f, 0.125f, 0, 0.5f}, "the added term is the color premultiplied by its alpha");
        require(colorAdd->setColor({2, -1, 0.5f, 3}) && colorAdd->color() == ipr::Color{1, 0, 0.5f, 1}, "color add components clamp to [0, 1]");
        require(!colorAdd->setColor({nan, 0, 0, 1}) && colorAdd->color() == ipr::Color{1, 0, 0.5f, 1}, "a non-finite color component is rejected");
        require(colorAdd->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && colorAdd->inputMargin() == 0 && colorAdd->allowsRasterCaching(),
            "native color add keeps the input extent and may be cached");
        auto pair = std::make_shared<ipr::OpacityPairFilter>();
        child->setFilters({pair});
        revision = child->rasterRevision();
        require(pair->amount() == 0, "opacity pair defaults to identity");
        require(pair->setAmount(0.5) && child->rasterRevision() == revision + 1, "opacity pair invalidates its owner");
        require(!pair->setAmount(0.5) && !pair->setAmount(nan), "unchanged and non-finite amounts do not invalidate");
        require(pair->setAmount(2) && pair->amount() == 1 && !pair->setAmount(3), "opacity pair clamps before invalidating");
        require(pair->setAmount(-1) && pair->amount() == 0, "opacity pair clamps negative amounts");
        require(pair->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && pair->inputMargin() == 0 && pair->allowsRasterCaching(), "opacity pair preserves extent and supports raster caching");
        auto brightness = std::make_shared<ipr::ColorBrightnessFilter>();
        child->setFilters({brightness});
        revision = child->rasterRevision();
        require(brightness->amount() == 0, "native brightness defaults to zero");
        require(brightness->setAmount(-0.25) && child->rasterRevision() == revision + 1, "native brightness invalidates its owner");
        require(!brightness->setAmount(-0.25) && !brightness->setAmount(std::numeric_limits<double>::infinity()) && brightness->amount() == -0.25,
            "unchanged or non-finite brightness amounts are ignored");
        require(brightness->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && brightness->inputMargin() == 0 && brightness->allowsRasterCaching(),
            "native brightness keeps the input extent and may be cached");
        auto threshold = std::make_shared<ipr::AlphaThresholdFilter>();
        child->setFilters({threshold});
        revision = child->rasterRevision();
        require(threshold->amount() == 0.5 && threshold->color() == ipr::Color{0, 0, 0, 1}, "native alpha threshold defaults to one half and opaque black");
        require(threshold->setAmount(0.25) && child->rasterRevision() == revision + 1, "native alpha threshold amount invalidates its owner");
        require(threshold->setColor({0, 2, 0, 0.5f}) && threshold->color() == ipr::Color{0, 1, 0, 0.5f} && child->rasterRevision() == revision + 2,
            "native alpha threshold color clamps and invalidates its owner");
        require(!threshold->setAmount(nan) && !threshold->setColor({0, 0, std::numeric_limits<float>::infinity(), 1}) && threshold->amount() == 0.25 &&
                threshold->color() == ipr::Color{0, 1, 0, 0.5f},
            "non-finite alpha threshold values are rejected");
        require(threshold->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && threshold->inputMargin() == 0 && threshold->allowsRasterCaching(),
            "native alpha threshold keeps the input extent and may be cached");
        auto smooth = std::make_shared<ipr::AlphaSmoothThresholdFilter>();
        child->setFilters({smooth});
        revision = child->rasterRevision();
        require(smooth->start() == 0.25 && smooth->end() == 0.75 && smooth->amount() == 0.5 && smooth->color() == ipr::Color{0, 0, 0, 1},
            "native alpha smooth threshold defaults to the 0.25 to 0.75 ramp with gain one half and opaque black");
        require(smooth->setStart(-0.5) && smooth->setEnd(1.5) && child->rasterRevision() == revision + 2, "start and end accept values beyond [0, 1] and invalidate");
        require(smooth->setAmount(3) && smooth->amount() == 1 && !smooth->setAmount(2) && child->rasterRevision() == revision + 3, "the gain clamps to [0, 1]");
        require(!smooth->setStart(nan) && !smooth->setEnd(std::numeric_limits<double>::infinity()) && !smooth->setAmount(nan) && smooth->start() == -0.5 && smooth->end() == 1.5,
            "non-finite smooth threshold values are rejected");
        require(smooth->setColor({0, 2, 0, 0.5f}) && smooth->color() == ipr::Color{0, 1, 0, 0.5f}, "the smooth threshold color clamps");
        require(smooth->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && smooth->inputMargin() == 0 && smooth->allowsRasterCaching(),
            "native alpha smooth threshold keeps the input extent and may be cached");
        auto multiply = std::make_shared<ipr::MultiplyColorFilter>();
        child->setFilters({multiply});
        revision = child->rasterRevision();
        require(multiply->color() == ipr::Color{1, 1, 1, 1} && multiply->premultipliedColor() == ipr::Color{1, 1, 1, 1}, "native multiply color defaults to opaque white");
        require(multiply->setColor({0.5f, 1, 0.25f, 0.5f}) && child->rasterRevision() == revision + 1 && multiply->premultipliedColor() == ipr::Color{0.25f, 0.5f, 0.125f, 0.5f},
            "native multiply color invalidates and premultiplies");
        require(!multiply->setColor({0.5f, 1, 0.25f, 0.5f}) && multiply->setColor({2, -1, 0.5f, 3}) && multiply->color() == ipr::Color{1, 0, 0.5f, 1},
            "multiply color components clamp to [0, 1]");
        require(!multiply->setColor({nan, 1, 1, 1}) && multiply->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && multiply->allowsRasterCaching(),
            "non-finite multiply colors are rejected; the extent is kept");
        auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
        child->setFilters({vibrant});
        revision = child->rasterRevision();
        require(
            vibrant->colorMatrix().isIdentity() && !vibrant->backdropAware() && vibrant->clampLimit() == 0 &&
                !vibrant->preservesHue() && vibrant->sourceLayers().empty(),
            "native vibrant color matrix defaults to identity, not backdrop-aware, no limit"
        );
        auto maskLayer = std::make_shared<ipr::Layer>();
        ipr::ColorMatrix vibrantTint;
        vibrantTint.m25 = 0.5f;
        require(vibrant->setColorMatrix(vibrantTint) && child->rasterRevision() == revision + 1 && !vibrant->setColorMatrix(vibrantTint), "native vibrant matrix invalidates once");
        ipr::ColorMatrix vibrantInvalid = vibrantTint;
        vibrantInvalid.m11 = nan;
        require(!vibrant->setColorMatrix(vibrantInvalid) && vibrant->colorMatrix() == vibrantTint, "a non-finite vibrant matrix entry is rejected");
        require(
            vibrant->setBackdropAware(true) && !vibrant->setBackdropAware(true) &&
                vibrant->sourceLayers().empty() && child->rasterRevision() == revision + 2,
            "backdrop awareness invalidates once and declares no source"
        );
        require(vibrant->setClampLimit(1.5) && vibrant->clampLimit() == 1.5 && !vibrant->setClampLimit(-1) && !vibrant->setClampLimit(nan) && vibrant->clampLimit() == 1.5,
            "the vibrant clamp limit rejects negative and non-finite values");
        require(vibrant->setPreservesHue(true) && !vibrant->setPreservesHue(true) && child->rasterRevision() == revision + 4, "hue preservation invalidates once");
        require(
            vibrant->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) &&
                !vibrant->generatesPixelsWithoutInput() && vibrant->allowsRasterCaching(),
            "the vibrant matrix keeps its input's extent and draws nothing without coverage"
        );
        {
            auto map = std::make_shared<ipr::DisplacementMapFilter>();
            child->setFilters({map});
            const auto before = child->rasterRevision();
            require(map->setAmount(-17.5) && map->inputMargin() == 17.5, "negative displacement captures both directions");
            require(!map->setAmount(-17.5) && !map->setAmount(nan), "invalid and repeated amounts do not invalidate");
            require(map->setMap(root) && map->sourceLayers() == std::vector<std::shared_ptr<ipr::Layer>>{root}, "map binding is authoritative in Core");
            require(child->rasterRevision() == before + 2, "amount and binding each invalidate once");
            require(map->setMap(nullptr) && map->sourceLayers().empty(), "clearing the map releases its binding");
            const ipr::SDFGlassDisplacementEffect field;
            require(field.height == 20 && field.curvature == 1 && field.angle == 0 && field.maskOffset == 0,
                "glass displacement default values match expected configuration");
            require(ipr::rendering::sdfClampedUnit(-1) == 0 && ipr::rendering::sdfClampedUnit(2) == 1 &&
                ipr::rendering::sdfClampedUnit(0.5) == 0.5, "curvature is clamped");
            require(map->outputBounds({10, 20, 30, 40}) == ipr::Rect(-7.5, 2.5, 65, 75),
                "displacement draws up to its amount beyond its input bounds");
        }
        {
            auto foreground = std::make_shared<ipr::GlassForegroundFilter>();
            const ipr::GlassForegroundInputs defaults;
            require(
                foreground->inputs() == defaults && defaults.refractionAmount == -150 &&
                    defaults.refractionHeight == 100 && defaults.refractionOffset == -10 &&
                    defaults.aberrationAmount == -15 && defaults.aberrationHeight == 20 &&
                    defaults.edgeStart == -4.5 && defaults.edgeEnd == -3 && defaults.edgeOpacityStart == 0 &&
                    defaults.edgeOpacityEnd == 1,
                "foreground keys default as GlassForegroundFilter::render reads them"
            );
            child->setFilters({foreground});
            const auto before = child->rasterRevision();
            require(
                foreground->setAberrationAmount(-9) && foreground->setRefractionAmount(6) &&
                    foreground->inputMargin() == 9 && foreground->regionOfInterestOutset() == 9,
                "foreground reads up to the larger amount beyond what it draws (GlassForegroundFilter::ROI)"
            );
            require(!foreground->setAberrationAmount(-9) && !foreground->setAberrationAmount(nan),
                "unchanged and non-finite foreground values do not invalidate");
            require(child->rasterRevision() == before + 2, "foreground parameter changes invalidate owners");
            auto shape = std::make_shared<ipr::SDFLayer>();
            require(foreground->setShape(shape) && foreground->sourceLayers().front() == shape,
                "foreground declares its raw field dependency");
            require(foreground->setShape(nullptr) && foreground->sourceLayers().empty(), "foreground releases its field");
            require(
                foreground->setAberrationHeight(-1) && foreground->aberrationHeight() == -1 &&
                    foreground->setEdgeOpacityStart(-1) && foreground->edgeOpacityStart() == -1 &&
                    foreground->setEdgeOpacityEnd(2) && foreground->edgeOpacityEnd() == 2,
                "foreground keys are held as set"
            );
            ipr::rendering::GlassForegroundContext context;
            context.transform = {2, 0, 0, -2};
            context.sourceScale = 1;
            context.sourceWidth = 128;
            context.sourceHeight = 64;
            const auto params = ipr::rendering::glassForegroundRender(foreground->inputs(), context);
            require(
                params.edgeFade[2] == 0 && params.edgeFade[3] == 1 &&
                    params.dispersion[1] == -1 && params.refraction[0] == 6 &&
                    params.dispersion[0] == -9 && params.refraction[1] == 100 &&
                    params.directions[0] == 1 && params.directions[1] == 0,
                "render clamps the edge opacities, keeps heights directly and leaves the amounts unscaled"
            );
            require(
                params.uvMatrix == std::array<float, 4>{2.0f / 128, 0, 0, -2.0f / 64} &&
                    !std::signbit(params.uvMatrix[1]) && !std::signbit(params.uvMatrix[2]),
                "the uv matrix is the transform times the source's scale over its size, without -0"
            );
            require(
                foreground->allowsRasterCaching() &&
                    foreground->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40),
                "foreground allows raster caching and draws within its source surface"
            );
        }
        auto variableBlur = std::make_shared<ipr::VariableBlurFilter>();
        child->setFilters({variableBlur});
        revision = child->rasterRevision();
        require(
            variableBlur->radius() == 8 && variableBlur->inputMargin() == 0 && !variableBlur->mask() &&
                !variableBlur->normalizesEdges() && !variableBlur->fade() &&
                variableBlur->sourceLayers().empty(),
            "variable blur defaults to radius 8, no mask, plain edges, and reads nothing beyond its "
            "input"
        );
        require(
            variableBlur->setRadius(4) && child->rasterRevision() == revision + 1 &&
                !variableBlur->setRadius(4) && variableBlur->inputMargin() == 0,
            "variable blur radius invalidates once"
        );
        require(!variableBlur->setRadius(nan) && variableBlur->radius() == 4 && variableBlur->setRadius(-3) && variableBlur->radius() == 0 && !variableBlur->setRadius(-1),
            "non-finite variable blur radii are rejected; negative radii count as zero");
        require(variableBlur->setMask(maskLayer) && variableBlur->sourceLayers().size() == 1 && variableBlur->sourceLayers().front() == maskLayer,
            "variable blur mask is declared as its source");
        require(variableBlur->setNormalizesEdges(true) && !variableBlur->setNormalizesEdges(true) && variableBlur->setFade(true) && !variableBlur->setFade(true) &&
                child->rasterRevision() == revision + 5,
            "edge normalisation and the fade invalidate once");
        require(
            !variableBlur->drawsFill() && variableBlur->setFillRadius(16) && !variableBlur->drawsFill() &&
                variableBlur->setFillNormalOpacity(2) && variableBlur->fillNormalOpacity() == 1 &&
                variableBlur->drawsFill() && variableBlur->inputMargin() == 0 &&
                !variableBlur->setFillRadius(nan),
            "the blur fill draws once it has a radius and an opacity, and reads nothing beyond the input"
        );
        require(variableBlur->setFillMask(maskLayer) && variableBlur->sourceLayers().size() == 1 && variableBlur->setMask(nullptr) &&
                variableBlur->sourceLayers().size() == 1 && variableBlur->sourceLayers().front() == maskLayer && variableBlur->setFillMask(nullptr),
            "a fill mask shared with the blur mask is declared once, and on its own after the blur mask is cleared");
        require(variableBlur->sourceLayers().empty() && variableBlur->outputBounds({10, 20, 30, 40}) == ipr::Rect(10, 20, 30, 40) && variableBlur->allowsRasterCaching(),
            "clearing the variable blur masks removes the sources; the extent is kept");
        require(ipr::GlassFace{}.fillColor.alpha == 0, "zero-initialized glass face retains transparent fill");
        ipr::GlassBackgroundFilter glass;
        const auto lightingVersion = glass.revision();
        require(glass.setKeyFillHighlight({0.4, 1, 0, 1.3, -0.5, -0.3, 0.75}), "Lighting update rejected");
        require(glass.revision() != lightingVersion, "Lighting did not invalidate the filter");
        const auto lighting = glass.keyFillHighlight();
        require(!glass.setKeyFillHighlight(lighting), "Unchanged lighting invalidated the filter");
        const auto lightingCopy = std::static_pointer_cast<ipr::GlassBackgroundFilter>(glass.makeCopy());
        require(lightingCopy->keyFillHighlight() == lighting, "Lighting lost during scene snapshot copy");
        glass.setKeyFillHighlight({});
        auto blurConfiguration = glass.blur();
        blurConfiguration.radius = 2;
        blurConfiguration.widths.first = 5;
        glass.setBlur(blurConfiguration);
        // Inner refraction reach: blur * 6.0 + |amount|, outset by one.
        require(glass.blur().widths.first == 1 && glass.inputs().blurOpacity0 == 1 &&
                std::abs(glass.inputMargin() - (2.0 * 6.0 + 12.0 + 1.0)) < 1e-12 &&
                glass.regionOfInterestOutset() == glass.inputMargin(),
            "the blur adapter clamps its widths, and the glass reads the backdrop up to its region of interest");
        const ipr::Rect ringBounds(10, 20, 30, 40);
        require(glass.outputBounds(ringBounds) == ringBounds, "a glass without shadow or ring draws over its bounds");
        glass.setRingShadow({4, 5, 8, 1, 1});
        require(glass.outputBounds(ringBounds) == ringBounds, "a masked ring does not enlarge the draw");
        glass.setRingShadow({4, 5, 8, 1, 0});
        {
            // Texture path: bounds outset by sqrt(2) * blur * gaussianExpansionFactor(opacity),
            // moved by the ring's offset.
            const double outset = 5 * std::numbers::sqrt2 * ipr::rendering::gaussianExpansionFactor(1);
            const ipr::Rect ring(10 - outset, 20 - outset + 8, 30 + 2 * outset, 40 + 2 * outset);
            const double top = std::min(ring.origin.y, ringBounds.origin.y);
            const ipr::Rect expected(ring.origin.x, top, ring.size.width, ring.origin.y + ring.size.height - top);
            require(glass.outputBounds(ringBounds) == expected, "an unmasked ring draws its outset region");
        }
        glass.setRingShadow({4, 5, 8, 1, 1});
        require(!glass.hasDropShadow(), "the drop shadow is off by default");
        glass.setDropShadow({0.5, 4, 1, 8, {0, 0, 0, 0.3f}});
        require(glass.dropShadow().opacity == 0.5 && glass.hasDropShadow() && glass.inputs().shadowVibrancyContribution == 0,
            "the drop shadow adapter sets no vibrancy");
        require(glass.outputBounds(ringBounds) == ipr::Rect(3, 20, 46, 56),
            "the drop shadow's draw is the bounds moved by its offset and outset by twice its radius");
        require(glass.setDropShadow({NAN, -1, INFINITY, 8, {NAN, 0, 0, 1}}) && !glass.hasDropShadow() &&
                    glass.dropShadow().offsetX == 1 && glass.dropShadow().color.alpha == 0.3f,
            "non-finite drop shadow values keep the previous ones, and a negative radius is none");
        glass.setDropShadow(ipr::defaultGlassDropShadow());
        require(glass.outputBounds(ringBounds) == ringBounds && !glass.hasDropShadow(), "the default drop shadow draws nothing");
        child->setFilters({});


        child->setName("native layer");
        child->setAnchorPoint({0.25, 0.75});
        child->setFrame({10, 20, 40, 80});
        require(child->name() == "native layer", "name belongs to the native layer");
        require(child->position() == ipr::Point{20, 80}, "frame applies the native anchor point");

        auto shape = std::make_shared<ipr::ShapeLayer>();
        auto path = ipr::Path::rectangle({10, 20, -8, -12});
        require(path.boundingBox() == ipr::Rect(2, 8, 8, 12), "negative rectangle extents are standardized");
        shape->setPath(path.data());
        const auto shapeData = shape->pathData()->points;
        path.removeAllPoints();
        require(shape->pathData()->points == shapeData, "shape owns a copy of source geometry");
        auto topology = shape->topology(1);
        const auto preparationCount = shape->topologyPreparationCount();
        shape->setFillColor({1, 0, 0, 1});
        require(shape->topology(1) == topology && shape->topologyPreparationCount() == preparationCount,
            "color mutation preserves prepared geometry");
        shape->initializeIntrinsicContent(content);
        shape->setContent(nullptr);
        require(shape->content() == content, "clearing public content preserves intrinsic content");
        bool rejected = false;
        try {
            shape->setContent(std::make_shared<ipr::LayerContent>());
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        require(rejected, "native callers cannot replace intrinsic shape content");
        require(ipr::BackdropLayer().capturesBackdrop(), "backdrop behavior is native");
        {
            std::vector<std::pair<ipr::DiagnosticLevel, std::string>> captured;
            ipr::ScopedDiagnosticSink sink([&](const ipr::Diagnostic &diagnostic) {
                captured.emplace_back(diagnostic.level, std::string(diagnostic.message));
            });
            IPR_REPORT_ERROR("Test", "value ", 3, " at ", 0.5, " ", true);
            require(captured.size() == 1 && captured.back().first == ipr::DiagnosticLevel::Error &&
                    captured.back().second == "value 3 at 0.5 true",
                "error reports concatenate their parts without a format string");
            IPR_REPORT_MISUSE("Test", "misuse");
            IPR_TRACE("Test", "trace");
            #if defined(IPR_DEBUG)
            require(captured.size() == 3, "misuse and trace reports are compiled into debug builds");
            #else
            require(captured.size() == 1, "misuse and trace reports are compiled out of release builds");
            #endif
            captured.clear();
            ipr::DiagnosticGate gate;
            gate.report(ipr::DiagnosticLevel::Error, "Test", "a");
            gate.report(ipr::DiagnosticLevel::Error, "Test", "a");
            gate.report(ipr::DiagnosticLevel::Error, "Test", "b");
            gate.reset();
            gate.report(ipr::DiagnosticLevel::Error, "Test", "b");
            require(captured.size() == 3, "a gate suppresses a repeated message until it is reset");
            ipr::ReportedOnce<int> once;
            require(once.shouldReport(1, 1) && !once.shouldReport(1, 1) && once.shouldReport(1, 2) && once.shouldReport(2, 1),
                "flags are reported once per subject");
            once.reset(1, 1);
            require(once.shouldReport(1, 1), "a reset flag reports again");
            once.forget(1);
            require(once.shouldReport(1, 2), "a forgotten subject reports again");
            ipr::FrameMetrics metrics;
            metrics.sequence = 7;
            metrics.submission = 4;
            metrics.status = ipr::FrameStatus::completed;
            metrics.completed = true;
            metrics.analysisMS = 1.5;
            metrics.encodeMS = 2.25;
            metrics.completionLatencyMS = 0.5;
            metrics.analyzedLayers = 3;
            const std::string text = ipr::description(metrics);
            require(text.rfind("sequence=7 submission=4 status=completed completed=1 analysis=1.500 ", 0) == 0 &&
                    text.find(" encode=2.250 ") != std::string::npos &&
                    text.find(" completionLatency=0.500 ") != std::string::npos &&
                    text.find(" layers=3 ") != std::string::npos,
                "frame metrics describe themselves in the trace line format");
            require(std::string(ipr::description(ipr::FrameStatus::notSubmitted)) == "notSubmitted" &&
                    std::string(ipr::description(ipr::FrameStatus::error)) == "error",
                "frame statuses describe themselves");
        }
        require(ipr::diagnosticSink() != nullptr, "the default sink is restored after a scoped sink");
        std::cout << "Native engine ownership and geometry checks passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
