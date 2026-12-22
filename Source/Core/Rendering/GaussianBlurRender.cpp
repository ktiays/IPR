//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GaussianBlurRender.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/Projection.h"
#include "Scene/BackdropLayer.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

std::optional<Rect> gaussianBlurBounds(const BlurFilter &filter, const Layer *layer) {
    if (const auto bounds = filter.inputBounds()) {
        return bounds;
    }
    if ((!filter.normalizesEdges() && !filter.hardEdges()) || !layer) {
        return std::nullopt;
    }
    if (const auto *backdrop = dynamic_cast<const BackdropLayer *>(layer)) {
        return backdrop->getBounds();
    }
    return layer->bounds();
}

std::optional<GaussianBlurRender> gaussianBlurRender(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContent &input,
    const RenderContext &context
) {
    const double renderScale = context.renderScale;
    // The radius is in layer points; under an axis-aligned scale it spans
    // the mapping's scale times as many pixels along each axis.
    const double sigmaX = std::max(0.0, filter.radius() * renderScale * context.mapping.scaleX);
    const double sigmaY = std::max(0.0, filter.radius() * renderScale * context.mapping.scaleY);
    if (!(std::max(sigmaX, sigmaY) > 0)) {
        GaussianBlurRender identity;
        identity.identity = true;
        return identity;
    }
    const int32_t width = (int32_t)context.drawablePixelSize.width;
    const int32_t height = (int32_t)context.drawablePixelSize.height;
    const double frameMinX = (float)(minX(input.frame) * renderScale);
    const double frameMinY = (float)(minY(input.frame) * renderScale);
    const double frameMaxX = (float)(maxX(input.frame) * renderScale);
    const double frameMaxY = (float)(maxY(input.frame) * renderScale);
    if (width < 1 || height < 1 || !(std::fabs(input.frame.size.width) * renderScale > 0) ||
        !(std::fabs(input.frame.size.height) * renderScale > 0)) {
        return std::nullopt;
    }
    const auto anchor = context.targetPixelGridAnchor();
    GaussianBlurRender render;
    render.destinationBounds = {anchor[0], anchor[1], width, height};

    BlurParameters &parameters = render.parameters;
    parameters.sigmaX = (float)sigmaX;
    parameters.sigmaY = (float)sigmaY;
    // Map quality preset to blur downsample flags.
    parameters.lowQuality = filter.quality() == BlurQuality::Low;
    parameters.prefilteredPerAxis = filter.quality() == BlurQuality::High;
    parameters.requestsFloatLevels = filter.intermediateBitDepth() != BlurIntermediateBitDepth::Default;
    if (const auto bounds = gaussianBlurBounds(filter, layer)) {
        const Rect mapped = context.mapping.apply(*bounds);
        parameters.bounds = Rect{
            mapped.origin.x * renderScale + anchor[0],
            mapped.origin.y * renderScale + anchor[1],
            mapped.size.width * renderScale,
            mapped.size.height * renderScale,
        };
    }
    if (filter.hardEdges() || filter.inputBounds()) {
        parameters.edgeMode = BlurEdgeMode::replicate;
    }
    if (filter.normalizesEdges()) {
        parameters.edgeMode = BlurEdgeMode::normalize;
    }

    // The source over the input's frame on the grid, limited to the output grown by the work bounds'
    // reach and a margin past it.
    const int32_t reachX = static_cast<int32_t>(std::ceil(sigmaX * kGaussianDomainSigmaFactor)) + kBlurSourceMargin;
    const int32_t reachY = static_cast<int32_t>(std::ceil(sigmaY * kGaussianDomainSigmaFactor)) + kBlurSourceMargin;
    const double x0 = std::max(std::floor(frameMinX), -(double)reachX);
    const double y0 = std::max(std::floor(frameMinY), -(double)reachY);
    const double x1 = std::min(std::ceil(frameMaxX), (double)(width + reachX));
    const double y1 = std::min(std::ceil(frameMaxY), (double)(height + reachY));
    if (!(x1 > x0) || !(y1 > y0)) {
        return std::nullopt;
    }
    render.sourceBounds = {anchor[0] + (int32_t)x0, anchor[1] + (int32_t)y0, (int32_t)(x1 - x0), (int32_t)(y1 - y0)};
    return render;
}

