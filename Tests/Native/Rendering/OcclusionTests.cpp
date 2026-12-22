//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/Occlusion.h"
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

static void containmentKeepsAPixelMargin() {
    const ipr::Rect cover{10, 10, 100, 80};
    require(coversEntry(cover, cover), "identical pixel-aligned bounds hide the earlier entry");
    require(coversEntry({-20, -10, 200, 100}, {-20, -10, 200, 100}), "negative aligned origins are exact");
    require(!coversEntry({0.25, 0, 200, 100}, {0, 0, 200, 100}), "fractional cover cannot hide an aligned edge");
    require(coversEntry(cover, {11, 11, 98, 78}), "an entry one pixel inside every edge is hidden");
    require(!coversEntry(cover, {10.5, 11, 98, 78}), "a pixel whose center the cover may miss keeps the entry");
    require(!coversEntry(cover, {11, 11, 98.5, 78}), "the right edge keeps the same margin");
    require(!coversEntry(cover, {0, 0, 50, 50}), "a partly covered entry is drawn");
    const double infinity = std::numeric_limits<double>::infinity();
    require(!coversEntry({-infinity, -infinity, infinity, infinity}, {0, 0, 1, 1}), "an unbounded cover proves nothing");
}

static void laterCoversHideEarlierEntries() {
    const ipr::Rect full{0, 0, 200, 200};
    const ipr::Rect inner{20, 20, 50, 50};
    std::vector<OcclusionEntry> entries{
        {inner, false, false},
        {full, true, false},
        {inner, false, false},
    };
    require(occludedEntries(entries) == std::vector<bool>({true, false, false}), "only entries before the cover are hidden");

    entries = {{full, true, false}, {full, true, false}};
    require(occludedEntries(entries) == std::vector<bool>({true, false}), "coincident opaque backgrounds draw only once");

    entries = {{inner, false, false}, {inner, false, true}, {full, true, false}};
    require(occludedEntries(entries) == std::vector<bool>({false, false, false}),
        "a barrier observes the target between the entry and the cover");

    entries = {{full, true, false}, {{-10, -10, 300, 300}, true, false}};
    require(occludedEntries(entries) == std::vector<bool>({true, false}), "a cover hides an earlier cover");

    entries = {{inner, false, false}, {{0, 0, 40, 200}, true, false}, {{30, 0, 170, 200}, true, false}};
    require(occludedEntries(entries) == std::vector<bool>({false, false, false}),
        "two covers that only together contain the entry prove nothing");
}

static void coverTrackingIsBounded() {
    // The covers nearest the entry in painter order are the ones tracked.
    std::vector<OcclusionEntry> entries{{{20, 20, 10, 10}, false, false}};
    for (int index = 0; index < 4; ++index) {
        entries.push_back({{500.0 + 20 * index, 0, 10, 10}, true, false});
    }
    entries.push_back({{0, 0, 100, 100}, true, false});
    require(occludedEntries(entries, 8)[0], "a cover within the tracked window hides the entry");
    require(!occludedEntries(entries, 2)[0], "covers beyond the window are forgotten, never assumed");
}

int main() {
    try {
        containmentKeepsAPixelMargin();
        laterCoversHideEarlierEntries();
        coverTrackingIsBounded();
        std::cout << "Occlusion tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
