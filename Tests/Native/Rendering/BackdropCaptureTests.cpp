//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropCapture.h"
#include "Rendering/BackdropUpdate.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

using namespace ipr::rendering;
using iprtest::require;

const PixelBounds updateBounds{0, 0, 400, 300};

std::shared_ptr<ipr::BackdropLayer>
member(ipr::Rect bounds, std::vector<std::shared_ptr<ipr::Filter>> filters = {}, double scale = 1) {
    auto layer = std::make_shared<ipr::BackdropLayer>();
    layer->setBounds(bounds);
    layer->setGroupName("group");
    layer->setFilters(std::move(filters));
    layer->setScale(scale);
    return layer;
}

std::shared_ptr<ipr::GlassBackgroundFilter> glass(double innerRefraction) {
    auto filter = std::make_shared<ipr::GlassBackgroundFilter>();
    auto inputs = filter->inputs();
    inputs.innerRefractionAmount = innerRefraction;
    inputs.outerRefractionAmount = 0;
    inputs.aberrationAmount = 0;
    inputs.bleedAmount = 0;
    inputs.shadowAmount = 0;
    filter->setInputs(inputs);
    return filter;
}

/// Prepares `layers` in order at their offsets (in the update's pixels) and finalizes the update.
struct Members {
    BackdropLists lists;
    std::vector<std::shared_ptr<ipr::BackdropLayer>> layers;
    std::vector<ProjectionMatrix> transforms;
    std::vector<std::shared_ptr<BackdropState>> states;
    std::optional<BackdropUpdate> update;

    void add(const std::shared_ptr<ipr::BackdropLayer> &layer, ProjectionMatrix transform) {
        layers.push_back(layer);
        transforms.push_back(transform);
    }

    void prepare() {
        update.emplace(lists, 1, 0, updateBounds, nullptr);
        for (size_t index = 0; index < layers.size(); ++index) {
            const auto state = lists.commitLayer(layers[index]);
            states.push_back(state);
            update->prepareLayer(
                state,
                *layers[index],
                backdropMemberProperties(*layers[index]),
                index,
                transforms[index],
                {ProjectionBoundsKind::Finite, layers[index]->bounds()},
                true
            );
        }
        update->invalidateBackdrops(updateBounds, nullptr, 0);
        update->addedAllContexts();
    }

    std::optional<BackdropCaptureGeometry> capture(size_t member, std::array<double, 2> scale = {1, 1}) {
        return backdropCaptureGeometry(
            *states[member]->group, *states[member], updateBounds, scale, layers[member]->filters()
        );
    }
};

void testRounding() {
    require(rasterRoundRect({10.4, 10.5, 20.2, 20}) == PixelBounds{10, 11, 21, 20}, "edges round at half a pixel");
    require(rasterRoundRect({-0.5, 0.49, 1, 1}) == PixelBounds{0, 0, 1, 1}, "half a pixel rounds up");
    require(
        roundInwardsClamped({10.2, 10.8, 20.6, 10}) == ipr::Rect{11, 11, 19, 9},
        "inward rounding keeps whole pixels"
    );
    require(
        roundInwardsClamped({10.2, 3.5, 1.5, 1.2}) == ipr::Rect{10, 3, 1, 1},
        "a side shorter than two keeps the pixel at its origin"
    );
    require(exteriorOf({0.5, 0.25, 10, 10}) == PixelBounds{0, 0, 11, 11}, "the exterior rounds outward");
}

void testUnionInTheCapturingMember() {
    Members members;
    members.add(member({0, 0, 40, 30}), translation(100, 100));
    members.add(member({0, 0, 20, 10}), translation(150, 120));
    members.prepare();
    // The second member prepared, the master, is drawn first: the union is taken in its layer.
    const auto geometry = members.capture(1);
    require(geometry.has_value(), "a group with area captures");
    require(geometry->capturingItem == 1, "the capturing item is the first member drawn's");
    require(geometry->groupRect == ipr::Rect{-50, -20, 70, 30}, "the members' rects united in its layer");
    require(geometry->bufferRect == PixelBounds{100, 100, 70, 30}, "the buffer covers the union in device pixels");
    require(geometry->corners[0][2][0] == -10.0f && geometry->corners[0][2][1] == 10.0f, "corners mapped in float");
    require(geometry->padding == 16, "an undisplaced surface extends 16 texels");
}

