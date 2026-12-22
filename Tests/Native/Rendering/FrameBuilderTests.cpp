//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameBuilder.h"
#include "Rendering/RectGeometry.h"
#include "Support/TestSupport.h"
#include <cfloat>
#include <cmath>

using namespace ipr::rendering;
using ipr::Rect;

namespace {

bool same(const Rect &a, const Rect &b) {
    return a.origin.x == b.origin.x && a.origin.y == b.origin.y && a.size.width == b.size.width && a.size.height == b.size.height;
}

SurfaceRef surfaceOf(SurfaceRegistry &registry, size_t width, size_t height) {
    SurfaceDescription description;
    description.requestedWidth = description.allocatedWidth = width;
    description.requestedHeight = description.allocatedHeight = height;
    description.lifetime = SurfaceLifetime::frame;
    return registry.add(description, nullptr);
}

std::shared_ptr<RenderContent> colorResult(const SurfaceRef &surface, Rect frame, Rect atlas) {
    auto result = std::make_shared<RenderContent>();
    result->surface = surface;
    result->frame = frame;
    result->atlasRect = atlas;
    result->sampleRect = atlas;
    result->encoding = ipr::colorEncoding();
    result->state = ipr::RenderState::Ready;
    return result;
}

// Rectangle geometry semantics: `offsetRect` standardizes and preserves null/infinite rects;
// `intersectRects` preserves zero-width touching overlaps, returns null for disjoint rects, and
// returns the finite rect when intersected with an infinite rect.
void rectGeometrySemantics() {
    CHECK(same(offsetRect({10, 10, -4, -6}, 1, 2), {7, 6, 4, 6}));
    CHECK(isNullRect(offsetRect(nullRect(), 1, 2)));
    CHECK(isInfiniteRect(offsetRect(infiniteRect(), 1, 2)));
    CHECK(same(intersectRects({0, 0, 10, 10}, {10, 0, 5, 5}), {10, 0, 0, 5}));
    CHECK(isNullRect(intersectRects({0, 0, 10, 10}, {11, 0, 5, 5})));
    CHECK(same(intersectRects({0, 0, -10, 10}, infiniteRect()), {-10, 0, 10, 10}));
    CHECK(same(intersectRects(infiniteRect(), {1, 2, 3, 4}), {1, 2, 3, 4}));
    CHECK(isNullRect(intersectRects(nullRect(), {1, 2, 3, 4})));
    CHECK(same(intersectRects({10, 10, -10, -10}, {5, 5, 10, 10}), {5, 5, 5, 5}));
    CHECK(same(intersectRects({1, 1, 0, 0}, {0, 0, 10, 10}), {1, 1, 0, 0}));
    CHECK(isNullRect({INFINITY, 5, 3, 3}) && isNullRect({5, INFINITY, 3, 3}));
    // Bounds conversions keep the three kinds.
    CHECK(projectionBoundsForRect(nullRect()).kind == ProjectionBoundsKind::Empty);
    CHECK(projectionBoundsForRect(infiniteRect()).kind == ProjectionBoundsKind::Unbounded);
    CHECK(projectionBoundsForRect({0, 0, 0, 0}).kind == ProjectionBoundsKind::Finite);
    CHECK(!cropBounds(infiniteRect()) && cropBounds(nullRect()));
}

// A glass background's surface starts on even target pixels and still covers its raster.
void glassRasterStartsOnEvenPixels() {
    RasterRect raster{13, -3, 10, 7, true};
    raster.cropX = 4;
    raster.cropY = 2;
    const RasterRect aligned = alignedToEvenPixels(raster);
    CHECK(aligned.pixelMinX == 12 && aligned.pixelMinY == -4);
    CHECK(aligned.pixelWidth == 11 && aligned.pixelHeight == 8);
    CHECK(aligned.cropX == 3 && aligned.cropY == 1);
    CHECK(aligned.pixelMinX + aligned.pixelWidth == raster.pixelMinX + raster.pixelWidth);
    const RasterRect even = alignedToEvenPixels({8, 4, 6, 6, true});
    CHECK(even.pixelMinX == 8 && even.pixelMinY == 4 && even.pixelWidth == 6 && even.pixelHeight == 6);
}

// An output publishes exactly its layer's texels when they land on whole texels of the result, one
// texel per target pixel, inside the result's texels with at most the outward rounding's texel.
void outputLayerPixelsRules() {
    SurfaceRegistry registry;
    const SurfaceRef surface = surfaceOf(registry, 64, 64);
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 20, 10});
    ipr::RenderContext context;
    context.renderScale = 2;
    // The raster is the layer's bounds at 2x, at texel (4, 6) of the surface.
    auto exact = colorResult(surface, {0, 0, 20, 10}, {4.0 / 64, 6.0 / 64, 40.0 / 64, 20.0 / 64});
    const auto pixels = outputLayerPixels(*layer, *exact, context);
    CHECK(pixels && same(*pixels, {4, 6, 40, 20}));
    // A raster rounded outward by a texel on each side still publishes the layer's texels.
    auto rounded = colorResult(surface, {-0.5, -0.5, 21, 11}, {4.0 / 64, 6.0 / 64, 42.0 / 64, 22.0 / 64});
    const auto inner = outputLayerPixels(*layer, *rounded, context);
    CHECK(inner && same(*inner, {5, 7, 40, 20}));
    // Content reaching two texels past the bounds (a shadow) publishes the whole region instead.
    auto shadowed = colorResult(surface, {-1, -1, 22, 12}, {4.0 / 64, 6.0 / 64, 44.0 / 64, 24.0 / 64});
    CHECK(!outputLayerPixels(*layer, *shadowed, context));
    // A stretched raster (texels not one per pixel) has nothing to align.
    auto stretched = colorResult(surface, {0, 0, 20, 10}, {4.0 / 64, 6.0 / 64, 20.0 / 64, 10.0 / 64});
    CHECK(!outputLayerPixels(*layer, *stretched, context));
    // Bounds off the texel grid (2.25 points at 2x is 4.5 pixels) do not land on texel edges.
    layer->setBounds({0, 0, 2.25, 10});
    auto offGrid = colorResult(surface, {0, 0, 2.5, 10}, {0, 0, 5.0 / 64, 20.0 / 64});
    CHECK(!outputLayerPixels(*layer, *offGrid, context));
    // A field result publishes its region as is.
    exact->encoding.kind = ipr::RenderContentKind::Field;
    CHECK(!outputLayerPixels(*layer, *exact, context));
}

