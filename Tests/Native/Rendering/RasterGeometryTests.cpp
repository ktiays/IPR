//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RasterGeometry.h"
#include "Rendering/RasterCache.h"
#include <cmath>
#include <limits>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

bool same(double a, double b) {
    return a == b || (std::isnan(a) && std::isnan(b));
}

// Raster pixel alignment: floor the near edges and ceil the far edges in that arithmetic order,
// including null, infinite, flipped, and adjacent-representable boxes at integer boundaries.
void matchesPreviousPixelAlignment() {
    const double infinity = std::numeric_limits<double>::infinity();
    const double largest = std::numeric_limits<double>::max();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    struct Edges {
        double minX;
        double minY;
        double maxX;
        double maxY;
    };
    const Edges boxes[] = {
        {0, 0, 0, 0},
        {infinity, infinity, infinity, infinity},
        {-largest / 2, -largest / 2, largest / 2, largest / 2},
        {-1.25, -2.5, 9.25, 18.25},
        {8, 16, 16, 32},
        {0, 0, 16384, 16384},
        {0, 0, std::nextafter(16384.0, infinity), 1},
        {std::nextafter(1.0, -infinity), 0, std::nextafter(1.0, -infinity) + 1, 1},
        {std::nextafter(1.0, infinity), 0, std::nextafter(1.0, infinity) + 1, 1},
        {1e15, -1e15, 1e15 + 16, -1e15 + 32},
        {nan, 0, nan, 1},
    };
    for (const Edges &box : boxes) {
        for (double scale : {0.5, 1.0, 1.25, 2.0, 3.0}) {
            const double x = std::floor(box.minX * scale);
            const double y = std::floor(box.minY * scale);
            const double w = std::ceil(box.maxX * scale) - x;
            const double h = std::ceil(box.maxY * scale) - y;
            const bool valid = w >= 1 && h >= 1 && w <= 16384 && h <= 16384;
            const RasterRect actual = rasterRectForEdges(box.minX, box.minY, box.maxX, box.maxY, scale, 16384);
            CHECK_EQUAL(actual.valid, valid);
            CHECK(same(actual.pixelMinX, x));
            CHECK(same(actual.pixelMinY, y));
            CHECK(same(actual.pixelWidth, w));
            CHECK(same(actual.pixelHeight, h));
        }
    }
}

/// A raster's phase is where its unrounded near edge lies in its first pixel. Rasters moved by
/// whole pixels keep their phase and extent, so their cache keys match; any other move does not.
void phaseSurvivesWholePixelMoves() {
    const auto key = [](uint64_t revision, const RasterRect &raster) {
        return RasterCacheKey{revision, raster, 2};
    };
    const RasterRect base = rasterRectForEdges(10.25, 4.5, 30.25, 20.5, 2, 16384);
    CHECK_EQUAL(base.phaseX, 0.5);
    CHECK_EQUAL(base.phaseY, 0.0);
    // Moved by whole pixels: another place, the same phase and extent, the same key.
    const RasterRect moved = rasterRectForEdges(13.25, 1.5, 33.25, 17.5, 2, 16384);
    CHECK_EQUAL(moved.phaseX, base.phaseX);
    CHECK_EQUAL(moved.phaseY, base.phaseY);
    CHECK(moved.pixelMinX != base.pixelMinX);
    CHECK(key(1, moved) == key(1, base));
    // Moved by a quarter point at scale 2: another phase, other pixels.
    const RasterRect shifted = rasterRectForEdges(10.5, 4.5, 30.5, 20.5, 2, 16384);
    CHECK_EQUAL(shifted.phaseX, 0.0);
    CHECK_FALSE(key(1, shifted) == key(1, base));
    // A different extent never matches, nor does a different revision.
    const RasterRect wider = rasterRectForEdges(10.25, 4.5, 31.25, 20.5, 2, 16384);
    CHECK_FALSE(key(1, wider) == key(1, base));
    CHECK_FALSE(key(2, moved) == key(1, base));
}

} // namespace

int main() {
    return iprtest::runTests({
        {"matchesPreviousPixelAlignment", matchesPreviousPixelAlignment},
        {"phaseSurvivesWholePixelMoves", phaseSurvivesWholePixelMoves},
    });
}