void testClipAndScale() {
    Members members;
    members.add(member({0, 0, 101, 61}, {}, 0.5), translation(-20.25, 10.5));
    members.prepare();
    const auto geometry = members.capture(0);
    require(geometry.has_value(), "the member captures");
    require(geometry->scale == 0.5f, "the group's scale");
    // Device rect clipped to the update: (0, 10.5) to (80.75, 71.5); raster rounded (0, 11, 81, 61),
    // then × 0.5 and its exterior.
    require(geometry->bufferRect == PixelBounds{0, 5, 41, 31}, "clipped, raster rounded, then scaled outward");
}

void testDisplacementRoundsInwards() {
    Members members;
    members.add(member({0, 0, 41, 41}, {glass(-20)}, 0.5), translation(10, 10));
    members.prepare();
    const auto geometry = members.capture(0, {2, 2});
    require(geometry.has_value(), "the glass member captures");
    require(geometry->displacementExtent[0] == 40.0f, "the glass's edge extent is its largest displacement scaled");
    // (10, 10, 41, 41) × 0.5 = (5, 5, 20.5, 20.5): inwards keeps (5, 5) to (25, 25).
    require(geometry->bufferRect == PixelBounds{5, 5, 20, 20}, "a displacement rounds the scaled rect inwards");
    require(geometry->displacement == 40.0f, "the group's displacement times the x scale");
    require(geometry->padding == 21, "the surface extends max(15, ceil(scale x displacement)) + 1 texels");

    Members pair;
    pair.add(member({0, 0, 41, 41}, {glass(-20)}), translation(10, 10));
    pair.add(member({0, 0, 41, 41}, {glass(-20)}), translation(60, 10));
    pair.prepare();
    const auto united = pair.capture(0, {2, 2});
    require(
        united && united->displacementExtent[0] == 0 && united->bufferRect == PixelBounds{10, 10, 91, 41},
        "a group of several members without merged filters reads no member's edges"
    );
}

void testContainedCapturingMemberCaptures() {
    // Prepared in back-to-front order: the front member first, the master (the first member
    // drawn) last.
    Members members;
    members.add(member({0, 0, 20, 20}), translation(110, 110));
    members.add(member({0, 0, 100, 100}), translation(100, 100));
    members.prepare();
    require(members.states[0]->group->items[0].contained, "the front member lies inside the master");
    const auto geometry = members.capture(0);
    require(geometry.has_value(), "a contained capturing member captures the group");
    require(geometry->bufferRect == PixelBounds{100, 100, 100, 100}, "over the union of the members");
}

void testBufferRectIsDoubleCopyIsFloat() {
    // Device x [60, 260), y [40, 200) at a scale of 0.2f = 0.200000003: 0.2f · 260 is 52 in float and
    // 52.00000077 in double.
    Members members;
    members.add(member({0, 0, 200, 160}, {}, 0.2), translation(60, 40));
    members.prepare();
    const auto geometry = members.capture(0);
    require(geometry.has_value(), "the member captures");
    require(
        geometry->bufferRect == PixelBounds{12, 8, 41, 33},
        "the buffer rect is the exterior in double: x to 53, y to 41"
    );
    std::vector<BackdropCopyQuad> quads;
    appendBackdropCopyQuads(
        {60, 40, 200, 160}, {0, 0, 400, 300}, geometry->scale, geometry->unscaledRect, quads
    );
    require(
        !quads.empty() && quads[0].x1 == 52 && quads[0].y1 == 40,
        "the copy's main quad ends at ceilf in float: 52, 40"
    );
    require(quads[0].x0 == 12 && quads[0].y0 == 8, "and starts at floorf");
    // The render form's strips: one texel beyond each edge meeting the capture rect, pinned half a
    // source pixel inside it.
    require(quads.size() == 9, "four strips and four corners below a scale of one");
    const auto &right = quads[5];
    require(
        right.x0 == 52 && right.x1 == 53 && right.texcoords[0][0] == quads[0].texcoords[1][0] - 0.5f,
        "the right strip is pinned"
    );

    // The compute form rings the quad instead: x from 11 to 53, y from 7 to 41 in buffer texels;
    // the near ring falls before the buffer's origin and is clamped away, the far ring is written.
    std::vector<BackdropComputeQuad> records;
    appendBackdropComputeQuads(
        {60, 40, 200, 160},
        {0, 0, 400, 300},
        {400, 320},
        geometry->scale,
        geometry->unscaledRect,
        {geometry->bufferRect.x, geometry->bufferRect.y},
        {64, 64},
        records
    );
    require(records.size() == 1, "one record");
    const auto &record = records[0];
    require(
        record.region == std::array<uint32_t, 4>{0, 0, 41, 33},
        "the region covers the buffer rect, the far ring included"
    );
    require(
        std::fabs(record.delta[0] - 5.0f) < 1e-4f && std::fabs(record.delta[1] - 5.0f) < 1e-4f,
        "five source pixels a texel"
    );
    // Texel 0 is buffer texel 12, source pixel 60; its centre lies 2.5 source pixels further.
    require(
        std::fabs(record.src[0] - 62.5f) < 1e-3f && std::fabs(record.src[1] - 42.5f) < 1e-3f,
        "texel (0, 0)'s centre"
    );
    // The clamp: the ringed quad's source rect (from the destination's texel 0, 60, to the far
    // ring's end, 265) inset by half a pixel.
    require(
        std::fabs(record.clamp[0] - 60.5f) < 1e-3f && std::fabs(record.clamp[2] - 264.5f) < 1e-2f,
        "the clamp in x"
    );
    require(
        std::fabs(record.clamp[1] - 40.5f) < 1e-3f && std::fabs(record.clamp[3] - 204.5f) < 1e-2f,
        "the clamp in y"
    );
}