BlurPassSequence gaussianBlurSequence(
    const GaussianBlurRender &render,
    int32_t sourceAllocatedWidth,
    int32_t sourceAllocatedHeight,
    const BlurCapabilities &capabilities
) {
    BlurSurfaces surfaces;
    surfaces.sourceBounds = render.sourceBounds;
    surfaces.sourceAllocatedWidth = sourceAllocatedWidth;
    surfaces.sourceAllocatedHeight = sourceAllocatedHeight;
    surfaces.destinationBounds = render.destinationBounds;
    surfaces.destinationClip = {render.destinationBounds};
    surfaces.compositeFunction = BlurCompositeFunction::source;
    return createBlurPassSequence(render.parameters, surfaces, capabilities);
}

std::optional<FilterOutput> drawGaussianBlur(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContent &input,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
) {
    if (!input.surface || input.encoding.kind != RenderContentKind::Color) {
        diagnostics.report(DiagnosticLevel::Error, "BlurFilter", "requires a color input");
        return std::nullopt;
    }
    const auto render = gaussianBlurRender(filter, layer, input, backend.context());
    if (!render) {
        return std::nullopt;
    }
    if (render->identity) {
        return FilterOutput{input.surface, input.encoding};
    }
    const SurfaceRef source = backend.prepareBlurSource(input, render->sourceBounds);
    if (!source) {
        return std::nullopt;
    }
    BlurDraw blur;
    blur.sequence = gaussianBlurSequence(
        *render,
        (int32_t)source->description().allocatedWidth,
        (int32_t)source->description().allocatedHeight,
        backend.blurCapabilities()
    );
    if (blur.sequence.outcome == BlurOutcome::none) {
        backend.releaseSurface(source);
        return std::nullopt;
    }
    blur.source = source;
    blur.sourceBounds = render->sourceBounds;
    blur.destinationBounds = render->destinationBounds;
    const DestinationPrecision precision = backend.destinationPrecision();
    blur.destinationFormat = intermediatePixelFormat(precision);
    blur.levelFormat = blurLevelPixelFormat(render->parameters, precision);
    SurfaceRef output = backend.drawBlur(blur);
    backend.releaseSurface(source);
    if (!output) {
        return std::nullopt;
    }
    diagnostics.reset();
    return FilterOutput{output, colorEncoding()};
}

