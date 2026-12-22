//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RenderContentGeometry.h"
#include "Rendering/CornerMask/MaskCorners.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/BlurFilter.h"
#include "Scene/ImageContent.h"
#include <cmath>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

void states() {
    CHECK(stateForEncoding(ipr::colorEncoding()) == ipr::RenderState::Ready);
    CHECK(stateForEncoding(ipr::fieldEncoding()) == ipr::RenderState::Ready);
    CHECK(stateForEncoding(ipr::fieldEncoding(true)) == ipr::RenderState::Empty);
    RenderContentGeometry geometry;
    CHECK_EQUAL(geometry.opacity, 0);
    CHECK(geometry.state == ipr::RenderState::Ready);
    CHECK(geometry.layer.expired());
}

void roundedClips() {
    ipr::Layer layer;
    layer.setBounds({17, 23, 100, 80});
    layer.setCornerRadius(100);
    layer.setClipToBounds(true);
    RenderContentGeometry content;
    content.frame = {7, 13, 100, 80};
    appendRoundedClip(content, layer, {-10, -10});
    CHECK_EQUAL(content.roundedClips.size(), 1u);
    const auto &clip = content.roundedClips.front();
    CHECK(clip.center == ipr::Point(50, 40));
    CHECK_EQUAL(clip.radii.topLeft, 100);
    CHECK_EQUAL(clip.blend[0].y, 1);
    CHECK(clip.curve == ipr::CornerCurve::Continuous);
    RenderContentGeometry cropped;
    cropped.frame = {17, 33, 70, 40};
    copyRoundedClips(content, cropped);
    CHECK(cropped.roundedClips.front().center == ipr::Point(40, 20));
    layer.setCornerRadii({0, 12, 80, 100});
    content.roundedClips.clear();
    appendRoundedClip(content, layer, {-10, -10});
    CHECK_EQUAL(content.roundedClips.size(), 1u);
    CHECK((content.roundedClips.front().radii == ipr::CornerRadii{0, 12, 80, 100}));
    CHECK(content.roundedClips.front().blend[0] == ipr::Point(0, 0));
    CHECK((layer.cornerRadii() == ipr::CornerRadii{0, 12, 80, 100}));
    CHECK(std::isnan(layer.cornerRadius()));
}

void scaledRoundedClips() {
    ipr::Layer layer;
    layer.setBounds({17, 23, 100, 80});
    layer.setCornerRadius(100);
    layer.setClipToBounds(true);
    const ContextMapping mapping{{-10, -10}, 2, 0.5};
    RenderContentGeometry content;
    content.frame = mapping.apply(layer.bounds());
    CHECK(content.frame == ipr::Rect(24, 1.5, 200, 40));
    appendRoundedClip(content, layer, mapping);
    CHECK_EQUAL(content.roundedClips.size(), 1u);
    const auto &clip = content.roundedClips.front();
    // The center is a target-point offset; the size and radii stay in the layer's points.
    CHECK(clip.center == ipr::Point(100, 20));
    CHECK(clip.halfSize == ipr::Size(50, 40));
    CHECK_EQUAL(clip.radii.topLeft, 100);
    CHECK(clip.scale == ipr::Size(0.5, 2));
    RenderContentGeometry unscaled;
    unscaled.frame = {7, 13, 100, 80};
    appendRoundedClip(unscaled, layer, ContextMapping::translation({-10, -10}));
    CHECK(unscaled.roundedClips.front().scale == ipr::Size(1, 1));
}

void contextMappings() {
    const ContextMapping mapping{{3, 4}, 2, 0.5};
    CHECK_FALSE(mapping.isTranslation());
    CHECK(ContextMapping::translation({3, 4}).isTranslation());
    CHECK(mapping.apply(ipr::Point{1, 2}) == ipr::Point(5, 5));
    CHECK(mapping.apply(ipr::Rect{1, 2, 3, 4}) == ipr::Rect(5, 5, 6, 2));
    CHECK(mapping.inverse(mapping.apply(ipr::Rect{1, 2, 3, 4})) == ipr::Rect(1, 2, 3, 4));
    // Under a scale a sublayer's origin accumulates in the scaled space, so sublayers that share
    // an edge there map it to the same target point.
    const auto child = mapping.translated({10, 20});
    const ContextMapping expected{{3, 4}, 2, 0.5, {10, 20}};
    CHECK(child == expected);
    CHECK(child.apply(ipr::Point{1, 2}) == mapping.apply(ipr::Point{11, 22}));
    CHECK(child.inverse(child.apply(ipr::Rect{1, 2, 3, 4})) == ipr::Rect(1, 2, 3, 4));
    const ContextMapping fractional{{0.24, 0}, 1.015449, 1.013748};
    const auto left = fractional.translated({0.1, 0}).apply(ipr::Rect{0, 0, 37.3, 10});
    const auto right = fractional.translated({37.4, 0}).apply(ipr::Rect{0, 0, 20, 10});
    CHECK_EQUAL(left.origin.x + left.size.width, right.origin.x);
    // A scaled sublayer starts a new scaled space at its mapped origin.
    const auto scaled = child.transformed({5, 6}, 0.5, 4);
    const ContextMapping scaledExpected{child.apply(ipr::Point{5, 6}), 1, 2, {}};
    CHECK(scaled == scaledExpected);
    // A target's origin within an enclosing target shifts the target points, not the layer's.
    CHECK(mapping.offsetBy({10, 20}).apply(ipr::Point{1, 2}) == ipr::Point(15, 25));
    CHECK(
        ContextMapping::translation({3, 4}).offsetBy({10, 20}) ==
        ContextMapping::translation({3, 4}).translated({10, 20})
    );
    // Translations fold into the offset while the scales are 1.
    const auto folded = ContextMapping::translation({3, 4}).translated({10, 20});
    CHECK(folded == ContextMapping::translation({13, 24}));
    // A translation maps as offset plus value, the bytes the translation-only origin gave.
    const auto translation = ContextMapping::translation({0.1, 0.7});
    CHECK_EQUAL(translation.mapX(0.2), 0.1 + 0.2);
    CHECK_EQUAL(translation.mapY(0.2), 0.7 + 0.2);
}