void testComputeRecordAtScaleOne() {
    // At a scale of one there is no ring and the clamp is the rect's own pixels inset by half.
    std::vector<BackdropComputeQuad> records;
    appendBackdropComputeQuads(
        {60, 40, 200, 160},
        {0, 0, 400, 300},
        {400, 320},
        1.0f,
        {60, 40, 200, 160},
        {60, 40},
        {256, 192},
        records
    );
    require(records.size() == 1, "one record");
    require(records[0].region == std::array<uint32_t, 4>{0, 0, 200, 160}, "the rect's texels");
    // Within float rounding: the mapping is extended to the destination's corners through its
    // projection.
    const auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
    const auto &record = records[0];
    require(
        near(record.src[0], 60.5f) && near(record.src[1], 40.5f),
        "texel (0, 0)'s centre is source pixel (60, 40)'s"
    );
    require(near(record.delta[0], 1) && near(record.delta[1], 1), "an exact copy");
    require(
        near(record.clamp[0], 60.5f) && near(record.clamp[1], 40.5f) && near(record.clamp[2], 259.5f) &&
            near(record.clamp[3], 199.5f),
        "clamped half a pixel inside the rect"
    );
    // A rect outside the source writes nothing.
    appendBackdropComputeQuads(
        {500, 40, 20, 20},
        {0, 0, 400, 300},
        {400, 320},
        1.0f,
        {60, 40, 200, 160},
        {60, 40},
        {256, 192},
        records
    );
    require(records.size() == 1, "no record outside the source");
}

void testComputeDispatch() {
    BackdropComputeQuad quad;
    quad.region = {33, 5, 70, 40};
    const auto loaded = backdropComputeDispatch({quad}, false, {128, 96});
    require(
        loaded && loaded->x0 == 32 && loaded->y0 == 0 && loaded->x1 == 96 && loaded->y1 == 64,
        "the union in 32-texel tiles"
    );
    const auto cleared = backdropComputeDispatch({quad}, true, {100, 70});
    require(
        cleared && cleared->x0 == 0 && cleared->y0 == 0 && cleared->x1 == 128 && cleared->y1 == 96,
        "a clear covers the destination"
    );
    require(!backdropComputeDispatch({}, false, {128, 96}), "no record and no clear dispatches nothing");
    require(backdropComputeDispatch({}, true, {128, 96}).has_value(), "a clear alone is dispatched");
}