std::optional<FilterOutput> drawBackdropGaussianBlur(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContent &input,
    FilterChainBackend &backend,
    BackdropFiltering &backdrop,
    bool first,
    bool mayReuseSource,
    DiagnosticGate &diagnostics
) {
    if (!input.surface || input.encoding.kind != RenderContentKind::Color) {
        diagnostics.report(DiagnosticLevel::Error, "BlurFilter", "requires a color input");
        return std::nullopt;
    }
    auto render = gaussianBlurRender(filter, layer, input, backend.context());
    if (!render) {
        return std::nullopt;
    }
    if (render->identity) {
        return FilterOutput{input.surface, input.encoding};
    }
    BlurParameters parameters = render->parameters;
    parameters.bounds.reset();
    if (const auto bounds = gaussianBlurBounds(filter, layer)) {
        const auto mapped = projectedBounds({ProjectionBoundsKind::Finite, *bounds}, backdrop.layerToBuffer);
        if (mapped.kind == ProjectionBoundsKind::Finite) {
            parameters.bounds = mapped.rect;
        }
    }
    parameters.destinationShape = std::vector<PixelBounds>{backdrop.validRect};
    parameters.sourceClip = std::vector<PixelBounds>{backdrop.validRect};
    BlurSurfaces surfaces;
    surfaces.sourceBounds = backdrop.bufferRect;
    surfaces.sourceAllocatedWidth = (int32_t)input.surface->description().allocatedWidth;
    surfaces.sourceAllocatedHeight = (int32_t)input.surface->description().allocatedHeight;
    surfaces.destinationBounds = backdrop.bufferRect;
    surfaces.destinationClip = {backdrop.bufferRect};
    surfaces.requestsFinalScale = first && backdrop.reducesFirst;
    surfaces.compositeFunction = BlurCompositeFunction::source;
    BlurDraw blur;
    blur.sequence = createBlurPassSequence(parameters, surfaces, backend.blurCapabilities());
    if (blur.sequence.outcome == BlurOutcome::none) {
        return std::nullopt;
    }
    blur.source = input.surface;
    blur.mayReuseSource = mayReuseSource;
    blur.sourceBounds = backdrop.bufferRect;
    blur.destinationBounds = backdrop.bufferRect;
    std::optional<PixelBounds> reducedDestination;
    if (blur.sequence.outcome == BlurOutcome::destinationWritten && blur.sequence.finalScale &&
        *blur.sequence.finalScale != 1.0f) {
        for (auto pass = blur.sequence.passes.rbegin(); pass != blur.sequence.passes.rend(); ++pass) {
            if (pass->target == BlurPassTarget::destination) {
                reducedDestination = pass->destinationBounds;
                break;
            }
        }
        if (reducedDestination && reducedDestination->width > 0 && reducedDestination->height > 0) {
            blur.destinationBounds = *reducedDestination;
        }
    }
    const DestinationPrecision precision = backend.destinationPrecision();
    blur.destinationFormat = intermediatePixelFormat(precision);
    blur.levelFormat = blurLevelPixelFormat(parameters, precision);
    SurfaceRef output = backend.drawBlur(blur);
    if (!output) {
        return std::nullopt;
    }
    if (reducedDestination) {
        backdrop.outputRect = *reducedDestination;
        backdrop.finalScale = *blur.sequence.finalScale;
        backdrop.reducedOutput = output;
    }
    return FilterOutput{output, colorEncoding()};
}

std::optional<BlurPassSequence> backdropGaussianBlurSequence(
    const BlurFilter &filter,
    const Layer *layer,
    const RenderContext &context,
    const BackdropFiltering &backdrop,
    const BlurCapabilities &capabilities
) {
    RenderContent input;
    input.frame = {0, 0, context.targetSize.width, context.targetSize.height};
    auto render = gaussianBlurRender(filter, layer, input, context);
    if (!render || render->identity) {
        return std::nullopt;
    }
    BlurParameters parameters = render->parameters;
    parameters.bounds.reset();
    if (const auto bounds = gaussianBlurBounds(filter, layer)) {
        const auto mapped = projectedBounds({ProjectionBoundsKind::Finite, *bounds}, backdrop.layerToBuffer);
        if (mapped.kind == ProjectionBoundsKind::Finite) {
            parameters.bounds = mapped.rect;
        }
    }
    parameters.destinationShape = std::vector<PixelBounds>{backdrop.validRect};
    parameters.sourceClip = std::vector<PixelBounds>{backdrop.validRect};
    BlurSurfaces surfaces;
    surfaces.sourceBounds = backdrop.bufferRect;
    surfaces.sourceAllocatedWidth = static_cast<int32_t>(pooledTextureDimension(backdrop.bufferRect.width));
    surfaces.sourceAllocatedHeight = static_cast<int32_t>(pooledTextureDimension(backdrop.bufferRect.height));
    surfaces.destinationBounds = backdrop.bufferRect;
    surfaces.destinationClip = {backdrop.bufferRect};
    surfaces.requestsFinalScale = backdrop.reducesFirst;
    surfaces.compositeFunction = BlurCompositeFunction::source;
    BlurPassSequence sequence = createBlurPassSequence(parameters, surfaces, capabilities);
    if (sequence.outcome == BlurOutcome::none) {
        return std::nullopt;
    }
    return sequence;
}

} // namespace ipr::rendering
