//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SDFDraw.h"
#include "Scene/SDFLayer.h"
#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace ipr::rendering {

namespace {

using Float2 = std::array<float, 2>;

std::array<float, 2> floats(const std::array<double, 2> &value) {
    return {(float)value[0], (float)value[1]};
}

std::array<float, 4> floats(const std::array<double, 4> &value) {
    return {(float)value[0], (float)value[1], (float)value[2], (float)value[3]};
}

/// The pixel of an element's coordinate (x, y): the quad is the affine image of the element's coordinate
/// rectangle, a coordinate mapping to the quad by its fractions along the quad's two edges, then through the
/// context's mapping into the surface's pixels.
class ElementPixels {
public:
    ElementPixels(const SDFElement &element, const ContextMapping &mapping, double renderScale)
        : element_(element), mapping_(mapping), renderScale_(renderScale) {}

    Float2 operator()(double x, double y) const {
        const auto &q = element_.quad;
        const auto &c = element_.quadCoordinates;
        const double u = (x - c[0].x) / (c[1].x - c[0].x);
        const double v = (y - c[0].y) / (c[3].y - c[0].y);
        const Point point{q[0].x + u * (q[1].x - q[0].x) + v * (q[3].x - q[0].x), q[0].y + u * (q[1].y - q[0].y) + v * (q[3].y - q[0].y)};
        const Point mapped = mapping_.apply(point);
        return {(float)(mapped.x * renderScale_), (float)(mapped.y * renderScale_)};
    }

private:
    const SDFElement &element_;
    const ContextMapping &mapping_;
    double renderScale_;
};

bool clipAxisAlignedQuad(Float2 &minimum, Float2 &maximum, Float2 &minimumCoordinate, Float2 &maximumCoordinate, Float2 clip) {
    if (!(maximum[0] > 0) || !(clip[0] > minimum[0]) || !(maximum[1] > 0) || !(clip[1] > minimum[1])) {
        return false;
    }
    if (minimum[0] < 0) {
        const float fraction = (float)((0.0 - minimum[0]) / (double)(maximum[0] - minimum[0]));
        minimumCoordinate[0] += (maximumCoordinate[0] - minimumCoordinate[0]) * fraction;
        minimum[0] = 0;
    }
    if (clip[0] < maximum[0]) {
        const float fraction = (float)(((double)maximum[0] - clip[0]) / (double)(maximum[0] - minimum[0]));
        maximumCoordinate[0] += (minimumCoordinate[0] - maximumCoordinate[0]) * fraction;
        maximum[0] = clip[0];
    }
    if (minimum[1] < 0) {
        const float fraction = (float)((0.0 - minimum[1]) / (double)(maximum[1] - minimum[1]));
        minimumCoordinate[1] += (maximumCoordinate[1] - minimumCoordinate[1]) * fraction;
        minimum[1] = 0;
    }
    if (clip[1] < maximum[1]) {
        const float fraction = (float)(((double)maximum[1] - clip[1]) / (double)(maximum[1] - minimum[1]));
        maximumCoordinate[1] += (minimumCoordinate[1] - maximumCoordinate[1]) * fraction;
        maximum[1] = clip[1];
    }
    return true;
}

/// A one-part element's triangles: an axis-aligned quad cut to the clip, any other quad whole.
std::vector<SDFElementVertex> elementVertices(const SDFElement &element, const ElementPixels &pixel, Float2 clip) {
    const auto &c = element.quadCoordinates;
    std::vector<SDFElementVertex> vertices;
    const double minX = std::min(c[0].x, c[1].x);
    const double maxX = std::max(c[0].x, c[1].x);
    const double minY = std::min(c[0].y, c[3].y);
    const double maxY = std::max(c[0].y, c[3].y);
    Float2 a = pixel(minX, minY);
    Float2 b = pixel(maxX, maxY);
    const Float2 side = pixel(maxX, minY);
    if (side[1] == a[1] && side[0] == b[0]) {
        Float2 ca = {(float)minX, (float)minY};
        Float2 cb = {(float)maxX, (float)maxY};
        // A mirrored axis runs from the larger pixel edge.
        if (a[0] > b[0]) {
            a = {b[0], a[1]};
            b = {pixel(minX, minY)[0], b[1]};
            ca = {cb[0], ca[1]};
            cb = {(float)minX, cb[1]};
        }
        if (a[1] > b[1]) {
            const float y = a[1];
            const float coordinate = ca[1];
            a = {a[0], b[1]};
            b = {b[0], y};
            ca = {ca[0], cb[1]};
            cb = {cb[0], coordinate};
        }
        if (!clipAxisAlignedQuad(a, b, ca, cb, clip)) {
            return vertices;
        }
        const SDFElementVertex corners[4] = {
            {{a[0], a[1]}, {ca[0], ca[1]}},
            {{b[0], a[1]}, {cb[0], ca[1]}},
            {{b[0], b[1]}, {cb[0], cb[1]}},
            {{a[0], b[1]}, {ca[0], cb[1]}},
        };
        // Emit two triangles (0, 1, 2) and (2, 3, 0) for the clipped quad.
        for (const int index : {0, 1, 2, 2, 3, 0}) {
            vertices.push_back(corners[index]);
        }
        return vertices;
    }
    if (!(maxX > minX) || !(maxY > minY)) {
        return vertices;
    }
    const SDFElementVertex corners[4] = {
        {pixel(minX, minY), {(float)minX, (float)minY}},
        {pixel(maxX, minY), {(float)maxX, (float)minY}},
        {pixel(maxX, maxY), {(float)maxX, (float)maxY}},
        {pixel(minX, maxY), {(float)minX, (float)maxY}},
    };
    for (const int index : {0, 1, 2, 0, 2, 3}) {
        vertices.push_back(corners[index]);
    }
    return vertices;
}

void appendNineParts(const SDFElement &element, const ElementPixels &pixel, SDFElementDraw &draw) {
    const auto &c = element.quadCoordinates;
    // The grid lines in the element's coordinate, from its minimum edge, in float as the grid's texture
    // coordinates are.
    const float minX = (float)c[0].x;
    const float maxX = (float)c[1].x;
    const float minY = (float)c[0].y;
    const float maxY = (float)c[3].y;
    const float insetX = (float)element.partInset[0];
    const float insetY = (float)element.partInset[1];
    const float xs[4] = {minX, minX + insetX, maxX - insetX, maxX};
    const float ys[4] = {minY, minY + insetY, maxY - insetY, maxY};
    SDFElementVertex grid[16];
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            grid[row * 4 + column] = {pixel(xs[column], ys[row]), {xs[column], ys[row]}};
        }
    }
    const auto append = [&](std::vector<SDFElementVertex> &vertices, std::initializer_list<int> cells) {
        const std::vector<int> indices(cells);
        for (size_t cell = 0; cell + 3 < indices.size(); cell += 4) {
            for (const size_t corner : {0, 1, 2, 2, 3, 0}) {
                vertices.push_back(grid[indices[cell + corner]]);
            }
        }
    };
    append(draw.vertices, {0, 1, 5, 4, 3, 7, 6, 2, 10, 11, 15, 14, 9, 13, 12, 8});
    append(draw.boxVertices, {1, 2, 6, 5, 4, 5, 9, 8, 6, 7, 11, 10, 9, 10, 14, 13});
    if (element.drawsCenter) {
        append(draw.boxVertices, {5, 6, 10, 9});
    }
}