// The placement of a raster in its layer's bounds, as fractions of them.
void outputPlacementFractions() {
    SurfaceRegistry registry;
    const SurfaceRef surface = surfaceOf(registry, 64, 64);
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 20, 10});
    ipr::RenderContext context;
    CHECK(!outputPlacement(*layer, *colorResult(surface, {0, 0, 20, 10}, {0, 0, 1, 1}), context));
    const auto half = outputPlacement(*layer, *colorResult(surface, {5, 0, 10, 5}, {0, 0, 1, 1}), context);
    CHECK(half && same(*half, {0.25, 0, 0.5, 0.5}));
    CHECK(!outputPlacement(*layer, *colorResult(surface, {5, 0, 0, 5}, {0, 0, 1, 1}), context));
}

// Moving an entry moves what its group holds in the list's space; empty and unbounded clips stay so.
void offsetEntryMovesGroups() {
    auto child = std::make_shared<RenderContent>();
    child->frame = {1, 1, 2, 2};
    auto group = std::make_shared<DeferredGroup>();
    group->rasterRect = {10, 10, -4, -6};
    group->clipRect = {ProjectionBoundsKind::Unbounded, {}};
    group->masksCorners = true;
    group->cornerClip.center = {5, 5};
    group->cornerRegions = {{0, 0, 1, 1}};
    group->children = {child};
    auto entry = std::make_shared<RenderContent>();
    entry->frame = {0, 0, 4, 4};
    entry->deferredGroup = group;
    const auto moved = offsetEntry(entry, 1, 2);
    CHECK(moved != entry && moved->deferredGroup != group);
    CHECK(same(moved->frame, {1, 2, 4, 4}));
    CHECK(same(moved->deferredGroup->rasterRect, {7, 6, 4, 6}));
    CHECK(moved->deferredGroup->clipRect.kind == ProjectionBoundsKind::Unbounded);
    CHECK(moved->deferredGroup->cornerClip.center.x == 6 && moved->deferredGroup->cornerClip.center.y == 7);
    CHECK(same(moved->deferredGroup->cornerRegions[0], {1, 2, 1, 1}));
    CHECK(same(moved->deferredGroup->children[0]->frame, {2, 3, 2, 2}));
    CHECK(same(child->frame, {1, 1, 2, 2}) && same(group->rasterRect, {10, 10, -4, -6}));
    group->clipRect = {};
    group->masksCorners = false;
    const auto unmasked = offsetEntry(entry, 1, 2);
    CHECK(unmasked->deferredGroup->clipRect.kind == ProjectionBoundsKind::Empty);
    CHECK(same(unmasked->deferredGroup->children[0]->frame, {1, 1, 2, 2}));
    // A group draws children when one composites in its parent, ready and in color, or is a group.
    CHECK(!groupDrawsChildren(DeferredGroup{}));
    child->state = ipr::RenderState::Ready;
    child->encoding = ipr::colorEncoding();
    CHECK(groupDrawsChildren(*group));
    child->compositesInParent = false;
    CHECK(!groupDrawsChildren(*group));
}

