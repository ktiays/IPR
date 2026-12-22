//
//  Created by ktiays on 2026/9/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/ContentRegion.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/RenderContext.h"
#include "Rendering/SDFField.h"
#include "Rendering/Shadow/PathShadow.h"
#include "Rendering/Shadow/ShadowCache.h"
#include "Scene/AlphaThresholdFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/BackdropLayer.h"
#include <limits>
#include <memory>

#include "Support/TestSupport.h"

using namespace ipr::rendering;
using ipr::Rect;
using ipr::Size;

namespace {

bool sameRect(const Rect &rect, double x, double y, double width, double height) {
    return rect.origin.x == x && rect.origin.y == y && rect.size.width == width && rect.size.height == height;
}

// A 402 x 3000 point raster at 3x, drawn at its own size and clipped to a 402 x 874 point screen.
void regionFollowsTheClip() {
    const Size raster{1206, 9000};
    const auto top = contentRegionForDraw({0, 0, 402, 3000}, raster, Rect{0, 0, 402, 874});
    CHECK(top.has_value());
    CHECK(sameRect(*top, 0, 0, 1206, 2624));
    // Scrolled by 1000.5 points: the frame starts above the clip.
    const auto middle = contentRegionForDraw({0, -1000.5, 402, 3000}, raster, Rect{0, 0, 402, 874});
    CHECK(middle.has_value());
    CHECK(sameRect(*middle, 0, 2999, 1206, 2627));
    // At the bottom the region stops at the raster's extent.
    const auto bottom = contentRegionForDraw({0, -2126, 402, 3000}, raster, Rect{0, 0, 402, 874});
    CHECK(bottom.has_value());
    CHECK(sameRect(*bottom, 0, 6376, 1206, 2624));
    // No clip: the whole raster; outside the clip: nothing.
    const auto unclipped = contentRegionForDraw({0, 0, 402, 3000}, raster, std::nullopt);
    CHECK(unclipped.has_value());
    CHECK(sameRect(*unclipped, 0, 0, 1206, 9000));
    CHECK_FALSE(contentRegionForDraw({0, 900, 402, 3000}, raster, Rect{0, 0, 402, 874}).has_value());
    CHECK_FALSE(contentRegionForDraw({0, 0, 0, 3000}, raster, Rect{0, 0, 402, 874}).has_value());
    CHECK_FALSE(
        contentRegionForDraw({0, 0, 402, 3000}, {std::numeric_limits<double>::infinity(), 10}, std::nullopt)
            .has_value()
    );
}

// A raster stretched over its frame maps through the stretch; a fractional raster size keeps
// its last partial pixel.
void regionMapsThroughTheStretch() {
    // 100 x 1000 pixels over a 50 x 2000 point frame: 2 pixels per point across, 0.5 down.
    const auto region = contentRegionForDraw({10, 0, 50, 2000}, {100, 1000}, Rect{20, 400, 10, 100});
    CHECK(region.has_value());
    CHECK(sameRect(*region, 18, 198, 24, 54));
    const auto partial = contentRegionForDraw({0, 0, 10, 10}, {20.5, 20.5}, Rect{0, 0, 100, 100});
    CHECK(partial.has_value());
    CHECK(sameRect(*partial, 0, 0, 21, 21));
}

// The window grows the region by the margin on granular edges, and a small move inside it keeps it.
void windowAddsMarginOnGranularEdges() {
    const Size raster{1206, 9000};
    const Rect region{0, 3001, 1206, 2626};
    const Rect window = contentWindow(region, raster, 16384);
    CHECK(sameRect(window, 0, 2304, 1206, 3840));
    CHECK(windowCovers(window, region));
    CHECK(windowCovers(window, {0, 3001 + 400, 1206, 2626}));
    CHECK_FALSE(windowCovers(window, {0, 3001 + 600, 1206, 2626}));
    // Near the raster's start and end the window is clamped to its extent.
    CHECK(sameRect(contentWindow({0, 0, 1206, 2624}, raster, 16384), 0, 0, 1206, 3328));
    CHECK(sameRect(contentWindow({0, 6376, 1206, 2624}, raster, 16384), 0, 5632, 1206, 3368));
}

// A window longer than the limit is cut to it around the region, and still covers a region that fits.
void windowStaysWithinTheLimit() {
    const Size raster{1206, 60000};
    const Rect region{0, 30000, 1206, 2624};
    const Rect window = contentWindow(region, raster, 3000);
    CHECK_EQUAL(window.size.height, 3000.0);
    CHECK(windowCovers(window, region));
    // Against the raster's end.
    const Rect last = contentWindow({0, 57376, 1206, 2624}, raster, 3000);
    CHECK_EQUAL(last.origin.y + last.size.height, 60000.0);
    CHECK(windowCovers(last, {0, 57376, 1206, 2624}));
    // A region longer than the limit cannot be covered.
    const Rect cut = contentWindow({0, 1000, 1206, 20000}, raster, 16384);
    CHECK_EQUAL(cut.size.height, 16384.0);
    CHECK_FALSE(windowCovers(cut, {0, 1000, 1206, 20000}));
}

// A window serves a region while it covers it with the refresh distance to spare, except at the
// raster's own edges; a moved window renders only the bands outside what it keeps.
void windowsMoveBeforeTheRegionLeaves() {
    const Size raster{300, 15000};
    const Rect window{0, 2304, 300, 3072};
    CHECK(windowServes(window, {0, 3000, 300, 1804}, raster));
    // 200 px from the bottom edge: covered, but moved now.
    CHECK(windowCovers(window, {0, 3370, 300, 1804}));
    CHECK_FALSE(windowServes(window, {0, 3370, 300, 1804}, raster));
    // At the raster's start and end the edge needs no spare.
    CHECK(windowServes({0, 0, 300, 2560}, {0, 0, 300, 1804}, raster));
    CHECK(windowServes({0, 12160, 300, 2840}, {0, 13196, 300, 1804}, raster));
    // Moving down by 512 rows keeps 2560 of them and renders one band below.
    const Rect moved{0, 2816, 300, 3072};
    const auto kept = intersection(window, moved);
    CHECK(kept.has_value());
    const auto bands = windowBands(moved, *kept);
    CHECK_EQUAL(bands.size(), size_t(1));
    CHECK(sameRect(bands[0], 0, 5376, 300, 512));
    // A move in both axes renders a full-width band and a side band.
    const auto diagonal = windowBands({10, 10, 100, 100}, {10, 30, 80, 80});
    CHECK_EQUAL(diagonal.size(), size_t(2));
    CHECK(sameRect(diagonal[0], 10, 10, 100, 20));
    CHECK(sameRect(diagonal[1], 90, 30, 20, 80));
    CHECK(windowBands({0, 0, 10, 10}, {0, 0, 10, 10}).empty());
}

// A filter chain reads as far as each filter's input margin and output growth, summed along it.
void chainReachSumsTheFilters() {
    const auto layer = std::make_shared<ipr::Layer>();
    CHECK_EQUAL(chainReach(*layer), 0.0);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(2);
    layer->setFilters({blur});
    // The input margin is three radii and the domain expands by 3.0 radii.
    CHECK_NEAR(chainReach(*layer), 12.0, 1e-12);
    layer->setFilters({blur, blur});
    CHECK_NEAR(chainReach(*layer), 24.0, 1e-12);
}

// Each filter requests its input beyond a requested output region by its filter reach: a blur by
// 3.0 × its radius, a displacement map by its amount, and custom filters by their input margin and
// output growth.
void regionOfInterestFollowsFilterReach() {
    const auto layer = std::make_shared<ipr::Layer>();
    CHECK_EQUAL(chainRegionOfInterestOutset(*layer, 1), 0.0);
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(4);
    auto displacement = std::make_shared<ipr::DisplacementMapFilter>();
    displacement->setAmount(-75);
    layer->setFilters({blur, displacement});
    CHECK_NEAR(chainRegionOfInterestOutset(*layer, 1), 3.0 * 4 + 75, 1e-12);
    // A radius of zero is an identity: the blur prepares no node and reads nothing beyond the request.
    blur->setRadius(0);
    CHECK_NEAR(chainRegionOfInterestOutset(*layer, 1), 75, 1e-12);
    // The alpha threshold reads one pixel beyond the request.
    layer->setFilters({std::make_shared<ipr::AlphaThresholdFilter>()});
    CHECK_NEAR(chainRegionOfInterestOutset(*layer, 0.5), 0.5, 1e-12);
    // The displacement map draws up to its amount beyond its input.
    const auto grown = displacement->outputBounds({0, 0, 10, 10});
    CHECK(grown == Rect(-75, -75, 160, 160));
}

// A layer that only groups its sublayers contributes their extent under its filters' domains, not
// its bounds; empty
// bounds at the origin do not pull the box there.
void drawnExtentLeavesOutBoundsThatDrawNothing() {
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 400, 800});
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(2);
    layer->setFilters({blur});
    CHECK(!layerDrawsOverBounds(*layer));
    auto child = std::make_shared<ipr::Layer>();
    child->setAnchorPoint({0, 0});
    child->setPosition({100, 200});
    child->setBounds({0, 0, 50, 20});
    LayerGeometry geometry(*layer, {ProjectionBoundsKind::Finite, {}});
    geometry.includeSublayer(*child, {ProjectionBoundsKind::Finite, {0, 0, 50, 20}});
    geometry.applyFiltersAndClip(*layer);
    CHECK(geometry.boundingBox().kind == ProjectionBoundsKind::Finite);
    // The Gaussian's domain grows by 3.0 × its radius.
    CHECK(geometry.boundingBox().rect == Rect(100 - 6.0, 200 - 6.0, 50 + 12.0, 20 + 12.0));
    // Empty bounds at the origin add nothing.
    layer->setBounds({0, 0, 0, 0});
    LayerGeometry empty(*layer, {ProjectionBoundsKind::Finite, {}});
    empty.includeSublayer(*child, {ProjectionBoundsKind::Finite, {0, 0, 50, 20}});
    empty.applyFiltersAndClip(*layer);
    CHECK(empty.boundingBox().rect == Rect(100 - 6.0, 200 - 6.0, 50 + 12.0, 20 + 12.0));
    // A matrix that writes where its input is transparent keeps its input's domain: no filter adds
    // the bounds; a backdrop does.
    layer->setBounds({0, 0, 400, 800});
    auto tint = std::make_shared<ipr::ColorMatrixFilter>();
    ipr::ColorMatrix opaque;
    opaque.m45 = 0.5f;
    tint->setColorMatrix(opaque);
    layer->setFilters({tint});
    CHECK(!layerDrawsOverBounds(*layer));
    LayerGeometry kept(*layer, {ProjectionBoundsKind::Finite, {}});
    kept.includeSublayer(*child, {ProjectionBoundsKind::Finite, {0, 0, 50, 20}});
    kept.applyFiltersAndClip(*layer);
    CHECK(kept.boundingBox().rect == Rect(100, 200, 50, 20));
    CHECK(layerDrawsOverBounds(ipr::BackdropLayer()));
    // `hardEdges` bounds the blur's domain by the layer's bounds.
    blur->setHardEdges(true);
    layer->setBounds({0, 0, 120, 210});
    layer->setFilters({blur});
    LayerGeometry hard(*layer, {ProjectionBoundsKind::Finite, {}});
    hard.includeSublayer(*child, {ProjectionBoundsKind::Finite, {0, 0, 50, 20}});
    hard.applyFiltersAndClip(*layer);
    CHECK(hard.boundingBox().rect == Rect(100 - 6.0, 200 - 6.0, 120 - 94.0, 210 - 194.0));
    // A layer that clips to its bounds, or that has contents, counts only what it draws: bounds enter
    // a domain only for a background color, border, or layer content, and `clipToBounds` only intersects.
    auto clipping = std::make_shared<ipr::Layer>();
    clipping->setBounds({0, 0, 400, 800});
    clipping->setClipToBounds(true);
    CHECK(!layerDrawsOverBounds(*clipping));
    LayerGeometry clipped(*clipping, {ProjectionBoundsKind::Finite, {390, 10, 40, 20}});
    clipped.includeSublayer(*child, {ProjectionBoundsKind::Finite, {0, 0, 50, 20}});
    clipped.applyFiltersAndClip(*clipping);
    CHECK(clipped.boundingBox().rect == Rect(100, 10, 300, 210));
}