std::array<float, 4> premultiplied(const Color &color) {
    return {(float)(color.red * color.alpha), (float)(color.green * color.alpha), (float)(color.blue * color.alpha), (float)color.alpha};
}

/// Schlick bias shaping parameter, `1 / amount - 2`.
float lobeBias(double amount) {
    return (float)(1.0 / amount - 2.0);
}

} // namespace

SDFFieldDraw sdfFieldDraw(
    const SDFField &field,
    const SDFLayer &layer,
    const RenderContext &context,
    size_t attachmentWidth,
    size_t attachmentHeight
) {
    SDFFieldDraw draw;
    draw.layer = &layer;
    draw.pixelWidth = (uint32_t)context.drawablePixelSize.width;
    draw.pixelHeight = (uint32_t)context.drawablePixelSize.height;
    const Size extent =
        sdfFieldRenderExtent(field, context.mapping, context.renderScale, context.drawablePixelSize, attachmentWidth, attachmentHeight);
    draw.scissorWidth = (uint32_t)extent.width;
    draw.scissorHeight = (uint32_t)extent.height;
    // The viewport is the whole attachment, which the pool may allocate larger than the drawable.
    const std::array<float, 2> targetSize = {(float)attachmentWidth, (float)attachmentHeight};
    draw.elements.reserve(field.elements.size());
    for (const auto &element : field.elements) {
        SDFElementDraw elementDraw;
        elementDraw.blendMode = element.blendMode;
        const ElementPixels pixel(element, context.mapping, context.renderScale);
        if (element.nineParts) {
            appendNineParts(element, pixel, elementDraw);
        } else {
            elementDraw.vertices = elementVertices(element, pixel, {(float)extent.width, (float)extent.height});
        }
        elementDraw.radii = floats(element.radii);
        elementDraw.gradientMatrix = floats(element.gradientMatrix);
        elementDraw.halfSize = floats(element.halfSize);
        elementDraw.cornerBlend = floats(element.blend);
        elementDraw.ovalization = (float)element.ovalization;
        elementDraw.perCorner = element.perCorner;
        // Clamp smooth-union width to a positive floor of 0.0001.
        elementDraw.smoothness = (float)std::max(layer.smoothness(), 0.0001);
        elementDraw.targetSize = targetSize;
        if (!elementDraw.vertices.empty() || !elementDraw.boxVertices.empty()) {
            draw.elements.push_back(std::move(elementDraw));
        }
    }
    return draw;
}