void cropping() {
    ipr::Rect frame{10, 10, 20, 10};
    ipr::Rect uv{0.5, 0, 0.5, 0.25};
    CHECK(cropRenderContent(frame, uv, std::nullopt));
    CHECK(frame == ipr::Rect(10, 10, 20, 10));
    CHECK(cropRenderContent(frame, uv, ipr::Rect{0, 0, 100, 100}));
    CHECK(frame == ipr::Rect(10, 10, 20, 10) && uv == ipr::Rect(0.5, 0, 0.5, 0.25));
    // Cropped on the left by a quarter and at the bottom by a half: the UV rect follows.
    CHECK(cropRenderContent(frame, uv, ipr::Rect{15, 0, 100, 15}));
    CHECK(frame == ipr::Rect(15, 10, 15, 5));
    CHECK_NEAR(uv.origin.x, 0.625, 1e-12);
    CHECK_NEAR(uv.size.width, 0.375, 1e-12);
    CHECK_NEAR(uv.origin.y, 0, 1e-12);
    CHECK_NEAR(uv.size.height, 0.125, 1e-12);
    // Disjoint, edge-adjacent and empty clips leave nothing.
    ipr::Rect other{10, 10, 20, 10};
    ipr::Rect otherUV{0, 0, 1, 1};
    CHECK_FALSE(cropRenderContent(other, otherUV, ipr::Rect{40, 40, 5, 5}));
    CHECK_FALSE(cropRenderContent(other, otherUV, ipr::Rect{30, 10, 5, 5}));
    CHECK_FALSE(cropRenderContent(other, otherUV, ipr::Rect{0, 0, 0, 0}));
    CHECK(other == ipr::Rect(10, 10, 20, 10) && otherUV == ipr::Rect(0, 0, 1, 1));
    // A frame without extent never survives a bounded clip.
    ipr::Rect none{INFINITY, INFINITY, 0, 0};
    CHECK_FALSE(cropRenderContent(none, otherUV, ipr::Rect{0, 0, 10, 10}));
    // Negative sizes are standardized before cropping.
    ipr::Rect flipped{30, 20, -20, -10};
    ipr::Rect flippedUV{0, 0, 1, 1};
    CHECK(cropRenderContent(flipped, flippedUV, ipr::Rect{0, 0, 100, 100}));
    CHECK(flipped == ipr::Rect(10, 10, 20, 10));
}

void directCornerClipBounds() {
    RoundedClip clip;
    clip.center = {148, 124};
    clip.halfSize = {87, 77};
    clip.scale = {1 / 1.125, 1 / .875};
    clip.radii = {31, 31, 31, 31};
    const auto bounds = rasterRoundedClipBounds(clip, 2);
    CHECK(bounds.center == ipr::Point(148, 124));
    CHECK(bounds.halfSize == ipr::Size(98, 67.5));
    CHECK(!bounds.radii.hasRoundedCorners());
    CHECK(bounds.maskRegionCount == 0);
    const auto masked = withMaskRegions(bounds, {{210, 50, 40, 40}});
    CHECK(masked.maskRegionCount == 1);
    CHECK(masked.maskRegions[0] == ipr::Rect(62, -74, 40, 40));
    CHECK(clip.radii.hasRoundedCorners());
}