// An SDF layer's field covers its elements grown by its padding, whatever its bounds.
void fieldDomainCoversTheElements() {
    auto field = std::make_shared<ipr::SDFLayer>();
    field->setBounds({0, 0, 1206, 2622});
    field->setSmoothness(0);
    field->setEffect(ipr::SDFGlassDisplacementEffect{0, 1, 0, 0});
    for (const Rect rect : {Rect{300, 100, 40, 40}, Rect{100, 150, 250, 300}}) {
        auto element = std::make_shared<ipr::SDFElementLayer>();
        element->setFrame(rect);
        element->setCornerRadius(10);
        element->setCornerCurve(ipr::CornerCurve::Continuous);
        field->addSublayer(element);
    }
    auto domain = sdfField(*field)->domain;
    CHECK(domain.has_value());
    // Its bounds do not count towards its box; its domain does.
    CHECK(!layerDrawsOverBounds(*field));
    // Elements (100, 100) to (350, 450): the glass displacement's reach is −maskOffset, 0 here; the pixel it draws past them is the surface's growth.
    CHECK(*domain == Rect(100, 100, 250, 350));
    field->setGaussianRadius(4);
    domain = sdfField(*field)->domain;
    CHECK(*domain == Rect(100 - 12.0, 100 - 12.0, 250 + 24.0, 350 + 24.0));
    // A mask offset inward reaches farther.
    field->setEffect(ipr::SDFGlassDisplacementEffect{0, 1, 0, -3});
    CHECK(sdfField(*field)->domain->origin.x == 100 - 12.0 - 3);
}