SDFEffectDraws sdfEffectDraws(
    const SDFEffectContent &effect,
    const SDFFieldRead &field,
    DestinationPrecision precision,
    bool copiesDraws
) {
    SDFEffectDraws draws;
    draws.field = field;
    // A colour effect is a surface of the frame, in its intermediate format.
    draws.format = intermediatePixelFormat(precision);
    const float effectOffset = (float)effect.offset;
    if (const auto *displacement = std::get_if<SDFGlassDisplacementEffect>(&effect.effect)) {
        draws.format = PixelFormat::RGBA16Float;
        SDFGlassDisplacementDraw values;
        values.parameters = {
            (float)displacement->height,
            (float)sdfClampedUnit(displacement->curvature),
            (float)effect.offset,
            (float)displacement->maskOffset,
        };
        values.rotation = {(float)std::cos(displacement->angle), (float)std::sin(displacement->angle)};
        draws.operations.push_back(values);
    } else if (const auto *highlight = std::get_if<SDFKeyFillHighlightEffect>(&effect.effect)) {
        if (precision == DestinationPrecision::Float16 || precision == DestinationPrecision::Float32 ||
            precision == DestinationPrecision::ExtendedRange) {
            draws.format = PixelFormat::RGBA16Float;
        }
        draws.blends = !copiesDraws;
        // Heights and spreads are scale * base + offset; diffuse lobes scale them again. Without diffuse
        // lobes one draw lights key and fill; with them a second draw lights diffuse key and fill, or a
        // single combined draw handles all four when fill directly opposes key.
        const double keyHeight = highlight->keyHeightOffset + highlight->keyHeightScale * highlight->keyHeight;
        const double keySpread = highlight->keySpreadOffset + highlight->keySpreadScale * highlight->keySpread;
        const double fillHeight = highlight->fillHeightOffset + highlight->fillHeightScale * highlight->fillHeight;
        const double fillSpread = highlight->fillSpreadOffset + highlight->fillSpreadScale * highlight->fillSpread;
        const double diffuseKeyHeight = highlight->diffuseHeightScale * keyHeight;
        const double diffuseFillHeight = highlight->diffuseHeightScale * fillHeight;
        const Float2 keyDirection = {(float)std::sin(highlight->keyAngle), (float)-std::cos(highlight->keyAngle)};
        const Float2 fillDirection = {(float)std::sin(highlight->fillAngle), (float)-std::cos(highlight->fillAngle)};
        const auto keyColor = premultiplied(highlight->keyColor);
        const auto fillColor = premultiplied(highlight->fillColor);
        const float curvature = (float)highlight->curvature;
        const float keyCosine = (float)std::cos(keySpread);
        const float fillCosine = (float)std::cos(fillSpread);
        const float diffuseKeyCosine = (float)std::cos(highlight->diffuseSpreadScale * keySpread);
        const float diffuseFillCosine = (float)std::cos(fillSpread * highlight->diffuseSpreadScale);
        const float diffuseKeyBias = lobeBias(highlight->diffuseAmountScale * highlight->keyAmount);
        const float diffuseFillBias = lobeBias(highlight->fillAmount * highlight->diffuseAmountScale);
        const auto lights = [&](float firstHeight, float firstCosine, float firstBias, float secondHeight, float secondCosine,
                                float secondBias) {
            SDFKeyFillHighlightDraw values;
            values.first = {firstHeight, firstCosine, firstBias, 0};
            values.second = {secondHeight, secondCosine, secondBias, 0};
            values.firstDirection = keyDirection;
            values.secondDirection = fillDirection;
            values.firstColor = keyColor;
            values.secondColor = fillColor;
            values.curvature = curvature;
            values.effectOffset = effectOffset;
            values.normalizesDistance = effect.normalizesDistance;
            return values;
        };
        const bool opposite =
            std::fabs(fillDirection[0] + keyDirection[0]) < 0.0001f && std::fabs(fillDirection[1] + keyDirection[1]) < 0.0001f;
        if (diffuseKeyHeight == 0 && diffuseFillHeight == 0) {
            draws.operations.push_back(lights(
                (float)keyHeight, keyCosine, lobeBias(highlight->keyAmount), (float)fillHeight, fillCosine, lobeBias(highlight->fillAmount)
            ));
        } else if (!opposite) {
            draws.operations.push_back(lights(
                (float)keyHeight, keyCosine, lobeBias(highlight->keyAmount), (float)fillHeight, fillCosine, lobeBias(highlight->fillAmount)
            ));
            draws.operations.push_back(lights(
                (float)diffuseKeyHeight, diffuseKeyCosine, diffuseKeyBias, (float)diffuseFillHeight, diffuseFillCosine, diffuseFillBias
            ));
        } else {
            SDFDiffuseKeyFillHighlightDraw values;
            values.key = {(float)keyHeight, keyCosine, lobeBias(highlight->keyAmount), 0};
            values.fill = {(float)fillHeight, fillCosine, lobeBias(highlight->fillAmount), 0};
            values.diffuseKey = {(float)diffuseKeyHeight, diffuseKeyCosine, diffuseKeyBias, 0};
            values.diffuseFill = {(float)diffuseFillHeight, diffuseFillCosine, diffuseFillBias, 0};
            values.keyColor = keyColor;
            values.fillColor = fillColor;
            values.keyDirection = keyDirection;
            values.curvature = curvature;
            values.effectOffset = effectOffset;
            values.normalizesDistance = effect.normalizesDistance;
            draws.operations.push_back(values);
        }
    } else {
        draws.operations.push_back(SDFVisualizationDraw{0.1f, effectOffset});
    }
    return draws;
}

