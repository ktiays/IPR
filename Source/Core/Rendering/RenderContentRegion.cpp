//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RenderContentRegion.h"
#include <cmath>

namespace ipr::rendering {

RenderContentRegion renderContentRegion(const RenderContent &content, double renderScale) {
    RenderContentRegion region;
    const auto &frame = content.frame;
    const auto &atlasRect = content.atlasRect;
    const auto &sampleRect = content.sampleRect;
    const auto &surface = content.surface;
    const double textureWidth = surface ? (double)surface->description().allocatedWidth : 0.0;
    const double textureHeight = surface ? (double)surface->description().allocatedHeight : 0.0;
    region.frameMinPx = {(float)(minX(frame) * renderScale), (float)(minY(frame) * renderScale)};
    region.frameMaxPx = {(float)(maxX(frame) * renderScale), (float)(maxY(frame) * renderScale)};
    region.atlasRect = {(float)minX(atlasRect), (float)minY(atlasRect), (float)maxX(atlasRect), (float)maxY(atlasRect)};
    region.sampleRect = {(float)minX(sampleRect), (float)minY(sampleRect), (float)maxX(sampleRect), (float)maxY(sampleRect)};
    region.atlasRectPx = {
        (float)(minX(atlasRect) * textureWidth),
        (float)(minY(atlasRect) * textureHeight),
        (float)(maxX(atlasRect) * textureWidth),
        (float)(maxY(atlasRect) * textureHeight),
    };
    region.sampleRectPx = {
        (float)std::round(minX(sampleRect) * textureWidth),
        (float)std::round(minY(sampleRect) * textureHeight),
        (float)std::round(maxX(sampleRect) * textureWidth),
        (float)std::round(maxY(sampleRect) * textureHeight),
    };
    region.sourcePixelWidth = std::fabs(atlasRect.size.width) * textureWidth;
    region.sourcePixelHeight = std::fabs(atlasRect.size.height) * textureHeight;
    region.framePixelWidth = std::fabs(frame.size.width) * renderScale;
    region.framePixelHeight = std::fabs(frame.size.height) * renderScale;
    region.scaleX = region.sourcePixelWidth > 0 ? region.framePixelWidth / region.sourcePixelWidth : 0;
    region.scaleY = region.sourcePixelHeight > 0 ? region.framePixelHeight / region.sourcePixelHeight : 0;
    return region;
}

SDFFieldRead sdfFieldRead(const RenderContent &content, double renderScale) {
    SDFFieldRead input;
    if (content.encoding.kind != RenderContentKind::Field || content.encoding.empty || content.state != RenderState::Ready) {
        return input;
    }
    input.present = 1;
    const auto region = renderContentRegion(content, renderScale);
    input.frameMin = region.frameMinPx;
    input.frameMax = region.frameMaxPx;
    if (!content.sdfElement) {
        input.atlasRectPx = region.atlasRectPx;
        input.sampleRectPx = region.sampleRectPx;
        return input;
    }
    // Pass pixel p → its place in the entry's texture coordinates, which for an inlined element span
    // `element.frame` (the region the map was made for; a crop moves `atlasRect` with the frame) → the
    // element's target point q → the element's centered point × s.
    const auto &element = *content.sdfElement;
    const double frameWidth = double(region.frameMaxPx[0] - region.frameMinPx[0]);
    const double frameHeight = double(region.frameMaxPx[1] - region.frameMinPx[1]);
    if (!(frameWidth > 0) || !(frameHeight > 0)) {
        input.present = 0;
        return input;
    }
    const double sx = content.atlasRect.size.width / frameWidth * element.frame.size.width;
    const double sy = content.atlasRect.size.height / frameHeight * element.frame.size.height;
    const double ox = element.frame.origin.x + content.atlasRect.origin.x * element.frame.size.width - double(region.frameMinPx[0]) * sx;
    const double oy = element.frame.origin.y + content.atlasRect.origin.y * element.frame.size.height - double(region.frameMinPx[1]) * sy;
    const auto &m = element.targetToElement;
    input.inlined = 1;
    input.elementMatrix = {(float)(m[0] * sx), (float)(m[1] * sx), (float)(m[2] * sy), (float)(m[3] * sy)};
    input.elementOffset = {(float)(m[0] * ox + m[2] * oy + m[4]), (float)(m[1] * ox + m[3] * oy + m[5])};
    input.halfSize = {(float)element.halfSize[0], (float)element.halfSize[1]};
    input.radii = {(float)element.radii[0], (float)element.radii[1], (float)element.radii[2], (float)element.radii[3]};
    input.gradientMatrix = {
        (float)element.gradientMatrix[0],
        (float)element.gradientMatrix[1],
        (float)element.gradientMatrix[2],
        (float)element.gradientMatrix[3],
    };
    input.blend = {(float)element.blend[0], (float)element.blend[1]};
    input.ovalization = (float)element.ovalization;
    input.perCorner = element.perCorner ? 1 : 0;
    return input;
}

} // namespace ipr::rendering