// The composited entry is the result cropped to its raster and the clip; a field keeps full opacity.
void entryCompositingCrops() {
    SurfaceRegistry registry;
    const SurfaceRef surface = surfaceOf(registry, 64, 64);
    auto layer = std::make_shared<ipr::Layer>();
    auto result = colorResult(surface, {0, 0, 10, 10}, {0, 0, 0.5, 0.5});
    const auto entry = entryCompositing(result, layer, Rect{20, 20, 10, 10}, Rect{20, 20, 5, 10}, 0.5, {1, 0.5, 1}, {}, std::nullopt);
    CHECK(entry != nullptr);
    CHECK(same(entry->frame, {20, 20, 5, 10}));
    CHECK(same(entry->atlasRect, {0, 0, 0.25, 0.5}));
    CHECK(entry->opacity == 0.5f && entry->tint[1] == 0.5f && entry->surface == surface);
    CHECK(entryCompositing(result, layer, Rect{20, 20, 10, 10}, Rect{40, 40, 5, 5}, 1, {1, 1, 1}, {}, std::nullopt) == nullptr);
    result->encoding.kind = ipr::RenderContentKind::Field;
    const auto field = entryCompositing(result, layer, Rect{0, 0, 10, 10}, std::nullopt, 0.5, {1, 0.5, 1}, {}, std::nullopt);
    CHECK(field && field->opacity == 1 && field->tint[1] == 1);
}

// A reference to an output resolves to the output's published result, to the error entry when the
// output belongs to another renderer, and to nothing before anything was published.
void outputReferencesResolve() {
    ipr::rendering::SceneSnapshot scene;
    FrameBuilder builder(scene);
    auto identity = std::make_shared<int>(0);
    auto source = std::make_shared<ipr::Layer>();
    auto output = std::make_shared<ipr::LayerOutput>(source);
    auto plain = std::make_shared<RenderContent>();
    CHECK(builder.resolvedOutput(plain, identity, [] { return SurfaceRef(); }) == plain);
    auto reference = std::make_shared<RenderContent>();
    reference->referencedOutput = output;
    CHECK(builder.resolvedOutput(reference, identity, [] { return SurfaceRef(); }) == nullptr);
    builder.beginOutputFrame();
    CHECK(builder.needsOutputUpdate(output));
    SurfaceRegistry registry;
    const SurfaceRef error = surfaceOf(registry, 1, 1);
    const auto refused = builder.resolvedOutput(reference, std::make_shared<int>(1), [&] { return error; });
    CHECK(refused && refused->surface == error && !refused->referencedOutput);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"rectGeometrySemantics", rectGeometrySemantics},
        {"glassRasterStartsOnEvenPixels", glassRasterStartsOnEvenPixels},
        {"outputLayerPixelsRules", outputLayerPixelsRules},
        {"outputPlacementFractions", outputPlacementFractions},
        {"offsetEntryMovesGroups", offsetEntryMovesGroups},
        {"entryCompositingCrops", entryCompositingCrops},
        {"outputReferencesResolve", outputReferencesResolve},
    });
}