// An offscreen group's raster holds the window of its whole pixel rect the clip shows, grown by
// the reach, on the whole rect's grid and phase.
void windowedRasterFollowsTheClip() {
    // A 100 x 20000 point group at (0, -10000.25) at 3x under a 100 x 600 point clip.
    const RasterRect whole =
        rasterRectForRect({0, -10000.25, 100, 20000}, 3, std::numeric_limits<double>::infinity());
    CHECK(whole.valid);
    CHECK_EQUAL(whole.pixelMinY, -30001.0);
    const RasterRect window = windowedRasterRect(whole, {0, 0, 100, 600}, 10, 3, 16384);
    CHECK(window.valid);
    CHECK_EQUAL(window.phaseY, whole.phaseY);
    CHECK_EQUAL(window.pixelMinY, whole.pixelMinY + window.cropY);
    CHECK_EQUAL(std::fmod(window.cropY, kContentWindowGranularity), 0.0);
    // It holds the clip's pixels and the reach, and at most the window's margin and grid beyond.
    CHECK_LESS_EQUAL(window.pixelMinY, -30.0);
    CHECK_GREATER_EQUAL(window.pixelMinY + window.pixelHeight, 1830.0);
    CHECK_LESS_EQUAL(window.pixelHeight, 1860 + 2 * (kContentWindowMargin + kContentWindowGranularity));
    CHECK_EQUAL(window.pixelWidth, whole.pixelWidth);
    CHECK_EQUAL(window.cropX, 0.0);
    // A group the window covers keeps its whole rect.
    const RasterRect small = rasterRectForRect({0, 10, 100, 200}, 3, 16384);
    const RasterRect same = windowedRasterRect(small, {0, 0, 100, 600}, 10, 3, 16384);
    CHECK_EQUAL(same.pixelMinY, small.pixelMinY);
    CHECK_EQUAL(same.pixelHeight, small.pixelHeight);
    CHECK_EQUAL(same.cropY, 0.0);
    // Moved by whole pixels under the same clip, a group holds the same window of itself until
    // the clip leaves it.
    const RasterRect moved = windowedRasterRect(
        rasterRectForRect({0, -10010.25, 100, 20000}, 3, std::numeric_limits<double>::infinity()),
        {0, 0, 100, 600},
        10,
        3,
        16384
    );
    CHECK_EQUAL(moved.cropY, window.cropY);
    // Nothing inside the clip: one pixel beside it, still a valid raster.
    const RasterRect hidden = windowedRasterRect(whole, {0, 0, 100, 0}, 0, 3, 16384);
    CHECK(hidden.valid);
    CHECK_LESS_EQUAL(hidden.pixelHeight, 1 + 2 * (kContentWindowMargin + kContentWindowGranularity));
}

