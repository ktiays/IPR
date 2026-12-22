//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GaussianBlurRender.h"
#include "Support/TestSupport.h"
#include <memory>

using namespace ipr::rendering;
using ipr::Rect;

namespace {

// A 200 × 100 drawable at render scale 2 whose drawable origin lies at target pixel (6, 10), the layer's
// space moved by (5, 5) points.
ipr::RenderContext context() {
    ipr::RenderContext context;
    context.renderScale = 2;
    context.drawablePixelSize = {200, 100};
    context.targetSize = {100, 50};
    context.mapping = ContextMapping::translation({5, 5});
    context.targetMapping = ContextMapping::translation({3, 5});
    return context;
}

RenderContent input() {
    RenderContent content;
    content.frame = {0, 0, 100, 50};
    return content;
}

std::shared_ptr<ipr::Layer> layer() {
    auto layer = std::make_shared<ipr::Layer>();
    layer->setBounds({0, 0, 40, 30});
    return layer;
}

// A radius that is not positive is the identity.
void zeroRadiusIsTheIdentity() {
    ipr::BlurFilter filter;
    filter.setRadius(0);
    const auto render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && render->identity);
}

// σ, the destination and the source on the target's grid; no edge mode or bounds by default.
void unboundedBlurOnTheGrid() {
    ipr::BlurFilter filter;
    filter.setRadius(4);
    const auto render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && !render->identity);
    if (!render) {
        return;
    }
    CHECK(render->parameters.sigmaX == 8 && render->parameters.sigmaY == 8);
    CHECK(render->destinationBounds == (PixelBounds{6, 10, 200, 100}));
    CHECK(render->sourceBounds == (PixelBounds{6, 10, 200, 100}));
    CHECK(!render->parameters.bounds && render->parameters.edgeMode == BlurEdgeMode::clear);
}

void edgeKeysBoundTheBlur() {
    ipr::BlurFilter filter;
    filter.setRadius(4);
    filter.setHardEdges(true);
    auto render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && render->parameters.edgeMode == BlurEdgeMode::replicate);
    CHECK(render && render->parameters.bounds == (Rect{16, 20, 80, 60}));
    filter.setNormalizesEdges(true);
    render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && render->parameters.edgeMode == BlurEdgeMode::normalize);
    filter.setHardEdges(false);
    filter.setNormalizesEdges(false);
    filter.setInputBounds(Rect{1, 2, 3, 4});
    render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && render->parameters.edgeMode == BlurEdgeMode::replicate);
    CHECK(render && render->parameters.bounds == (Rect{18, 24, 6, 8}));
}

// The quality key selects the low-quality thresholds or the prefiltered downsamples.
void qualityFlags() {
    ipr::BlurFilter filter;
    filter.setRadius(4);
    filter.setQuality(ipr::BlurQuality::High);
    auto render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && render->parameters.prefilteredPerAxis && !render->parameters.lowQuality);
    filter.setQuality(ipr::BlurQuality::Low);
    render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render && render->parameters.lowQuality && !render->parameters.prefilteredPerAxis);
}

// The sequence reads the prepared source in its allocation and writes the drawable-sized destination.
void sequenceReadsThePreparedSource() {
    ipr::BlurFilter filter;
    filter.setRadius(4);
    const auto render = gaussianBlurRender(filter, layer().get(), input(), context());
    CHECK(render.has_value());
    if (!render) {
        return;
    }
    const auto sequence = gaussianBlurSequence(*render, 320, 256, {});
    CHECK(sequence.outcome == BlurOutcome::upsample);
    CHECK(sequence.upsample && sequence.upsample->scissors == (std::vector<PixelBounds>{render->destinationBounds}));
}

} // namespace

int main() {
    return iprtest::runTests({
        {"zeroRadiusIsTheIdentity", zeroRadiusIsTheIdentity},
        {"unboundedBlurOnTheGrid", unboundedBlurOnTheGrid},
        {"edgeKeysBoundTheBlur", edgeKeysBoundTheBlur},
        {"qualityFlags", qualityFlags},
        {"sequenceReadsThePreparedSource", sequenceReadsThePreparedSource},
    });
}
