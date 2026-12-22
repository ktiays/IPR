//
//  Created by ktiays on 2026/9/25.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SourceSurface.h"
#include <limits>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

bool sameSize(ipr::Size size, double width, double height) {
    return size.width == width && size.height == height;
}

void roundsEachDimensionToSurfaceGranularity() {
    CHECK(sameSize(sourceSurfaceSize({200, 140}), 256, 192));
    CHECK(sameSize(sourceSurfaceSize({400, 280}), 448, 320));
    CHECK(sameSize(sourceSurfaceSize({600, 420}), 640, 448));
    CHECK(sameSize(sourceSurfaceSize({133, 69}), 192, 128));
    CHECK(sameSize(sourceSurfaceSize({1200, 144}), 1216, 192));
    CHECK(sameSize(sourceSurfaceSize({240, 210}), 256, 256));
    CHECK(sameSize(sourceSurfaceSize({786, 537}), 832, 576));
    CHECK(sameSize(sourceSurfaceSize({821, 582}), 832, 640));
    CHECK(sameSize(sourceSurfaceSize({64, 64}), 64, 64));
    CHECK(sameSize(sourceSurfaceSize({64.5, 1}), 128, 64));
    CHECK(sameSize(sourceSurfaceSize({0, 64}), 0, 0));
    CHECK(sameSize(sourceSurfaceSize({std::numeric_limits<double>::infinity(), 64}), 0, 0));
}

// The capture margin grows the region before the target clips it, and the size is rounded after
// clipping: a 110 x 70 point lens at (60, 787) with margin 100 on a 402 x 874 point screen at 3x.
void clipsTheMarginToTheTargetBeforeRounding() {
    const auto lens = sourceSurfaceRegion({60, 787, 110, 70}, 100, {0, 0}, {1206, 2622}, 3);
    CHECK(lens.has_value());
    CHECK_EQUAL(lens->origin.x, 0.0);
    CHECK_EQUAL(lens->origin.y, 2061.0);
    CHECK_EQUAL(lens->size.width, 810.0);
    CHECK_EQUAL(lens->size.height, 561.0);
    CHECK(sameSize(sourceSurfaceSize(lens->size), 832, 576));
    // Without a margin the surface is the layer's own raster rect.
    const auto bare = sourceSurfaceRegion({60, 787, 110, 70}, 0, {0, 0}, {1206, 2622}, 3);
    CHECK(bare.has_value());
    CHECK_EQUAL(bare->size.width, 330.0);
    CHECK_EQUAL(bare->size.height, 210.0);
    // The capture target's offset moves the rect before clipping; fractional edges snap outward.
    const auto moved = sourceSurfaceRegion({-10.25, 5, 20, 10}, 0, {5, 0}, {100, 100}, 2);
    CHECK(moved.has_value());
    CHECK_EQUAL(moved->origin.x, 0.0);
    CHECK_EQUAL(moved->size.width, 30.0);
    // Entirely outside the target, or degenerate: no surface.
    CHECK_FALSE(sourceSurfaceRegion({200, 0, 10, 10}, 0, {0, 0}, {100, 100}, 1).has_value());
    CHECK_FALSE(sourceSurfaceRegion({0, 0, 0, 10}, 5, {0, 0}, {100, 100}, 1).has_value());
    CHECK_FALSE(sourceSurfaceRegion({0, 0, 10, 10}, std::numeric_limits<double>::quiet_NaN(), {0, 0}, {100, 100}, 1).has_value());
}

void groupsUnionTheirRegions() {
    const auto first = sourceSurfaceRegion({10, 10, 60, 40}, 0, {0, 0}, {200, 140}, 1);
    const auto second = sourceSurfaceRegion({45, 35, 110, 70}, 0, {0, 0}, {200, 140}, 1);
    CHECK(first.has_value() && second.has_value());
    const auto merged = sourceSurfaceUnion(*first, *second);
    CHECK_EQUAL(merged.size.width, 145.0);
    CHECK_EQUAL(merged.size.height, 95.0);
    CHECK(sameSize(sourceSurfaceSize(merged.size), 192, 128));
}

// An ancestor's translation and axis-aligned, nearly uniform scale maps a list's rects into the
// capture target; any other projection has no mapping.
void followsNearlyUniformLifts() {
    const SourceSurfaceMapping root{{5, 0}, 1, 1};
    const auto nested = root.translated({10, 20});
    const auto placed = nested.apply({0, 0, 60, 40});
    CHECK_EQUAL(placed.origin.x, 15.0);
    CHECK_EQUAL(placed.origin.y, 20.0);
    const double lift[9] = {1.1, 0, 0, 0, 1.095, 0, 2, 3, 1};
    const auto lifted = nested.projected({1, 1}, lift);
    CHECK(lifted.has_value());
    const auto rect = lifted->apply({0, 0, 60, 40});
    CHECK_NEAR(rect.origin.x, 5 + 10 + 1 + 2, 1e-12);
    CHECK_NEAR(rect.origin.y, 20 + 1 + 3, 1e-12);
    CHECK_NEAR(rect.size.width, 66, 1e-12);
    CHECK_NEAR(rect.size.height, 43.8, 1e-12);
    // A 60 x 40 point rect crosses from a 64 x 64 to a 128 x 64 pixel surface under a 1.1 lift.
    CHECK(sameSize(sourceSurfaceSize(sourceSurfaceRegion(root.apply({0, 0, 60, 40}), {1000, 1000}, 1)->size), 64, 64));
    CHECK(sameSize(sourceSurfaceSize(sourceSurfaceRegion(rect, {1000, 1000}, 1)->size), 128, 64));
    const double stretched[9] = {1.1, 0, 0, 0, 1.0, 0, 0, 0, 1};
    const double rotated[9] = {0.995, 0.0998, 0, -0.0998, 0.995, 0, 0, 0, 1};
    const double perspective[9] = {1, 0, 0.001, 0, 1, 0, 0, 0, 1};
    const double flipped[9] = {-1, 0, 0, 0, -1, 0, 0, 0, 1};
    CHECK_FALSE(root.projected({0, 0}, stretched).has_value());
    CHECK_FALSE(root.projected({0, 0}, rotated).has_value());
    CHECK_FALSE(root.projected({0, 0}, perspective).has_value());
    CHECK_FALSE(root.projected({0, 0}, flipped).has_value());
}

} // namespace

int main() {
    return iprtest::runTests({
        {"roundsEachDimensionToSurfaceGranularity", roundsEachDimensionToSurfaceGranularity},
        {"clipsTheMarginToTheTargetBeforeRounding", clipsTheMarginToTheTargetBeforeRounding},
        {"groupsUnionTheirRegions", groupsUnionTheirRegions},
        {"followsNearlyUniformLifts", followsNearlyUniformLifts},
    });
}