// An exact window holds the clip's pixels grown by the reach and nothing more, on the whole rect's
// grid and phase.
void exactWindowHoldsOnlyTheNeededPixels() {
    const RasterRect whole =
        rasterRectForRect({-100.5, -200.25, 1100, 1000}, 3, std::numeric_limits<double>::infinity());
    const RasterRect window = windowedRasterRect(whole, {0, 0, 402, 874}, 4, 3, 16384, RasterWindow::exact);
    CHECK(window.valid);
    CHECK_EQUAL(window.phaseX, whole.phaseX);
    CHECK_EQUAL(window.phaseY, whole.phaseY);
    CHECK_EQUAL(window.pixelMinX, -12.0);
    CHECK_EQUAL(window.pixelMinY, -12.0);
    CHECK_EQUAL(window.pixelMinX, whole.pixelMinX + window.cropX);
    CHECK_EQUAL(window.pixelWidth, 402.0 * 3 + 24);
    CHECK_EQUAL(
        window.pixelMinY + window.pixelHeight, std::min(874.0 * 3 + 12, whole.pixelMinY + whole.pixelHeight)
    );
    // A rect the clip shows whole keeps it.
    const RasterRect inside = rasterRectForRect({10, 10, 100, 50}, 3, 16384);
    const RasterRect same = windowedRasterRect(inside, {0, 0, 402, 874}, 4, 3, 16384, RasterWindow::exact);
    CHECK_EQUAL(same.pixelMinX, inside.pixelMinX);
    CHECK_EQUAL(same.pixelWidth, inside.pixelWidth);
    CHECK_EQUAL(same.pixelHeight, inside.pixelHeight);
    CHECK_EQUAL(same.cropX, 0.0);
}

