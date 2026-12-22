//
//  Created by ktiays on 2026/10/6.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BlurPassSequence.h"
#include "Rendering/ContextMapping.h"
#include "Scene/Layer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include <array>
#include <optional>
#include <vector>

namespace ipr::rendering {

inline constexpr double kSDFGaussianExpansion = 3.0;

/// Maximum SDF inner/outer padding distance (4096 pt) used when a field is blurred or blends
/// multiple elements.
inline constexpr double kSDFPaddingLimit = 4096;

/// How far beyond the elements (`outer`) and how deep inside them (`inner`) the field is drawn,
/// in layer points: smoothness plus 3.0 * gaussianRadius plus the effect reach, shifted by
/// `effectOffset`.
struct SDFPadding {
    double outer = 0;
    double inner = 0;
};

SDFPadding sdfPadding(const SDFLayer &layer);

/// A 2D affine map: (x, y) maps to (a x + c y + tx, b x + d y + ty).
struct SDFAffine {
    double a = 1;
    double b = 0;
    double c = 0;
    double d = 1;
    double tx = 0;
    double ty = 0;

    Point apply(Point p) const { return {a * p.x + c * p.y + tx, b * p.x + d * p.y + ty}; }
};

/// How an element's draw combines with the field already drawn: the first element, and one whose padded
/// rectangle meets no earlier one, is written; one that meets an earlier one is united with it; a subtraction
/// always reads the field.
enum class SDFElementBlend : uint8_t {
    Write,
    Union,
    Subtraction,
};

struct SDFElement {
    /// Element bounds coordinates to the SDF layer's bounds coordinates.
    SDFAffine placement;
    /// The element's bounds, standardized.
    Rect rect;
    /// s = det / (the larger column length) of the placement's linear part.
    double distanceScale = 1;
    /// (d, −b, −c, a) / m: turns the element's gradient into the SDF layer's orientation.
    std::array<double, 4> gradientMatrix{1, 0, 0, 1};
    /// Half size × s.
    std::array<double, 2> halfSize{};
    /// Corner radii × s (at least 0.01 × s each), by quadrant of the element's centered point:
    /// (+x, +y), (−x, +y), (+x, −y), (−x, −y), each negated for a continuous curve.
    std::array<double, 4> radii{};
    /// Whether the four corner radii differ.
    bool perCorner = false;
    /// For a uniform radius: the blend toward a circular corner per axis, 1 for a circular curve.
    std::array<double, 2> blend{1, 1};
    double ovalization = 0;
    SDFElementBlend blendMode = SDFElementBlend::Write;
    /// The quad drawn: the rectangle grown by the outer padding / s, in the SDF layer's points, in
    /// the order (minX, minY), (maxX, minY), (maxX, maxY), (minX, maxY) of the element's rectangle.
    std::array<Point, 4> quad{};
    /// The element's interpolated coordinate at those corners: its centered point × s.
    std::array<Point, 4> quadCoordinates{};
    /// The element's domain: the bounding box of its placed rectangle grown by the outer padding,
    /// in the SDF layer's points.
    Rect domain;
    bool antialiasesEdges = false;
    /// Drawn in nine parts on a 4 × 4 grid: the grid lines
    /// are inset from the quad's edges by `partInset` (× s) per axis, the four corner cells are drawn
    /// with the element's corner function and the four edge cells with the box function; otherwise
    /// the quad is one part.
    bool nineParts = false;
    std::array<double, 2> partInset{};
    /// The nine-part centre is drawn, with the box function, only while the largest corner is
    /// shallower than the depth an effect reads.
    bool drawsCenter = true;
};

/// The field of an SDF layer: its elements in drawing order and its extent.
struct SDFField {
    std::vector<SDFElement> elements;
    SDFPadding padding;
    /// The union of the elements' domains, in the SDF layer's points.
    std::optional<Rect> domain;
    bool inlinesElement = false;
};

struct SDFInlineElement {
    /// (a, b, c, d, tx, ty): a target point (x, y) maps to (a x + c y + tx, b x + d y + ty).
    std::array<double, 6> targetToElement{1, 0, 0, 1, 0, 0};
    /// The target rectangle the map was made for (the field's region there): a reader whose copy of
    /// the entry was moved or resized into its own target maps its points back through it.
    Rect frame;
    std::array<double, 2> halfSize{};
    std::array<double, 4> radii{};
    bool perCorner = false;
    std::array<double, 2> blend{1, 1};
    double ovalization = 0;
    std::array<double, 4> gradientMatrix{1, 0, 0, 1};
};

/// `element` read in a target whose points are the SDF layer's under `mapping`.
SDFInlineElement sdfInlineElement(const SDFElement &element, const ContextMapping &mapping);

std::optional<SDFField> sdfField(const SDFLayer &layer, std::optional<SDFPadding> padding = std::nullopt);

std::optional<Rect> sdfRasterDomain(const SDFField &field, const ContextMapping &mapping, double renderScale);

Size sdfFieldRenderExtent(
    const SDFField &field,
    const ContextMapping &mapping,
    double renderScale,
    Size drawablePixelSize,
    size_t allocatedWidth,
    size_t allocatedHeight
);

/// Whether an effect divides distances by the gradient's length (true when blurred or combining
/// multiple elements).
bool sdfEffectNormalizesDistance(const SDFField &field, const SDFLayer &layer);

BlurPassSequence sdfGaussianBlurSequence(
    float sigmaX,
    float sigmaY,
    const PixelBounds &fieldBounds,
    int32_t fieldAllocatedWidth,
    int32_t fieldAllocatedHeight,
    const PixelBounds &domain,
    const BlurCapabilities &capabilities
);

inline constexpr int kSDFEffectInputPadding = 1;

inline double sdfClampedUnit(double value) {
    return value > 1 ? 1 : (value >= 0 ? value : 0);
}

} // namespace ipr::rendering
