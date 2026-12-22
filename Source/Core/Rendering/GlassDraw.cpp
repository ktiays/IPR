//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/GlassDraw.h"
#include "Rendering/ContinuousCorner.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/SourceSurface.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/SDFLayer.h"
#include <algorithm>
#include <cmath>

namespace ipr::rendering {

GlassBlurRadii glassBlurRadii(const GlassBackgroundInputs &in) {
    GlassBlurRadii radii;
    const double widths[4] = {in.blurOpacity0, in.blurOpacity1, in.blurOpacity2, in.blurOpacity3};
    radii.smallest = in.blurRadius * *std::min_element(widths, widths + 4);
    radii.largest = in.blurRadius * *std::max_element(widths, widths + 4);
    const auto widen = [&](double radius) {
        radii.smallest = std::min(radii.smallest, radius);
        radii.largest = std::max(radii.largest, radius);
    };
    if (in.bleedOpacity.value_or(1) > 0) {
        widen(in.bleedBlurRadiusRead());
    }
    if (in.shadowVibrancyContributionRead() > 0) {
        widen(in.shadowBlurRadiusRead());
    }
    if (in.blurFillDarkenOpacity > 0 || in.blurFillLightenOpacity > 0 || in.blurFillNormalOpacity > 0) {
        widen(in.blurFillBlurRadiusRead());
        radii.fill = true;
    }
    return radii;
}

void emitSDFBounds(
    const SDFElement &element,
    const SDFPadding &padding,
    const SDFBoundsArguments &arguments,
    GlassDrawGeometry &geometry
) {
    const double s = element.distanceScale;
    // The grow is the smaller of the argument and the layer's outer padding; the depth the inner padding, at
    // most 4096.
    const double grow = std::min(arguments.grow, padding.outer);
    const double depth = std::min(padding.inner, kSDFPaddingLimit);
    const double halfX = element.halfSize[0] + grow;
    const double halfY = element.halfSize[1] + grow;
    double extent = 0;
    bool continuous = false;
    for (double radius : element.radii) {
        extent = std::max(extent, std::abs(radius));
        continuous = continuous || radius < 0;
    }
    if (continuous) {
        extent *= kContinuousCornerExpansion;
    }
    const double reach = extent + grow;
    const bool shadow = std::max({arguments.shadowOutset, arguments.shadowOffsetX, arguments.shadowOffsetY}) > 0;
    geometry.partHalfExtent = {(float)halfX, (float)halfY};
    geometry.nineParts = reach < std::max(halfX, halfY) ? 1 : 0;
    geometry.partInner = {(float)(halfX - std::min(reach, halfX)), (float)(halfY - std::min(reach, halfY))};
    geometry.drawsCenter = shadow || extent < depth ? 1 : 0;
    geometry.outerParts = shadow ? 1 : 0;
    // The outer quad: the main rectangle united with the shadow's (moved by its offset, outset by its outset
    // over s) and the ring's, converted to the element's centred points × s.
    double minX = -halfX;
    double minY = -halfY;
    double maxX = halfX;
    double maxY = halfY;
    const double hx = element.halfSize[0];
    const double hy = element.halfSize[1];
    const auto unite = [&](double offsetX, double offsetY, double outset) {
        minX = std::min(minX, -hx + offsetX * s - outset);
        minY = std::min(minY, -hy + offsetY * s - outset);
        maxX = std::max(maxX, hx + offsetX * s + outset);
        maxY = std::max(maxY, hy + offsetY * s + outset);
    };
    unite(arguments.shadowOffsetX, arguments.shadowOffsetY, arguments.shadowOutset);
    if (arguments.ringOutset > 0) {
        unite(arguments.ringOffsetX, arguments.ringOffsetY, arguments.ringOutset);
    }
    geometry.outerRect = {(float)minX, (float)minY, (float)maxX, (float)maxY};
    geometry.perCorner = element.perCorner ? 1 : 0;
}

namespace {

/// The size of `surface`'s allocation in texels, as a backend's texture has it.
std::array<float, 2> allocatedSize(const SurfaceRef &surface) {
    const auto &description = surface->description();
    return {(float)description.allocatedWidth, (float)description.allocatedHeight};
}

/// Maps the shape surface's region over the field frame in normalized texels, clamped half a texel inside.
void mapShapeSurface(const SDFFieldRead &field, std::array<float, 2> textureSize, GlassDrawGeometry &geometry) {
    const float frameWidth = field.frameMax[0] - field.frameMin[0];
    const float frameHeight = field.frameMax[1] - field.frameMin[1];
    const float scaleX = (field.atlasRectPx[2] - field.atlasRectPx[0]) / frameWidth / textureSize[0];
    const float scaleY = (field.atlasRectPx[3] - field.atlasRectPx[1]) / frameHeight / textureSize[1];
    geometry.shapeMap = {
        scaleX,
        scaleY,
        field.atlasRectPx[0] / textureSize[0] - field.frameMin[0] * scaleX,
        field.atlasRectPx[1] / textureSize[1] - field.frameMin[1] * scaleY,
    };
    geometry.shapeClamp = {
        (field.sampleRectPx[0] + 0.5f) / textureSize[0],
        (field.sampleRectPx[1] + 0.5f) / textureSize[1],
        (field.sampleRectPx[2] - 0.5f) / textureSize[0],
        (field.sampleRectPx[3] - 0.5f) / textureSize[1],
    };
}

} // namespace

std::optional<FilterOutput> drawGlassBackground(
    const GlassBackgroundFilter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
) {
    if (!filter.shape()) {
        diagnostics.report(DiagnosticLevel::Error, "GlassBackgroundFilter", "requires a shape");
        return std::nullopt;
    }
    const auto input = inputs.result;
    if (!input || !input->surface || input->encoding.kind != RenderContentKind::Color) {
        diagnostics.report(DiagnosticLevel::Error, "GlassBackgroundFilter", "requires a color input");
        return std::nullopt;
    }
    const auto shape = inputs.sourceForLayer(filter.shape());
    if (shape && shape->encoding.kind != RenderContentKind::Field) {
        diagnostics.report(DiagnosticLevel::Error, "GlassBackgroundFilter", "the shape must produce a distance field");
        return std::nullopt;
    }
    const RenderContext &context = backend.context();
    const double renderScale = context.renderScale;
    GlassBackgroundFilterDraw draw;
    draw.input = input;
    draw.shape = shape;
    auto &geometry = draw.geometry;
    geometry.field = shape ? sdfFieldRead(*shape, renderScale) : SDFFieldRead{};
    // No shape: nothing is drawn.
    if (!geometry.field.present) {
        return std::nullopt;
    }
    draw.sdf = geometry.field.inlined != 0;
    if (!(context.mapping.scaleX > 0) || !(context.mapping.scaleY > 0)) {
        return std::nullopt;
    }
    const RenderContentRegion inputRegion = renderContentRegion(*input, renderScale);
    const auto &in = filter.inputs();
    const double pixelsX = renderScale * context.mapping.scaleX;
    const double pixelsY = renderScale * context.mapping.scaleY;
    const double pixelScale = std::max(pixelsX, pixelsY);

    // The backdrop source: a chain when the folded radii ask for one, the capture otherwise. A backdrop
    // buffer's output comes with the buffer's chain; any other input builds its own.
    const GlassBlurRadii radii = glassBlurRadii(in);
    // Output texel b lies at the chain's level-0 texel (b + origin) × scale.
    std::optional<BackdropChain> chain;
    if (radii.largest > 0) {
        // The input's texels per target pixel: below one for a buffer captured at a scale.
        const double sourceScale = inputRegion.scaleX > 1 ? 1 / inputRegion.scaleX : 1;
        if (const BackdropChain *groupChain = backend.backdropChainFor(input->surface)) {
            // Target pixel p reads output texel (p − frameMin)·s + atlasMin, so at chain texel
            // (p + (atlasMin + o) / s − frameMin)·s·c.
            draw.groupChain = groupChain;
            chain = *groupChain;
            for (int axis = 0; axis < 2; ++axis) {
                chain->origin[axis] = (inputRegion.atlasRectPx[axis] + groupChain->origin[axis]) / (float)sourceScale -
                                      inputRegion.frameMinPx[axis];
            }
            chain->scale = groupChain->scale * (float)sourceScale;
        } else {
            // An input captured below full resolution (`BackdropLayer::scale`) is read at its own resolution:
            // the chain is built on its grid, its radii in its texels.
            const auto anchor = context.targetPixelGridAnchor();
            draw.chainRenderScale = sourceScale < 1 ? renderScale * sourceScale : renderScale;
            const RenderContentRegion chainRegion =
                sourceScale < 1 ? renderContentRegion(*input, draw.chainRenderScale) : inputRegion;
            VariableBlurChainRequest request;
            request.frameMinX = chainRegion.frameMinPx[0];
            request.frameMinY = chainRegion.frameMinPx[1];
            request.frameMaxX = chainRegion.frameMaxPx[0];
            request.frameMaxY = chainRegion.frameMaxPx[1];
            request.side = std::max(request.frameMaxX - request.frameMinX, request.frameMaxY - request.frameMinY);
            request.anchorX = anchor[0] * sourceScale;
            request.anchorY = anchor[1] * sourceScale;
            request.alignmentCap = radii.fill ? kVariableBlurAlignmentLevels - 1 : kVariableBlurAlignmentLevels;
            request.largest = radii.largest * pixelScale * sourceScale;
            request.smallest = radii.smallest * pixelScale * sourceScale;
            draw.chain = variableBlurChain(request);
            if (draw.chain) {
                chain.emplace();
                chain->origin = {(float)-draw.chain->originX / (float)sourceScale, (float)-draw.chain->originY / (float)sourceScale};
                chain->size = {(float)draw.chain->width(), (float)draw.chain->height()};
                chain->scale = (draw.chain->skipsBaseLevel ? 0.5f : 1.0f) * (float)sourceScale;
            }
        }
        if (!chain) {
            return std::nullopt;
        }
    }

    GlassBackgroundContext glassContext;
    if (chain) {
        // Map target pixels into level-0 texels of the blur mip chain.
        const float scaleX = chain->scale / chain->size[0];
        const float scaleY = chain->scale / chain->size[1];
        geometry.sourceMap = {scaleX, scaleY, chain->origin[0] * scaleX, chain->origin[1] * scaleY};
        geometry.sourceClamp = {0, 0, 1, 1};
        glassContext.sourceScale = chain->scale;
        glassContext.sourceWidth = (int)chain->size[0];
        glassContext.sourceHeight = (int)chain->size[1];
        glassContext.skipsBaseLevel = draw.chain ? draw.chain->skipsBaseLevel
                                                 : (draw.groupChain ? (draw.groupChain->scale < 0.75f) : false);
    } else {
        // The capture: its atlas rectangle over the frame, kept within its initialised texels.
        const float frameWidth = inputRegion.frameMaxPx[0] - inputRegion.frameMinPx[0];
        const float frameHeight = inputRegion.frameMaxPx[1] - inputRegion.frameMinPx[1];
        const float scaleX = (inputRegion.atlasRect[2] - inputRegion.atlasRect[0]) / frameWidth;
        const float scaleY = (inputRegion.atlasRect[3] - inputRegion.atlasRect[1]) / frameHeight;
        geometry.sourceMap = {
            scaleX,
            scaleY,
            inputRegion.atlasRect[0] - inputRegion.frameMinPx[0] * scaleX,
            inputRegion.atlasRect[1] - inputRegion.frameMinPx[1] * scaleY,
        };
        const auto textureSize = allocatedSize(input->surface);
        const float halfX = 0.5f / textureSize[0];
        const float halfY = 0.5f / textureSize[1];
        geometry.sourceClamp = {
            inputRegion.sampleRect[0] + halfX,
            inputRegion.sampleRect[1] + halfY,
            inputRegion.sampleRect[2] - halfX,
            inputRegion.sampleRect[3] - halfY,
        };
        glassContext.sourceScale = (float)(1 / inputRegion.scaleX);
        glassContext.sourceWidth = (int)textureSize[0];
        glassContext.sourceHeight = (int)textureSize[1];
    }

    // `render`'s context: the transform's linear part in target pixels per point, the source's and the shape's
    // scales and sizes.
    glassContext.transform = {pixelsX, 0, 0, pixelsY};
    glassContext.generalTransform = pixelsX != pixelsY;
    glassContext.uniformScale = pixelsX;
    glassContext.sdf = draw.sdf;
    std::optional<SDFField> shapeField;
    if (draw.sdf) {
        shapeField = sdfField(*filter.shape());
        if (!shapeField || shapeField->elements.empty()) {
            return std::nullopt;
        }
        // The element node's transform: its placement in the SDF layer, then the glass's mapping.
        const auto &placement = shapeField->elements.front().placement;
        glassContext.sdfTransform = {placement.a * pixelsX, placement.b * pixelsY, placement.c * pixelsX, placement.d * pixelsY};
    } else {
        if (!shape->surface) {
            return std::nullopt;
        }
        const auto textureSize = allocatedSize(shape->surface);
        mapShapeSurface(geometry.field, textureSize, geometry);
        glassContext.shapeWidth = (int)textureSize[0];
        glassContext.shapeHeight = (int)textureSize[1];
        glassContext.shapeScale = (geometry.field.atlasRectPx[2] - geometry.field.atlasRectPx[0]) /
                                  (geometry.field.frameMax[0] - geometry.field.frameMin[0]);
    }
    draw.glass = glassBackgroundRender(in, glassContext);

    if (draw.sdf) {
        SDFBoundsArguments bounds;
        bounds.grow = -((float)pixelScale * (float)in.keyFillHighlightEffectOffset);
        bounds.shadowOutset = draw.glass.sdfShadowOutset;
        bounds.shadowOffsetX = draw.glass.sdfShadowOffset.x;
        bounds.shadowOffsetY = draw.glass.sdfShadowOffset.y;
        bounds.ringOutset = draw.glass.sdfRingOutset;
        bounds.ringOffsetX = draw.glass.sdfRingOffset.x;
        bounds.ringOffsetY = draw.glass.sdfRingOffset.y;
        emitSDFBounds(shapeField->elements.front(), shapeField->padding, bounds, geometry);
    } else {
        // The texture path's quad: the layer's bounds (here in pixels over the mapping's scale) grown as
        // `render` grows them, in target pixels.
        const GlassRect bounds{
            inputRegion.frameMinPx[0] / pixelsX,
            inputRegion.frameMinPx[1] / pixelsY,
            (inputRegion.frameMaxPx[0] - inputRegion.frameMinPx[0]) / pixelsX,
            (inputRegion.frameMaxPx[1] - inputRegion.frameMinPx[1]) / pixelsY,
        };
        const auto quad = glassBackgroundTextureQuad(in, bounds);
        geometry.quad = {
            (float)(quad.x * pixelsX),
            (float)(quad.y * pixelsY),
            (float)((quad.x + quad.width) * pixelsX),
            (float)((quad.y + quad.height) * pixelsY),
        };
    }

    SurfaceRef output = backend.drawGlassBackground(draw);
    if (!output) {
        return std::nullopt;
    }
    diagnostics.reset();
    return FilterOutput{output, colorEncoding()};
}

std::optional<FilterOutput> drawGlassForeground(
    const GlassForegroundFilter &filter,
    const FilterInputs &inputs,
    FilterChainBackend &backend,
    DiagnosticGate &diagnostics
) {
    const auto input = inputs.result;
    if (!filter.shape() || !input || !input->surface || input->encoding.kind != RenderContentKind::Color) {
        diagnostics.report(DiagnosticLevel::Error, "GlassForegroundFilter", "requires a color input and a bound SDF shape");
        return std::nullopt;
    }
    const auto shape = inputs.sourceForLayer(filter.shape());
    if (shape && shape->encoding.kind != RenderContentKind::Field) {
        diagnostics.report(DiagnosticLevel::Error, "GlassForegroundFilter", "shape must produce a distance field");
        return std::nullopt;
    }
    const RenderContext &context = backend.context();
    const double renderScale = context.renderScale;
    GlassForegroundFilterDraw draw;
    draw.input = input;
    draw.shape = shape;
    auto &geometry = draw.geometry;
    geometry.field = shape ? sdfFieldRead(*shape, renderScale) : SDFFieldRead{};
    // `render` draws nothing without a shape surface or an SDF.
    if (!geometry.field.present) {
        return std::nullopt;
    }
    draw.sdf = geometry.field.inlined != 0;
    const RenderContentRegion inputRegion = renderContentRegion(*input, renderScale);
    if (!(context.mapping.scaleX > 0) || !(context.mapping.scaleY > 0) || !(inputRegion.scaleX > 0) ||
        !(inputRegion.frameMaxPx[0] > inputRegion.frameMinPx[0]) || !(inputRegion.frameMaxPx[1] > inputRegion.frameMinPx[1])) {
        return std::nullopt;
    }
    const double pixelsX = renderScale * context.mapping.scaleX;
    const double pixelsY = renderScale * context.mapping.scaleY;

    // Modeled source surface size (each side of a new capture rounded up to 64 pixels), with texel
    // (0, 0) at the capture origin.
    Size surface = input->sourceSurfaceSize;
    if (!(surface.width > 0) || !(surface.height > 0)) {
        surface = sourceSurfaceSize({inputRegion.sourcePixelWidth, inputRegion.sourcePixelHeight});
    }
    if (!(surface.width > 0) || !(surface.height > 0)) {
        return std::nullopt;
    }
    const float surfaceWidth = (float)surface.width;
    const float surfaceHeight = (float)surface.height;
    const auto textureSize = allocatedSize(input->surface);

    // Source surface UV mapping: texel coordinate normalized by surface size in top-down y-down coordinates.
    const float frameWidth = inputRegion.frameMaxPx[0] - inputRegion.frameMinPx[0];
    const float frameHeight = inputRegion.frameMaxPx[1] - inputRegion.frameMinPx[1];
    const float texelsPerPixelX = (inputRegion.atlasRectPx[2] - inputRegion.atlasRectPx[0]) / frameWidth;
    const float texelsPerPixelY = (inputRegion.atlasRectPx[3] - inputRegion.atlasRectPx[1]) / frameHeight;
    const float texelOriginX = inputRegion.atlasRectPx[0] - inputRegion.frameMinPx[0] * texelsPerPixelX;
    const float texelOriginY = inputRegion.atlasRectPx[1] - inputRegion.frameMinPx[1] * texelsPerPixelY;
    geometry.sourceMap = {
        texelsPerPixelX / surfaceWidth,
        texelsPerPixelY / surfaceHeight,
        texelOriginX / surfaceWidth,
        texelOriginY / surfaceHeight,
    };
    // Map normalized source coordinates into the input texture, clamped half a texel inside its valid rect.
    geometry.sourceTextureMap = {surfaceWidth / textureSize[0], surfaceHeight / textureSize[1], 0, 0};
    const float halfX = 0.5f / textureSize[0];
    const float halfY = 0.5f / textureSize[1];
    geometry.sourceClamp = {
        inputRegion.sampleRect[0] + halfX,
        inputRegion.sampleRect[1] + halfY,
        inputRegion.sampleRect[2] - halfX,
        inputRegion.sampleRect[3] - halfY,
    };

    // Linear transform from shape points to destination pixels (y-down) and source scale in texels per pixel.
    GlassForegroundContext glassContext;
    glassContext.transform = {pixelsX, 0, 0, pixelsY};
    glassContext.sourceScale = (float)(1 / inputRegion.scaleX);
    glassContext.sourceWidth = (int)surface.width;
    glassContext.sourceHeight = (int)surface.height;
    draw.params = glassForegroundRender(filter.inputs(), glassContext);

    if (draw.sdf) {
        const auto shapeField = sdfField(*filter.shape());
        if (!shapeField || shapeField->elements.empty()) {
            return std::nullopt;
        }
        emitSDFBounds(shapeField->elements.front(), shapeField->padding, SDFBoundsArguments{}, geometry);
    } else {
        // Shape-texture path: map shape surface coordinates and draw over the source rectangle.
        if (!shape->surface) {
            return std::nullopt;
        }
        mapShapeSurface(geometry.field, allocatedSize(shape->surface), geometry);
        geometry.quad = {inputRegion.frameMinPx[0], inputRegion.frameMinPx[1], inputRegion.frameMaxPx[0], inputRegion.frameMaxPx[1]};
    }

    SurfaceRef output = backend.drawGlassForeground(draw);
    if (!output) {
        return std::nullopt;
    }
    diagnostics.reset();
    return FilterOutput{output, colorEncoding()};
}

} // namespace ipr::rendering