void roundedClipPixelCenters() {
    RoundedClip clip;
    clip.center = {44, 0};
    clip.halfSize = {31.5, 14.5};
    for (double scale : {1.0, 2.0, 3.0, 5.0}) {
        const auto bounds = rasterRoundedClipBounds(clip, scale);
        const double offset = scale == 2 ? 0 : 0.5 / scale;
        CHECK_NEAR(bounds.center.x, clip.center.x - offset, 1e-12);
        CHECK_NEAR(bounds.center.y, clip.center.y - offset, 1e-12);
        CHECK_NEAR(bounds.halfSize.width, clip.halfSize.width, 1e-12);
        CHECK_NEAR(bounds.halfSize.height, clip.halfSize.height, 1e-12);
    }
}

void cornerMaskCaptures() {
    MaskCornersInput input;
    input.bounds = {0, 0, 180, 140};
    input.transform = {1.1, 0, 0, -.85, -9, 129.5};
    input.destinationClip = {0, 0, 180, 140};
    input.radius = 18;
    input.curve = ipr::CornerCurve::Continuous;
    auto mask = MaskCorners::begin(input);
    CHECK(mask.has_value());
    CHECK(!mask->empty());
    CHECK_NEAR(mask->base[3].y, -23.200766f, 1e-5f);
    CHECK_NEAR(mask->corners[2].origin.y, 33.700768f, 1e-5f);
    CHECK_NEAR(mask->corners[2].vertices[3].y, 10.5f, 1e-5f);
    CHECK(mask->captureSize == ipr::Size(31, 24));
    CHECK(mask->atlasSize == ipr::Size(66, 52));
    CHECK(mask->corners[2].capture.origin.y == 10);
    CHECK(mask->corners[2].atlasOrigin == ipr::Point(0, 26));
    CHECK(mask->corners[3].atlasOrigin == ipr::Point(33, 26));
    CHECK(mask->corners[2].innerVertex == 1);
    CHECK(mask->corners[2].vertices[1] != mask->corners[2].vertices[2]);

    input.bounds = {0, 0, 40, 30};
    input.transform = {};
    input.destinationClip = {8, 8, 2, 2};
    input.radius = 10;
    input.curve = ipr::CornerCurve::Circular;
    mask = MaskCorners::begin(input);
    CHECK(mask && mask->empty());
    input.destinationClip = {0, 0, 40, 30};
    mask = MaskCorners::begin(input);
    CHECK(mask && !mask->empty());
    CHECK(mask->corners[0].circleTexcoords[0] == CornerMaskPoint(-1, -1));
    CHECK(mask->corners[0].circleTexcoords[2] == CornerMaskPoint(0, 0));
    input.radius = .0009f;
    mask = MaskCorners::begin(input);
    CHECK(mask && !mask->empty());
    input.radii = std::array<ipr::Size, 4>{{{.0009, .0009}, {.0009, .0009}, {.0009, .0009}, {.0009, .0009}}};
    mask = MaskCorners::begin(input);
    CHECK(mask && mask->empty());
    input.transform.b = .5;
    CHECK(!MaskCorners::begin(input));
}

void antialiasedEdges() {
    RenderContentGeometry content;
    content.frame = {0.25, 1.25, 3.5, 2.5};
    content.atlasRect = {0, 0, 1, 1};
    CHECK(prepareRenderContentEdges(content, ipr::EdgeAntialiasingAllEdges, 2, std::nullopt));
    CHECK(content.frame == ipr::Rect(0, 1, 4, 3));
    CHECK_NEAR(content.atlasRect.origin.x, -0.25 / 3.5, 1e-12);
    CHECK_NEAR(content.atlasRect.size.width, 4 / 3.5, 1e-12);
    CHECK(content.roundedClips.size() == 1);
    CHECK(content.roundedClips[0].center == ipr::Point(2, 1.5));
    CHECK(content.roundedClips[0].halfSize == ipr::Size(1.75, 1.25));
    CHECK(!content.roundedClips[0].radii.hasRoundedCorners());
    content = {};
    content.frame = {0.25, 1.25, 3.5, 2.5};
    content.atlasRect = {0, 0, 1, 1};
    CHECK(prepareRenderContentEdges(content, ipr::EdgeAntialiasingMinXEdge, 1, ipr::Rect{1, 0, 8, 8}));
    CHECK(content.frame == ipr::Rect(1, 1.25, 2.75, 2.5));
    CHECK(content.roundedClips[0].center == ipr::Point(1.125, 1.25));
    CHECK(content.roundedClips[0].halfSize == ipr::Size(1.875, 1.5));
    CHECK(!prepareRenderContentEdges(content, ipr::EdgeAntialiasingAllEdges, 0, std::nullopt));
}

} // namespace

int main() {
    return iprtest::runTests({
        {"states", states},
        {"corner mask captures", cornerMaskCaptures},
        {"antialiased edges", antialiasedEdges},
        {"direct corner clip bounds", directCornerClipBounds},
        {"rounded clip pixel centers", roundedClipPixelCenters},
        {"cropping", cropping},
        {"rounded clips", roundedClips},
        {"scaled rounded clips", scaledRoundedClips},
        {"context mappings", contextMappings},
    });
}