void directRoundedClipPreservesRasterizedChildSupport() {
    ipr::Layer layer;
    layer.setBounds({0, 0, 180, 140});
    layer.setClipToBounds(true);
    layer.setCornerRadius(18);
    ipr::RenderContext context;
    context.mapping = {{-9, 10.5}, 1.1, .85, {}};
    context.renderScale = 1;
    context.clipRect = ipr::Rect{0, 0, 180, 140};
    auto fractional = context;
    fractional.clipToLayer(layer);
    CHECK_EQUAL(fractional.clipRect->origin.y + fractional.clipRect->size.height, 129.5);
    context.clipToLayer(layer, true);
    // Edges on pixel centres (10.5, 129.5) round outward on the top edge and inward on the bottom
    // edge in device pixel coordinates.
    CHECK_EQUAL(context.clipRect->origin.y, 10.0);
    CHECK_EQUAL(context.clipRect->origin.y + context.clipRect->size.height, 129.0);
    CHECK_EQUAL(context.clipRect->origin.x, 0.0);
    CHECK_EQUAL(context.clipRect->size.width, 180.0);
}

void shadowCacheRetainsEntries() {
    ShadowCache cache;
    std::weak_ptr<const ipr::Path> oldest;
    for (int index = 0; index < 17; ++index) {
        auto path = cache.lookupRoundedRectPath({0, 0, 30.0 + index, 20}, {}, ipr::CornerCurve::Circular, 1);
        if (index == 0) {
            oldest = path;
        }
    }
    CHECK(!oldest.expired());
    cache.collect(1);
    CHECK(oldest.expired());
    auto newest = cache.lookupRoundedRectPath({0, 0, 46, 20}, {}, ipr::CornerCurve::Circular, 2);
    std::weak_ptr<const ipr::Path> age = newest;
    newest.reset();
    cache.collect(62);
    CHECK(!age.expired());
    cache.collect(62.001);
    CHECK(age.expired());

    auto path = cache.lookupRoundedRectPath({0, 0, 30, 20}, {}, ipr::CornerCurve::Circular, 63);
    auto normal = cache.rasterForPath(path, 9, 1, false);
    CHECK(normal != nullptr);
    auto punchout = cache.rasterForPath(path, 9, 1, true);
    CHECK(punchout != nullptr);
    CHECK(punchout != normal);
    CHECK(cache.rasterForPath(path, 9, 1, false) == punchout);
    for (int radius = 10; radius < 17; ++radius) {
        CHECK(cache.rasterForPath(path, radius, 1, false) != nullptr);
    }
    CHECK(cache.rasterForPath(path, 9, 1, false) == punchout);
    CHECK(cache.rasterForPath(path, 17, 1, false) != nullptr);
    CHECK(cache.rasterForPath(path, 9, 1, true) != punchout);
    std::weak_ptr<const PathShadowRaster> retained = cache.rasterForPath(path, 9, 1, true);
    cache.clear();
    CHECK(retained.expired());
}

