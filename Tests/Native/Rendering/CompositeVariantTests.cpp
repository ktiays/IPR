//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/CompositeVariant.h"
#include "Rendering/ContinuousCorner.h"
#include "Rendering/SDFField.h"
#include <algorithm>
#include <cmath>
#include <random>

#include "Support/TestSupport.h"

using namespace ipr;
using namespace ipr::rendering;

namespace {

void opaqueCompositeSources() {
    RenderContentGeometry content;
    content.opacity = 1;
    CHECK(!compositeSourceIsOpaque(content, false));
    CHECK(compositeSourceIsOpaque(content, true));
    content.encoding.kind = RenderContentKind::Field;
    CHECK(!compositeSourceIsOpaque(content, true));
    content.encoding = colorEncoding();
    content.solidColor = std::array<double, 4>{1, 0, 0, 1};
    CHECK(compositeSourceIsOpaque(content, false));
    (*content.solidColor)[3] = 0.5;
    CHECK(!compositeSourceIsOpaque(content, true));
    (*content.solidColor)[3] = 1;
    content.opacity = 0.5;
    CHECK(!compositeSourceIsOpaque(content, true));
    content.opacity = 1;
    content.compositingMode = CompositingMode::DestinationOut;
    CHECK(!compositeSourceIsOpaque(content, true));
    content.compositingMode = CompositingMode::SourceOver;
    content.colorMatrix = ColorMatrix{};
    CHECK(!compositeSourceIsOpaque(content, true));
    content.colorMatrix.reset();
    content.sdfElement = SDFInlineElement{};
    CHECK(!compositeSourceIsOpaque(content, true));
    content.sdfElement.reset();
    // Source opacity alone does not authorize unblended clipped or antialiased pieces.
    std::vector<RoundedClip> clips(1);
    CHECK(compositeVariant(clips, UINT32_MAX, false) != CompositeVariant::Plain);
    CHECK(compositeVariant({}, 0, true) != CompositeVariant::Plain);
    CHECK(compositeVariant({}, 0, false) == CompositeVariant::Plain);
}

struct Float2 {
    float x;
    float y;
};

// Float replicas of the shader's clip functions (SDFMath.h `sdgBox` and `continuousBoxValue`,
// Shaders.metal `roundedClipTerm`), evaluated with the same operation order.
float sdgBoxValue(Float2 p, Float2 halfSize, float r) {
    const float wx = std::fabs(p.x) - (halfSize.x - r);
    const float wy = std::fabs(p.y) - (halfSize.y - r);
    const float g = std::max(wx, wy);
    const float qx = std::max(wx, 0.0f);
    const float qy = std::max(wy, 0.0f);
    const float l = std::sqrt(qx * qx + qy * qy);
    return g > 0.0f ? l - r : g - r;
}

float continuousBoxValue(Float2 p, Float2 halfSize, float radius, Float2 blend) {
    const float expandedRadius = static_cast<float>(kContinuousCornerExpansion) * radius;
    const float qx = std::fabs(p.x) - halfSize.x + expandedRadius;
    const float qy = std::fabs(p.y) - halfSize.y + expandedRadius;
    if (std::min(qx, qy) <= 0.0f) {
        return std::max(qx, qy) - expandedRadius;
    }
    const float ux = qx / expandedRadius;
    const float uy = qy / expandedRadius;
    const float t = std::min(ux, uy) / std::max(ux, uy);
    const float polynomial = static_cast<float>(continuousCornerPolynomial(t));
    float value = std::sqrt(ux * ux + uy * uy) - 1.0f / (1.0f - t * t * polynomial);
    const float weight = uy > ux ? blend.x : blend.y;
    if (weight > 0.0f) {
        const float expansion = static_cast<float>(kContinuousCornerExpansion);
        const float inset = static_cast<float>(kContinuousCornerInset);
        const float invExpansion = static_cast<float>(kContinuousCornerInverseExpansion);
        const float cx = std::max(expansion * ux - inset, 0.0f);
        const float cy = std::max(expansion * uy - inset, 0.0f);
        const float circle = std::sqrt(cx * cx + cy * cy) * invExpansion - invExpansion;
        value = value + (circle - value) * weight;
    }
    return expandedRadius * value;
}

float clipValue(Float2 p, const RoundedClip &clip) {
    const Float2 q{(p.x - (float)clip.center.x) * (float)clip.scale.width,
        (p.y - (float)clip.center.y) * (float)clip.scale.height};
    const unsigned corner = q.x > 0.0f ? (q.y > 0.0f ? 2u : 3u) : (q.y > 0.0f ? 1u : 0u);
    const float radii[4] = {(float)clip.radii.topLeft, (float)clip.radii.bottomLeft, (float)clip.radii.bottomRight,
        (float)clip.radii.topRight};
    const float radius = radii[corner];
    const Float2 blend{(float)clip.blend[corner].x, (float)clip.blend[corner].y};
    const bool continuous = clip.curve == CornerCurve::Continuous && radius > 0.0f && !(blend.x >= 1.0f && blend.y >= 1.0f);
    const Float2 halfSize{(float)clip.halfSize.width, (float)clip.halfSize.height};
    return continuous ? continuousBoxValue(q, halfSize, radius, blend) : sdgBoxValue(q, halfSize, radius);
}

/// The local position of the pixel whose center is (`px`, `py`) + 0.5, as the composite fragment
/// derives it from the quad's pixel map.
Float2 localPosition(int px, int py, const Rect &pixelQuad, Size localSize) {
    const float tx = ((float)px + 0.5f - (float)pixelQuad.origin.x) * (float)(1.0 / pixelQuad.size.width);
    const float ty = ((float)py + 0.5f - (float)pixelQuad.origin.y) * (float)(1.0 / pixelQuad.size.height);
    return {tx * (float)localSize.width, ty * (float)localSize.height};
}

/// The clip term at a pixel, with the most conservative derivative a 2x2 quad can take there:
/// the larger of the forward and backward difference on each axis.
float clipTerm(int px, int py, const Rect &pixelQuad, Size localSize, const RoundedClip &clip) {
    const auto value = [&](int x, int y) {
        return clipValue(localPosition(x, y, pixelQuad, localSize), clip);
    };
    const float center = value(px, py);
    const float dx = std::max(std::fabs(value(px + 1, py) - center), std::fabs(center - value(px - 1, py)));
    const float dy = std::max(std::fabs(value(px, py + 1) - center), std::fabs(center - value(px, py - 1)));
    const float footprint = std::max(dx + dy, 1e-6f);
    return std::clamp(0.5f - center / footprint, 0.0f, 1.0f);
}

RoundedClip makeClip(Point center, Size halfSize, double radius, CornerCurve curve, Point blend = {0, 0}) {
    RoundedClip clip;
    clip.center = center;
    clip.halfSize = halfSize;
    clip.radii = {radius, radius, radius, radius};
    clip.curve = curve;
    clip.blend = {blend, blend, blend, blend};
    return clip;
}

// Every pixel a region inside `clipOpaqueInterior` shades has a clip term of exactly 1, for both
// corner curves, fractional placements, the scales the hosts use and clips in a scaled space.
void interiorCoverageIsExactlyOne() {
    std::mt19937 generator(7);
    std::uniform_real_distribution<double> unit(0, 1);
    size_t sampled = 0;
    for (int trial = 0; trial < 400; ++trial) {
        const double scale = trial % 3 + 1;
        const Size localSize{40 + 200 * unit(generator), 40 + 200 * unit(generator)};
        const Point origin{std::floor(unit(generator) * 50) + unit(generator), unit(generator) * 50};
        const double inset = unit(generator) * 6;
        const double radius = unit(generator) * std::min(localSize.width, localSize.height) * 0.45;
        const CornerCurve curve = trial % 2 ? CornerCurve::Continuous : CornerCurve::Circular;
        const Point blend{trial % 5 == 0 ? 1.0 : unit(generator), trial % 7 == 0 ? 0.0 : unit(generator)};
        auto clip = makeClip({localSize.width / 2, localSize.height / 2},
            {localSize.width / 2 - inset, localSize.height / 2 - inset}, radius, curve, blend);
        if (trial % 4 == 0) {
            clip.radii.topRight = radius * 0.3;
            clip.radii.bottomLeft = 0;
        }
        if (trial % 6 >= 3) {
            // The clip's layer is drawn under a context mapping's scale.
            clip.scale = {0.6 + unit(generator), 0.6 + unit(generator)};
            clip.halfSize = {clip.halfSize.width * clip.scale.width, clip.halfSize.height * clip.scale.height};
            const double limit = std::min(clip.halfSize.width, clip.halfSize.height);
            clip.radii = {std::min(clip.radii.topLeft, limit), std::min(clip.radii.bottomLeft, limit),
                std::min(clip.radii.bottomRight, limit), std::min(clip.radii.topRight, limit)};
        }
        const auto interior = clipOpaqueInterior(clip, scale);
        if (!interior) {
            continue;
        }
        CHECK(clipIsOpaqueOver(clip, *interior, scale));
        const Rect pixelQuad{origin.x * scale, origin.y * scale, localSize.width * scale, localSize.height * scale};
        // Pixels whose centers the interior piece contains, placed in the target as the quad is.
        const double minX = pixelQuad.origin.x + interior->origin.x / localSize.width * pixelQuad.size.width;
        const double maxX = minX + interior->size.width / localSize.width * pixelQuad.size.width;
        const double minY = pixelQuad.origin.y + interior->origin.y / localSize.height * pixelQuad.size.height;
        const double maxY = minY + interior->size.height / localSize.height * pixelQuad.size.height;
        for (int py = (int)std::ceil(minY - 0.5); py + 0.5 < maxY; ++py) {
            for (int px = (int)std::ceil(minX - 0.5); px + 0.5 < maxX; ++px) {
                const float term = clipTerm(px, py, pixelQuad, localSize, clip);
                if (term != 1.0f) {
                    CHECK_EQUAL(term, 1.0f);
                    return;
                }
                sampled += 1;
            }
        }
    }
    CHECK_GREATER(sampled, 100000u);
}

// A region reaching into a corner's curved square, or within two pixels of a straight edge, is
// not proven opaque.
void rejectsCornersAndEdges() {
    const auto clip = makeClip({50, 50}, {50, 50}, 10, CornerCurve::Circular);
    CHECK(clipIsOpaqueOver(clip, {20, 20, 60, 60}, 2));
    CHECK_FALSE(clipIsOpaqueOver(clip, {0.5, 20, 10, 10}, 2));
    CHECK_FALSE(clipIsOpaqueOver(clip, {5, 5, 10, 10}, 2));
    CHECK(clipIsOpaqueOver(clip, {1.1, 20, 10, 10}, 2));
    const auto continuous = makeClip({50, 50}, {50, 50}, 10, CornerCurve::Continuous);
    // The continuous curve reaches 1.5 radii along each edge.
    CHECK(clipIsOpaqueOver(clip, {11, 2, 10, 10}, 2));
    CHECK_FALSE(clipIsOpaqueOver(continuous, {11, 2, 10, 10}, 2));
    CHECK(clipIsOpaqueOver(continuous, {16, 2, 10, 10}, 2));
    CHECK_FALSE(clipIsOpaqueOver(clip, {20, 20, 60, 60}, 0));
    CHECK_FALSE(clipIsOpaqueOver(clip, {20, 20, 60, NAN}, 2));
    // Half the clip's units per local point horizontally: its corners reach twice as far along x.
    auto stretched = makeClip({50, 50}, {25, 50}, 10, CornerCurve::Circular);
    stretched.scale = {0.5, 1};
    CHECK_FALSE(clipIsOpaqueOver(stretched, {11, 2, 10, 10}, 2));
    CHECK(clipIsOpaqueOver(stretched, {22, 2, 10, 10}, 2));
    CHECK_FALSE(clipIsOpaqueOver(stretched, {22, 0.5, 10, 10}, 2));
    stretched.scale = {0, 1};
    CHECK_FALSE(clipIsOpaqueOver(stretched, {40, 40, 10, 10}, 2));
    CHECK_FALSE(clipOpaqueInterior(makeClip({5, 5}, {5, 5}, 5, CornerCurve::Continuous), 3).has_value());
}

void selectsVariants() {
    const std::vector<RoundedClip> clips = {makeClip({50, 50}, {50, 50}, 10, CornerCurve::Circular),
        makeClip({50, 50}, {40, 40}, 10, CornerCurve::Continuous)};
    CHECK(compositeVariant(clips, 0, false) == CompositeVariant::Plain);
    CHECK(compositeVariant(clips, 0, true) == CompositeVariant::EdgeAntialiased);
    CHECK(compositeVariant(clips, 1, false) == CompositeVariant::CircularClip);
    CHECK(compositeVariant(clips, 2, false) == CompositeVariant::ContinuousClip);
    CHECK(compositeVariant(clips, 1, true) == CompositeVariant::General);
    CHECK(compositeVariant(clips, 3, false) == CompositeVariant::General);
}

bool covers(const std::vector<CompositeInstance> &instances) {
    double area = 0;
    for (const auto &instance : instances) {
        const auto &piece = instance.piece;
        if (!(piece[2] > piece[0]) || !(piece[3] > piece[1])) {
            return false;
        }
        area += (piece[2] - piece[0]) * (piece[3] - piece[1]);
    }
    return std::fabs(area - 1) < 1e-12;
}

void omitsAndSplits() {
    std::vector<CompositeInstance> instances;
    // No clips.
    appendCompositeInstances({{100, 100}, nullptr, false, 2}, true, instances);
    CHECK(instances.size() == 1 && instances[0].variant == CompositeVariant::Plain);
    // A clip well outside the quad is omitted.
    instances.clear();
    std::vector<RoundedClip> clips = {makeClip({50, 50}, {80, 80}, 10, CornerCurve::Continuous)};
    appendCompositeInstances({{100, 100}, &clips, false, 2}, true, instances);
    CHECK(instances.size() == 1 && instances[0].clips == 0 && instances[0].variant == CompositeVariant::Plain);
    // The quad's own rounded corners: an unclipped interior and four bands sharing its edges.
    instances.clear();
    clips = {makeClip({100, 100}, {100, 100}, 16, CornerCurve::Continuous)};
    appendCompositeInstances({{200, 200}, &clips, false, 3}, true, instances);
    CHECK_EQUAL(instances.size(), 5u);
    CHECK(covers(instances));
    size_t plain = 0;
    for (const auto &instance : instances) {
        plain += instance.variant == CompositeVariant::Plain ? 1 : 0;
        CHECK(instance.clips == 0 || instance.variant == CompositeVariant::ContinuousClip);
    }
    CHECK_EQUAL(plain, 1u);
    CHECK(instances[0].piece[3] == instances[1].piece[1] && instances[1].piece[2] == instances[2].piece[0] &&
        instances[2].piece[2] == instances[3].piece[0] && instances[3].piece[3] == instances[4].piece[1]);
    // A small quad keeps one instance.
    instances.clear();
    clips = {makeClip({10, 10}, {10, 10}, 4, CornerCurve::Continuous)};
    appendCompositeInstances({{20, 20}, &clips, false, 2}, true, instances);
    CHECK(instances.size() == 1 && instances[0].variant == CompositeVariant::ContinuousClip);
    // Disabled: one general instance evaluating every clip.
    instances.clear();
    clips = {makeClip({50, 50}, {80, 80}, 10, CornerCurve::Continuous)};
    appendCompositeInstances({{100, 100}, &clips, false, 2}, false, instances);
    CHECK(instances.size() == 1 && instances[0].clips == 1 && instances[0].variant == CompositeVariant::General);
    // A clip beyond the omittable ones is always evaluated and keeps the instance whole: here the
    // first clips are omitted and the last is the single clip its variant evaluates.
    instances.clear();
    clips.assign(kMaxOmittableClips + 1, makeClip({50, 50}, {80, 80}, 10, CornerCurve::Circular));
    appendCompositeInstances({{100, 100}, &clips, false, 2}, true, instances);
    CHECK(instances.size() == 1 && instances[0].clips == 0 && instances[0].variant == CompositeVariant::CircularClip);
    clips.push_back(makeClip({50, 50}, {80, 80}, 10, CornerCurve::Circular));
    instances.clear();
    appendCompositeInstances({{100, 100}, &clips, false, 2}, true, instances);
    CHECK(instances.size() == 1 && instances[0].variant == CompositeVariant::General);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"opaqueCompositeSources", opaqueCompositeSources},
        {"interiorCoverageIsExactlyOne", interiorCoverageIsExactlyOne},
        {"rejectsCornersAndEdges", rejectsCornersAndEdges},
        {"selectsVariants", selectsVariants},
        {"omitsAndSplits", omitsAndSplits},
    });
}
