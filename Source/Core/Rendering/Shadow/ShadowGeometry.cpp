//
//  Created by ktiays on 2026/10/7.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Shadow/ShadowGeometry.h"
#include "Rendering/ContinuousCorner.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

namespace ipr::rendering {
namespace {

// Compact degree-7 Bernstein-weight polynomials in tau = corner / (corner + 4 * sigma) on [0, 1],
// independently fitted by 2D Gauss-Legendre convolution of the circular corner (index 0) and the
// 20-degree G^2/G^3 + 50-degree circular-arc continuous corner (index 1).
constexpr float kShadowRatioScale = 4.0f;
constexpr float kShadowCornerPolynomials[2][5][8] = {
    {
        {0.0191676f, 0.1870406f, -1.4545730f, 7.0212154f, -20.4702001f, 32.8906868f, -25.9944769f, 7.8012209f},
        {0.0937299f, 0.0365183f, 1.2961980f, -11.3575247f, 39.8206744f, -66.1957691f, 51.0315223f, -14.7253455f},
        {0.1057264f, 0.3736347f, -1.6127500f, 6.4153352f, -19.1711552f, 28.9545887f, -20.5678637f, 5.5023098f},
        {0.1177442f, 0.3083714f, -0.5428467f, -0.1693597f, -0.3297141f, 2.1649016f, -2.3477137f, 0.7986701f},
        {-0.0444171f, 0.4263703f, -1.0986087f, 8.9647166f, -30.2954364f, 45.6505051f, -32.9494732f, 9.3398580f},
    },
    {
        {0.0193714f, 0.2338124f, -1.7923563f, 7.0520800f, -15.6476917f, 19.4334629f, -12.5121757f, 3.2432386f},
        {0.0932592f, 0.1691184f, -0.4373667f, -1.1797646f, 7.9265555f, -14.5295266f, 11.3382430f, -3.2744849f},
        {0.1060163f, 0.4964233f, -1.4702460f, 2.5275976f, -3.5101297f, 3.4495023f, -1.9370701f, 0.4547484f},
        {0.1177354f, 0.4701388f, -1.1244995f, 1.0791054f, -0.8594608f, 1.0644893f, -0.9303027f, 0.3064336f},
        {-0.0445481f, 0.6337926f, -2.0592933f, 11.6063711f, -36.7092943f, 57.6456839f, -44.1845143f, 13.2417353f},
    },
};

constexpr double kShoulderAngleRadians = 20.0 * std::numbers::pi / 180.0;
constexpr double kCenterArcAngleRadians = 50.0 * std::numbers::pi / 180.0;
constexpr double kContinuousArcRadius = 0.90;
constexpr double kShadowGaussianBorderSigmas = 3.0;

// Builds symmetric 3-segment cubic Bezier coordinates for a 90-degree circular arc split at
// 20 / 50 / 20 degrees so circular and continuous corners share matching segment breakpoints.
const std::array<double, 10> &circularCornerControlPoints() {
    static const std::array<double, 10> kPoints = [] {
        const double sinAlpha = std::sin(kShoulderAngleRadians);
        const double cosAlpha = std::cos(kShoulderAngleRadians);
        const double shoulderHandle = (4.0 / 3.0) * std::tan(kShoulderAngleRadians * 0.25);
        const double centerHandle = (4.0 / 3.0) * std::tan(kCenterArcAngleRadians * 0.25);
        return std::array<double, 10>{
            1.0,
            1.0 - shoulderHandle,
            1.0 - sinAlpha + shoulderHandle * cosAlpha,
            1.0 - sinAlpha,
            1.0 - sinAlpha - centerHandle * cosAlpha,
            1.0 - cosAlpha + centerHandle * sinAlpha,
            1.0 - cosAlpha,
            1.0 - cosAlpha - shoulderHandle * sinAlpha,
            0.0,
            0.0,
        };
    }();
    return kPoints;
}

// Builds symmetric 3-segment cubic Bezier coordinates for the curvature-continuous corner:
// two 20-degree G^2/G^3 cubic shoulders joined to a central 50-degree circular arc of radius 0.90.
const std::array<double, 10> &continuousCornerControlPoints() {
    static const std::array<double, 10> kPoints = [] {
        const double sinAlpha = std::sin(kShoulderAngleRadians);
        const double cosAlpha = std::cos(kShoulderAngleRadians);
        const double center = 1.0 - (1.0 - kContinuousArcRadius) / std::numbers::sqrt2;
        const double joinX = center - kContinuousArcRadius * sinAlpha;
        const double joinY = center - kContinuousArcRadius * cosAlpha;
        const double shoulderHandle = joinY / sinAlpha;
        const double x2 = joinX + shoulderHandle * cosAlpha;
        const double x1 = x2 + 1.5 * shoulderHandle * shoulderHandle / (kContinuousArcRadius * sinAlpha);
        const double arcHandle = (4.0 / 3.0) * std::tan(kCenterArcAngleRadians * 0.25) * kContinuousArcRadius;
        return std::array<double, 10>{
            kContinuousCornerExpansion,
            x1,
            x2,
            joinX,
            joinX - arcHandle * cosAlpha,
            joinY + arcHandle * sinAlpha,
            joinY,
            0.0,
            0.0,
            0.0,
        };
    }();
    return kPoints;
}

struct MergedShadowAxis {
    std::vector<double> positions;
    std::vector<float> primary;
    std::vector<float> source;
    /// Source interval index [0..4] for each cell span [i, i + 1]:
    /// 0 = before source, 1 = leading corner, 2 = interior core, 3 = trailing corner, 4 = after source.
    std::vector<int> sourceSpan;
};

float samplePiecewiseLinear(const std::array<double, 4> &knots, const std::array<float, 4> &values, double x) {
    if (x <= knots[0]) {
        const double denom = knots[1] - knots[0];
        return denom > 0.0 ? static_cast<float>(values[0] + (x - knots[0]) * (values[1] - values[0]) / denom) : values[0];
    }
    if (x >= knots[3]) {
        const double denom = knots[3] - knots[2];
        return denom > 0.0 ? static_cast<float>(values[3] + (x - knots[3]) * (values[3] - values[2]) / denom) : values[3];
    }
    for (size_t i = 0; i < 3; ++i) {
        if (x <= knots[i + 1]) {
            const double denom = knots[i + 1] - knots[i];
            const double t = denom > 0.0 ? std::clamp((x - knots[i]) / denom, 0.0, 1.0) : 0.0;
            return static_cast<float>(values[i] + (values[i + 1] - values[i]) * t);
        }
    }
    return values[3];
}

int classifySourceInterval(const std::array<double, 4> &sourceKnots, double midpoint) {
    int span = 0;
    while (span < 4 && midpoint > sourceKnots[static_cast<size_t>(span)]) {
        ++span;
    }
    return span;
}

MergedShadowAxis mergeAxisGrid(
    const std::array<double, 4> &primaryPos,
    const std::array<double, 4> &sourcePos,
    const std::array<float, 4> &primaryUV,
    const std::array<float, 4> &sourceUV
) {
    std::vector<double> knots(primaryPos.begin(), primaryPos.end());
    for (const double s : sourcePos) {
        if (s > primaryPos[0] && s < primaryPos[3]) {
            knots.push_back(s);
        }
    }
    std::sort(knots.begin(), knots.end());

    MergedShadowAxis axis;
    axis.positions.reserve(knots.size());
    for (const double pos : knots) {
        if (!axis.positions.empty() && pos == axis.positions.back()) {
            continue;
        }
        axis.positions.push_back(pos);
        axis.primary.push_back(samplePiecewiseLinear(primaryPos, primaryUV, pos));
        axis.source.push_back(samplePiecewiseLinear(sourcePos, sourceUV, pos));
    }
    if (axis.positions.size() >= 2) {
        axis.sourceSpan.reserve(axis.positions.size() - 1);
        for (size_t i = 0; i + 1 < axis.positions.size(); ++i) {
            const double mid = 0.5 * (axis.positions[i] + axis.positions[i + 1]);
            axis.sourceSpan.push_back(classifySourceInterval(sourcePos, mid));
        }
    }
    return axis;
}

bool cellOccludedBySource(int xSpan, int ySpan, bool filtered) {
    if (xSpan == 2 && ySpan == 2) {
        return true;
    }
    if (!filtered) {
        return false;
    }
    const bool xInsideSource = xSpan >= 1 && xSpan <= 3;
    const bool yInsideSource = ySpan >= 1 && ySpan <= 3;
    return (xSpan == 2 && yInsideSource) || (ySpan == 2 && xInsideSource);
}

} // namespace

std::vector<ShadowPart>
shadowAnalyticParts(const ShadowGeometry &g, bool inverted, bool punchout, bool filtered) {
    std::vector<ShadowPart> parts;
    if (g.kind == ShadowGeometryKind::Path) {
        return parts;
    }
    const bool rounded = g.kind == ShadowGeometryKind::RoundedAnalytic;
    auto add = [&](double left,
                   double top,
                   double right,
                   double bottom,
                   float u0,
                   float v0,
                   float u1,
                   float v1,
                   float s0,
                   float t0,
                   float s1,
                   float t1,
                   bool solid) {
        if (right > left && bottom > top) {
            parts.push_back(
                {{left, top, right - left, bottom - top},
                 {u0, v0, u1 - u0, v1 - v0},
                 {s0, t0, s1 - s0, t1 - t0},
                 solid}
            );
        }
    };
    if (punchout && rounded) {
        const MergedShadowAxis x = mergeAxisGrid(g.x, g.sourceX, g.u, g.sourceU);
        const MergedShadowAxis y = mergeAxisGrid(g.y, g.sourceY, g.v, g.sourceV);
        for (size_t j = 0; j < y.sourceSpan.size(); ++j) {
            for (size_t i = 0; i < x.sourceSpan.size(); ++i) {
                if (!cellOccludedBySource(x.sourceSpan[i], y.sourceSpan[j], filtered)) {
                    add(x.positions[i],
                        y.positions[j],
                        x.positions[i + 1],
                        y.positions[j + 1],
                        x.primary[i],
                        y.primary[j],
                        x.primary[i + 1],
                        y.primary[j + 1],
                        x.source[i],
                        y.source[j],
                        x.source[i + 1],
                        y.source[j + 1],
                        false);
                }
            }
        }
        return parts;
    }
    if (rounded && !inverted) {
        add(g.x[1], g.y[1], g.x[2], g.y[2], 0, 0, 0, 0, 0, 0, 0, 0, true);
    }
    const Rect bounds = g.unoffsetBounds;
    for (size_t j = 0; j < 3; ++j) {
        for (size_t i = 0; i < 3; ++i) {
            if (i == 1 && j == 1 && (rounded || inverted)) {
                continue;
            }
            auto sourceX = [&](double value) -> float {
                return (value - bounds.origin.x) * (2.0f / bounds.size.width) - 1.0f;
            };
            auto sourceY = [&](double value) -> float {
                return (value - bounds.origin.y) * (2.0f / bounds.size.height) - 1.0f;
            };
            add(g.x[i],
                g.y[j],
                g.x[i + 1],
                g.y[j + 1],
                g.u[i],
                g.v[j],
                g.u[i + 1],
                g.v[j + 1],
                sourceX(g.x[i]),
                sourceY(g.y[j]),
                sourceX(g.x[i + 1]),
                sourceY(g.y[j + 1]),
                false);
        }
    }
    return parts;
}

Path shadowBoundsPath(Rect bounds, CornerRadii radii, CornerCurve curve) {
    Path path;
    const double width = bounds.size.width;
    const double height = bounds.size.height;
    if (!(width > 0 && height > 0)) {
        return path;
    }
    // Clockwise from top-left; each axis normalizes its two adjacent pairs.
    const double input[] = {radii.topLeft, radii.topRight, radii.bottomRight, radii.bottomLeft};
    double rx[4], ry[4];
    for (int i = 0; i < 4; ++i) {
        rx[i] = std::clamp(input[i], 0.0, width);
        ry[i] = std::clamp(input[i], 0.0, height);
    }
    auto normalize = [](double &a, double &b, double size) {
        if (a + b > size) {
            const double scale = size / (a + b);
            a *= scale;
            b *= scale;
        }
    };
    normalize(rx[0], rx[1], width);
    normalize(rx[2], rx[3], width);
    normalize(ry[0], ry[3], height);
    normalize(ry[1], ry[2], height);
    const auto &circular = circularCornerControlPoints();
    const auto &continuous = continuousCornerControlPoints();
    for (int corner = 0; corner < 4; ++corner) {
        const int horizontal = corner ^ 1;
        const int vertical = 3 - corner;
        double tx = 1;
        double ty = 1;
        if (curve == CornerCurve::Continuous) {
            tx = continuousCornerCircularBlend(width, rx[corner] + rx[horizontal]);
            ty = continuousCornerCircularBlend(height, ry[corner] + ry[vertical]);
        }
        double px[10], py[10];
        for (int i = 0; i < 10; ++i) {
            px[i] = continuous[i] + (circular[i] - continuous[i]) * tx;
            py[i] = continuous[i] + (circular[i] - continuous[i]) * ty;
        }
        auto point = [&](int index) -> path::Vec2 {
            const bool reverse = corner == 0 || corner == 2;
            const double x =
                (reverse ? (index <= 4 ? py : px)[9 - index] : (index <= 5 ? px : py)[index]) * rx[corner];
            const double y =
                (reverse ? (index <= 5 ? py : px)[index] : (index <= 4 ? px : py)[9 - index]) * ry[corner];
            return {
                bounds.origin.x + ((corner == 1 || corner == 2) ? width - x : x),
                bounds.origin.y + ((corner >= 2) ? height - y : y)
            };
        };
        if (corner == 0) {
            path.moveToPoint(point(0));
        } else {
            path.addLineToPoint(point(0));
        }
        for (int i = 0; i < 3; ++i) {
            path.addCurveToPoint(point(i * 3 + 3), point(i * 3 + 1), point(i * 3 + 2));
        }
    }
    path.closeSubpath();
    return path;
}

ShadowGeometry shadowGeometry(
    Rect bounds,
    CornerRadii radii,
    CornerCurve curve,
    float radius,
    Point offset,
    bool supportsRoundedAnalytic,
    bool preparePunchout
) {
    ShadowGeometry result;
    result.unoffsetBounds = bounds;
    const double sigma = radius;
    const double corner = radii.uniformRadius();
    const double border = sigma * kShadowGaussianBorderSigmas;
    const double reach = border + corner * (curve == CornerCurve::Continuous ? kContinuousCornerExpansion : 1.0);
    const bool rectangle =
        corner < 1 && bounds.size.width >= border * 2.0 && bounds.size.height >= border * 2.0;
    const bool analytic = corner > 0 && supportsRoundedAnalytic && reach + reach < bounds.size.width &&
                          reach + reach < bounds.size.height;
    if (rectangle) {
        result.kind = ShadowGeometryKind::RectangleLookup;
    } else if (analytic) {
        result.kind = ShadowGeometryKind::RoundedAnalytic;
    }
    if (result.kind == ShadowGeometryKind::Path) {
        result.path = shadowBoundsPath(bounds, radii, curve);
    }
    if (result.kind == ShadowGeometryKind::Path) {
        return result;
    }
    if (preparePunchout) {
        result.sourceKind = rectangle
            ? ShadowSourceKind::Rectangle
            : (curve == CornerCurve::Continuous ? ShadowSourceKind::Continuous : ShadowSourceKind::Circular);
        const double sourceRadius = corner * (curve == CornerCurve::Continuous ? kContinuousCornerExpansion : 1.0);
        const double sx = rectangle ? bounds.size.width * .5 : sourceRadius;
        const double sy = rectangle ? bounds.size.height * .5 : sourceRadius;
        result.sourceX = {
            bounds.origin.x,
            bounds.origin.x + sx,
            bounds.origin.x + bounds.size.width - sx,
            bounds.origin.x + bounds.size.width
        };
        result.sourceY = {
            bounds.origin.y,
            bounds.origin.y + sy,
            bounds.origin.y + bounds.size.height - sy,
            bounds.origin.y + bounds.size.height
        };
        result.sourceU = {-1, 0, 0, 1};
        result.sourceV = result.sourceU;
        if (curve == CornerCurve::Continuous && !rectangle) {
            const float tx = static_cast<float>(
                continuousCornerCircularBlendForExpandedRadius(bounds.size.width, sourceRadius)
            );
            const float ty = static_cast<float>(
                continuousCornerCircularBlendForExpandedRadius(bounds.size.height, sourceRadius)
            );
            result.sourceParameters = {tx, ty, tx, ty};
        }
    }
    const double x = bounds.origin.x + static_cast<float>(offset.x);
    const double y = bounds.origin.y + static_cast<float>(offset.y);
    const double inset = rectangle ? border : reach;
    result.x = {x - border, x + inset, x + bounds.size.width - inset, x + bounds.size.width + border};
    result.y = {y - border, y + inset, y + bounds.size.height - inset, y + bounds.size.height + border};
    const float outer = rectangle ? 1.0f : static_cast<float>((reach + border) / reach);
    const float inner = rectangle ? 0.0f : std::numeric_limits<float>::min();
    result.u = {outer, inner, inner, outer};
    result.v = result.u;
    if (rectangle) {
        return result;
    }
    const float tau =
        sigma > 0.0 ? static_cast<float>(corner / (corner + static_cast<double>(kShadowRatioScale) * sigma)) : 1.0f;
    const int curveIndex = curve == CornerCurve::Continuous ? 1 : 0;
    float w[5];
    for (int i = 0; i < 5; ++i) {
        const float *table = kShadowCornerPolynomials[curveIndex][i];
        float value = table[7];
        for (int j = 6; j >= 0; --j) {
            value = value * tau + table[j];
        }
        w[i] = value;
    }
    // Convert Bernstein weights w[0..3] of the degree-6 radial basis into monomial coefficients c[0..4].
    auto &c = result.coefficients;
    c[0] = 15.0f * (w[0] + w[2]) - 20.0f * w[1] - 5.0f * w[3];
    c[1] = -60.0f * w[0] + 60.0f * w[1] - 30.0f * w[2] + 6.0f * w[3];
    c[2] = 90.0f * w[0] - 60.0f * w[1] + 15.0f * w[2];
    c[3] = -60.0f * w[0] + 20.0f * w[1];
    c[4] = 15.0f * w[0];
    c[5] = static_cast<float>(reach / std::max(sigma * std::numbers::sqrt2, 0.5));
    c[6] = w[4] * c[5];
    return result;
}

bool shadowSourceFiltered(Point destinationOrigin, bool rectilinear) {
    if (!rectilinear) {
        return false;
    }
    const auto integral = [](double value) { return std::abs(std::round(value) - value) < .001; };
    return integral(destinationOrigin.x) || integral(destinationOrigin.y);
}

ShadowMesh shadowAnalyticMesh(const ShadowGeometry &geometry, bool filtered) {
    ShadowMesh result;
    const MergedShadowAxis x = mergeAxisGrid(geometry.x, geometry.sourceX, geometry.u, geometry.sourceU);
    const MergedShadowAxis y = mergeAxisGrid(geometry.y, geometry.sourceY, geometry.v, geometry.sourceV);
    if (x.positions.size() < 2 || y.positions.size() < 2) {
        return result;
    }
    const size_t columns = x.positions.size();
    const size_t rows = y.positions.size();
    for (size_t row = 0; row < rows; ++row) {
        for (size_t column = 0; column < columns; ++column) {
            result.vertices.push_back(
                {float(x.positions[column]),
                 float(y.positions[row]),
                 x.primary[column],
                 y.primary[row],
                 x.source[column],
                 y.source[row]}
            );
        }
    }
    const auto append = [&](size_t column, size_t row) {
        if (cellOccludedBySource(x.sourceSpan[column], y.sourceSpan[row], filtered)) {
            return;
        }
        const uint16_t a = static_cast<uint16_t>(row * columns + column);
        const uint16_t b = static_cast<uint16_t>(a + 1);
        const uint16_t c = static_cast<uint16_t>(b + columns);
        const uint16_t d = static_cast<uint16_t>(a + columns);
        result.indices.insert(result.indices.end(), {a, b, c, c, d, a});
    };
    for (size_t row = 0; row < y.sourceSpan.size(); ++row) {
        for (size_t column = 0; column < x.sourceSpan.size(); ++column) {
            append(column, row);
        }
    }
    return result;
}

ShadowMesh shadowRectangleMesh(Rect bounds, Point offset, float radius) {
    ShadowMesh result;
    const double sigma = radius;
    const double width = bounds.size.width;
    const double height = bounds.size.height;
    if (!(width > 0) || !(height > 0)) {
        return result;
    }
    const double offsetX = static_cast<float>(offset.x);
    const double offsetY = static_cast<float>(offset.y);
    const double x = bounds.origin.x + offsetX;
    const double y = bounds.origin.y + offsetY;
    const double border = sigma * kShadowGaussianBorderSigmas;
    const double span = border * 2.0;
    const double x0 = x - border;
    const double x1 = x0 + span;
    const double y0 = y - border;
    const double y1 = y0 + span;
    const std::array<double, 4> positionsX{x0, x1, width + x0, width + x1};
    const std::array<double, 4> positionsY{y0, y1, height + y0, height + y1};
    constexpr std::array<float, 4> primary{1, 0, 0, 1};
    constexpr float low = -1.0f;
    const double rangeX = 2.0 / width;
    const double rangeY = 2.0 / height;
    const double originX = std::trunc(x - offsetX);
    const double originY = std::trunc(y - offsetY);
    std::array<float, 4> sourceX;
    std::array<float, 4> sourceY;
    for (size_t index = 0; index < 4; ++index) {
        sourceX[index] = static_cast<float>((positionsX[index] - originX) * rangeX + low);
        sourceY[index] = static_cast<float>((positionsY[index] - originY) * rangeY + low);
    }
    for (size_t row = 0; row < 4; ++row) {
        for (size_t column = 0; column < 4; ++column) {
            result.vertices.push_back(
                {static_cast<float>(positionsX[column]),
                 static_cast<float>(positionsY[row]),
                 primary[column],
                 primary[row],
                 sourceX[column],
                 sourceY[row]}
            );
        }
    }
    constexpr std::array<std::array<uint16_t, 4>, 9> quads{
        {{0, 1, 5, 4},
         {3, 7, 6, 2},
         {10, 11, 15, 14},
         {9, 13, 12, 8},
         {1, 2, 6, 5},
         {4, 5, 9, 8},
         {6, 7, 11, 10},
         {9, 10, 14, 13},
         {5, 6, 10, 9}}
    };
    for (const auto &quad : quads) {
        result.indices.insert(result.indices.end(), {quad[0], quad[1], quad[2], quad[2], quad[3], quad[0]});
    }
    return result;
}

} // namespace ipr::rendering