void testDownsampleModes() {
    require(backdropDownsampleMode(1.0f) == BackdropDownsampleMode::None, "one sample at full scale");
    require(backdropDownsampleMode(0.5f) == BackdropDownsampleMode::None, "one sample from one half");
    require(backdropDownsampleMode(0.49f) == BackdropDownsampleMode::FourTaps, "four taps below one half");
    require(backdropDownsampleMode(0.25f) == BackdropDownsampleMode::FourTaps, "four taps from one quarter");
    require(
        backdropDownsampleMode(0.24f) == BackdropDownsampleMode::SixteenTaps, "sixteen below one quarter"
    );
    const auto four = backdropDownsampleTaps(BackdropDownsampleMode::FourTaps, 0.3f);
    const float d = std::clamp(0.25f / 0.3f, 0.5f, 1.0f);
    require(four.offsets[0] == std::array<float, 2>{-d, d} && four.weights[3] == 0.25f, "four taps at ±d");
    const auto sixteen = backdropDownsampleTaps(BackdropDownsampleMode::SixteenTaps, 0.2f);
    const float e = std::clamp(0.125f / 0.2f, 0.5f, 1.0f);
    require(sixteen.offsets[1] == std::array<float, 2>{e, e * 3.0f}, "sixteen taps from e and 3e");
}

void testCopyFormSelection() {
    Members members;
    members.add(member({0, 0, 100, 80}, {}, 0.5), translation(60, 40));
    members.prepare();
    const auto geometry = members.capture(0);
    require(geometry.has_value(), "the member captures");
    const PixelBounds source{0, 0, 400, 300};
    require(
        backdropComputeExclusions(*geometry, source, true).form() == BackdropCopyForm::Compute,
        "image blocks: compute"
    );
    const auto without = backdropComputeExclusions(*geometry, source, false);
    require(without.noImageBlocks && without.form() == BackdropCopyForm::Render, "no image blocks: render");
    // Glass edge replication: a displacement and a source that does not cover the capture rect.
    auto displaced = *geometry;
    displaced.displacement = 10;
    require(
        backdropComputeExclusions(displaced, source, true).form() == BackdropCopyForm::Compute,
        "a covering source: compute"
    );
    const auto partial = backdropComputeExclusions(displaced, {80, 0, 320, 300}, true);
    require(
        partial.glassEdgeReplication && partial.form() == BackdropCopyForm::Render,
        "an uncovering glass source: render"
    );
    require(
        !replicatesBackdropEdges(0, {80, 0, 320, 300}, geometry->unscaledRect),
        "no displacement, no replication"
    );
}

void testVibrantCoverageKeepsExteriorBounds() {
    auto vibrant = std::make_shared<ipr::VibrantColorMatrixFilter>();
    vibrant->setBackdropAware(true);
    ipr::ColorMatrix matrix;
    matrix.m11 = matrix.m22 = matrix.m33 = 0.5f;
    vibrant->setColorMatrix(matrix);

    auto glyph = std::make_shared<ipr::Layer>();
    glyph->setBounds({0, 0, 24, 8.333333});
    glyph->setAllowsEdgeAntialiasing(true);
    glyph->setFilters({vibrant});

    BackdropLists lists;
    BackdropUpdate update(lists, 1, 0, updateBounds, nullptr);
    const auto state = lists.update(lists.commitVibrantLayer(glyph), {}, true, 1);
    const ipr::Rect coverage{2, 2, 20, 4.5};
    const ProjectionMatrix toPixels{2, 0, 0, 0, 2, 0, 12, 27.666667, 1};
    update.prepareLayer(
        state,
        *glyph,
        vibrantMemberProperties(coverage),
        0,
        toPixels,
        {ProjectionBoundsKind::Finite, coverage},
        true
    );
    update.invalidateBackdrops(updateBounds, nullptr, 0);
    update.addedAllContexts();

    const auto geometry = backdropCaptureGeometry(
        *state->group,
        *state,
        updateBounds,
        {2, 2},
        glyph->filters(),
        toPixels,
        glyph.get()
    );
    require(geometry.has_value(), "a vibrant coverage layer captures");
    require(
        geometry->bufferRect == PixelBounds{16, 31, 40, 10},
        "vibrant coverage keeps the exterior bounds of fractional top and bottom edges"
    );
}

} // namespace

int main() {
    try {
        testRounding();
        testUnionInTheCapturingMember();
        testClipAndScale();
        testDisplacementRoundsInwards();
        testContainedCapturingMemberCaptures();
        testBufferRectIsDoubleCopyIsFloat();
        testComputeRecordAtScaleOne();
        testComputeDispatch();
        testDownsampleModes();
        testCopyFormSelection();
        testVibrantCoverageKeepsExteriorBounds();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Backdrop capture tests passed\n";
    return 0;
}