namespace {

bool isEmptyBounds(const PixelBounds &rect) {
    return rect.width <= 0 || rect.height <= 0;
}

PixelBounds intersectBounds(const PixelBounds &a, const PixelBounds &b) {
    const int32_t x0 = std::max(a.x, b.x);
    const int32_t y0 = std::max(a.y, b.y);
    const int32_t x1 = std::min(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::min(a.y + a.height, b.y + b.height);
    if (x1 <= x0 || y1 <= y0) {
        return {};
    }
    return {x0, y0, x1 - x0, y1 - y0};
}

PixelBounds uniteBounds(const PixelBounds &a, const PixelBounds &b) {
    if (isEmptyBounds(a)) {
        return b;
    }
    if (isEmptyBounds(b)) {
        return a;
    }
    const int32_t x0 = std::min(a.x, b.x);
    const int32_t y0 = std::min(a.y, b.y);
    const int32_t x1 = std::max(a.x + a.width, b.x + b.width);
    const int32_t y1 = std::max(a.y + a.height, b.y + b.height);
    return {x0, y0, x1 - x0, y1 - y0};
}

PixelBounds elementPixelBounds(const SDFElementDraw &element, uint32_t scissorWidth, uint32_t scissorHeight) {
    if (scissorWidth == 0 || scissorHeight == 0) {
        return {};
    }
    bool any = false;
    float minX = 0;
    float minY = 0;
    float maxX = 0;
    float maxY = 0;
    const auto includeVertices = [&](const std::vector<SDFElementVertex> &vertices) {
        for (const auto &v : vertices) {
            if (!any) {
                minX = maxX = v.position[0];
                minY = maxY = v.position[1];
                any = true;
            } else {
                minX = std::min(minX, v.position[0]);
                minY = std::min(minY, v.position[1]);
                maxX = std::max(maxX, v.position[0]);
                maxY = std::max(maxY, v.position[1]);
            }
        }
    };
    includeVertices(element.vertices);
    includeVertices(element.boxVertices);
    if (!any) {
        return {};
    }
    const int32_t maxW = static_cast<int32_t>(scissorWidth);
    const int32_t maxH = static_cast<int32_t>(scissorHeight);
    // 1-pixel guard absorbs vertex-to-pixel rasterization edge rounding.
    const int32_t x0 = std::clamp(static_cast<int32_t>(std::floor(minX)) - 1, 0, maxW);
    const int32_t y0 = std::clamp(static_cast<int32_t>(std::floor(minY)) - 1, 0, maxH);
    const int32_t x1 = std::clamp(static_cast<int32_t>(std::ceil(maxX)) + 1, x0, maxW);
    const int32_t y1 = std::clamp(static_cast<int32_t>(std::ceil(maxY)) + 1, y0, maxH);
    if (x1 <= x0 || y1 <= y0) {
        return {};
    }
    return PixelBounds{x0, y0, x1 - x0, y1 - y0};
}

bool boundsOverlapAny(const PixelBounds &candidate, const std::vector<PixelBounds> &rects) {
    for (const PixelBounds &other : rects) {
        if (!isEmptyBounds(intersectBounds(candidate, other))) {
            return true;
        }
    }
    return false;
}

void addCopyRect(std::vector<PixelBounds> &rects, PixelBounds incoming) {
    if (isEmptyBounds(incoming)) {
        return;
    }
    // Coalesce overlapping copy rectangles so no pixel is copied twice within one blit step.
    bool merged = true;
    while (merged) {
        merged = false;
        for (size_t i = 0; i < rects.size(); ++i) {
            if (!isEmptyBounds(intersectBounds(rects[i], incoming))) {
                incoming = uniteBounds(rects[i], incoming);
                rects.erase(rects.begin() + static_cast<std::ptrdiff_t>(i));
                merged = true;
                break;
            }
        }
    }
    rects.push_back(incoming);
}

} // namespace

std::vector<SDFFieldPassBatch> sdfFieldPassBatches(const SDFFieldDraw &draw) {
    std::vector<SDFFieldPassBatch> batches;
    batches.emplace_back();
    if (draw.scissorWidth == 0 || draw.scissorHeight == 0) {
        return batches;
    }
    std::vector<PixelBounds> priorRects;
    std::vector<PixelBounds> passRects;
    for (size_t index = 0; index < draw.elements.size(); ++index) {
        const SDFElementDraw &element = draw.elements[index];
        const PixelBounds bounds = elementPixelBounds(element, draw.scissorWidth, draw.scissorHeight);
        if (isEmptyBounds(bounds)) {
            continue;
        }
        const bool isWrite = element.blendMode == SDFElementBlend::Write;
        const bool isUnion = element.blendMode == SDFElementBlend::Union;
        const bool overlapsPrior = boundsOverlapAny(bounds, priorRects);
        const bool overlapsPass = boundsOverlapAny(bounds, passRects);
        if (isWrite || (isUnion && !overlapsPrior && !overlapsPass)) {
            batches.back().steps.push_back({index, false});
            passRects.push_back(bounds);
            continue;
        }
        if (batches.back().needsCopy && !overlapsPass) {
            addCopyRect(batches.back().copyRects, bounds);
            batches.back().steps.push_back({index, true});
            passRects.push_back(bounds);
            continue;
        }
        priorRects.insert(priorRects.end(), passRects.begin(), passRects.end());
        passRects.clear();
        SDFFieldPassBatch next;
        next.needsCopy = true;
        addCopyRect(next.copyRects, bounds);
        next.steps.push_back({index, true});
        batches.push_back(std::move(next));
        passRects.push_back(bounds);
    }
    return batches;
}

} // namespace ipr::rendering