void shadowRasterRejectsUnrepresentableInputs() {
    ipr::Path path;
    path.moveToPoint({0, 0});
    path.addLineToPoint({20, 0});
    path.addLineToPoint({20, 20});
    path.closeSubpath();
    CHECK(!rasterizeShadowPath(path, INFINITY, 1, false));
    CHECK(!rasterizeShadowPath(path, 1, 0, false));
    CHECK(!rasterizeShadowPath(path, 1, INFINITY, false));
    CHECK(!rasterizeShadowPath(ipr::Path{}, 1, 1, false));
    CHECK(!rasterizeShadowPath(path, 100000, 1, true));
    ipr::Path boundary;
    boundary.moveToPoint({16777208, 0});
    boundary.addLineToPoint({16777220, 0});
    boundary.addLineToPoint({16777220, 8});
    boundary.addLineToPoint({16777208, 8});
    boundary.closeSubpath();
    const auto clipped = rasterizeShadowPath(boundary, 0, 1, false);
    CHECK(clipped.has_value());
    bool covered = false;
    for (int row = 0; row < clipped->height; ++row) {
        for (int column = 0; column < clipped->width; ++column) {
            const auto value = clipped->pixels[row * clipped->width + column];
            if (clipped->originX + column >= 16777216) {
                CHECK_EQUAL(value, 0);
            } else {
                covered = covered || value != 0;
            }
        }
    }
    CHECK(covered);
}

void ordinaryShadowDomainFollowsLayerNode() {
    ipr::Layer layer;
    layer.setBounds({0, 0, 100, 80});
    layer.setShadowPathIsBounds(true);
    layer.setShadowOpacity(0.001f);
    CHECK(!layerHasExplicitShadow(layer));
    layer.setShadowOpacity(0.002f);
    CHECK(layerHasExplicitShadow(layer));
    CHECK_EQUAL(layerShadowOpacityByte(layer), 1);
    layer.setShadowOpacity(0.5f);
    CHECK_EQUAL(layerShadowOpacityByte(layer), 128);
    layer.setShadowColor(ipr::Color{0.8f, 0.4f, 0.2f, 0.5f});
    CHECK(layerShadowColor(layer) == (ipr::Color{0.4f, 0.2f, 0.1f, 0.5f}));
    layer.setShadowColor(ipr::Color{0.0001f, 0.0002f, 0.0003f, 0.9999f});
    CHECK(layerShadowColor(layer) == (ipr::Color{0, 0, 0, 1}));
    layer.setShadowColor(std::nullopt);
    CHECK(layerHasExplicitShadow(layer));
    CHECK(layerShadowColor(layer) == (ipr::Color{0, 0, 0, 1}));
    layer.setShadowColor(ipr::Color{0, 0, 0, 0});
    CHECK(!layerHasExplicitShadow(layer));
    layer.setShadowColor(ipr::Color{1, 1, 1, 0});
    CHECK(!layerHasExplicitShadow(layer));
    layer.setShadowColor(ipr::Color{0, 0, 0, 1});
    layer.setShadowRadius(2);
    layer.setShadowOffset({3, -4});
    auto bounds = layerShadowBounds(layer);
    CHECK(bounds.kind == ProjectionBoundsKind::Finite);
    CHECK(std::abs(bounds.rect.origin.x - (-3.0)) < 1e-12);
    CHECK(std::abs(bounds.rect.origin.y - (-10.0)) < 1e-12);
    CHECK(std::abs(bounds.rect.size.width - 112.0) < 1e-12);
    CHECK(std::abs(bounds.rect.size.height - 92.0) < 1e-12);
    ipr::Path path;
    path.moveToPoint({10.25, 20.5});
    path.addCurveToPoint({40.75, 50.25}, {-20, 100}, {80, -10});
    path.closeSubpath();
    layer.setShadowPathIsBounds(false);
    layer.setShadowPath(path.data());
    const auto hull = shadowPathBounds(path);
    CHECK(hull.has_value());
    CHECK(sameRect(*hull, -21, -11, 102, 112));
    bounds = layerShadowBounds(layer);
    CHECK(std::abs(bounds.rect.origin.x - (-24.0)) < 1e-12);
    CHECK(std::abs(bounds.rect.origin.y - (-21.0)) < 1e-12);
    layer.setInvertsShadow(true);
    CHECK(layerShadowBounds(layer).kind == ProjectionBoundsKind::Unbounded);
    LayerGeometry geometry(layer, {});
    CHECK(geometry.boundingBox().kind == ProjectionBoundsKind::Unbounded);
    layer.setClipToBounds(true);
    geometry.applyFiltersAndClip(layer);
    CHECK(geometry.boundingBox().kind == ProjectionBoundsKind::Finite);
    CHECK(geometry.boundingBox().rect == layer.bounds());
    layer.setShadowPath(std::nullopt);
    CHECK(!layerHasExplicitShadow(layer));
}

} // namespace

void imageShadowDomainFollowsTheShadowNode() {
    ipr::Layer layer;
    layer.setBounds({0, 0, 100, 80});
    layer.setShadowOpacity(0.5f);
    layer.setShadowRadius(2);
    layer.setShadowOffset({3, -4});
    CHECK(layerHasImageShadow(layer) && !layerHasExplicitShadow(layer));
    const Rect mapped = imageShadowMappedBounds({0, 0, 100, 80}, layer, true);
    CHECK(std::abs(mapped.origin.x - (-3.0)) < 1e-12 && std::abs(mapped.origin.y - (-10.0)) < 1e-12);
    CHECK(std::abs(mapped.size.width - 112.0) < 1e-12 && std::abs(mapped.size.height - 92.0) < 1e-12);
    const Rect back = imageShadowMappedBounds({0, 0, 100, 80}, layer, false);
    CHECK(std::abs(back.origin.x - (-9.0)) < 1e-12 && std::abs(back.origin.y - (-2.0)) < 1e-12);
    LayerGeometry geometry(layer, {ProjectionBoundsKind::Finite, {10, 10, 50, 40}});
    geometry.applyFiltersAndClip(layer);
    CHECK(geometry.rasterBox() && sameRect(*geometry.rasterBox(), 10, 10, 50, 40));
    const auto box = geometry.boundingBox();
    CHECK(box.kind == ProjectionBoundsKind::Finite);
    CHECK(std::abs(box.rect.origin.x - 7.0) < 1e-12 && std::abs(box.rect.origin.y - 0.0) < 1e-12);
    CHECK(std::abs(box.rect.size.width - 62.0) < 1e-12 && std::abs(box.rect.size.height - 52.0) < 1e-12);
    CHECK(std::abs(chainRegionOfInterestOutset(layer, 1) - 10.0) < 1e-6);
    layer.setClipToBounds(true);
    LayerGeometry clipped(layer, {ProjectionBoundsKind::Finite, {-20, 10, 50, 40}});
    clipped.applyFiltersAndClip(layer);
    CHECK(clipped.rasterBox() && sameRect(*clipped.rasterBox(), 0, 10, 30, 40));
    layer.setClipToBounds(false);
    layer.setShadowPathIsBounds(true);
    CHECK(!layerHasImageShadow(layer));
    layer.setShadowPathIsBounds(false);
    layer.setShadowColor(ipr::Color{0, 0, 0, 0});
    CHECK(!layerHasImageShadow(layer));
}

int main() {
    return iprtest::runTests({
        {"ordinaryShadowDomainFollowsLayerNode", ordinaryShadowDomainFollowsLayerNode},
        {"imageShadowDomainFollowsTheShadowNode", imageShadowDomainFollowsTheShadowNode},
        {"shadowCacheRetainsEntries", shadowCacheRetainsEntries},
        {"directRoundedClipPreservesRasterizedChildSupport",
         directRoundedClipPreservesRasterizedChildSupport},
        {"shadowRasterRejectsUnrepresentableInputs", shadowRasterRejectsUnrepresentableInputs},
        {"regionFollowsTheClip", regionFollowsTheClip},
        {"regionMapsThroughTheStretch", regionMapsThroughTheStretch},
        {"windowAddsMarginOnGranularEdges", windowAddsMarginOnGranularEdges},
        {"windowStaysWithinTheLimit", windowStaysWithinTheLimit},
        {"windowsMoveBeforeTheRegionLeaves", windowsMoveBeforeTheRegionLeaves},
        {"chainReachSumsTheFilters", chainReachSumsTheFilters},
        {"regionOfInterestFollowsFilterReach", regionOfInterestFollowsFilterReach},
        {"drawnExtentLeavesOutBoundsThatDrawNothing", drawnExtentLeavesOutBoundsThatDrawNothing},
        {"fieldDomainCoversTheElements", fieldDomainCoversTheElements},
        {"windowedRasterFollowsTheClip", windowedRasterFollowsTheClip},
        {"exactWindowHoldsOnlyTheNeededPixels", exactWindowHoldsOnlyTheNeededPixels},
    });
}
