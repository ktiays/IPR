//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/AtlasPolicy.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/RasterGeometry.h"
#include "Scene/Filter.h"
#include <algorithm>
#include <climits>
#include <cmath>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

class MarginFilter : public ipr::Filter {
public:
    explicit MarginFilter(double margin) : margin_(margin) {}
    double inputMargin() const override { return margin_; }
private:
    double margin_;
};

ipr::ContentEncoding field() {
    return ipr::fieldEncoding();
}

bool overlaps(const ipr::Rect &a, const ipr::Rect &b) {
    return a.origin.x < b.origin.x + b.size.width && b.origin.x < a.origin.x + a.size.width &&
        a.origin.y < b.origin.y + b.size.height && b.origin.y < a.origin.y + a.size.height;
}

void slotDimensions() {
    CHECK_EQUAL(slotDimension(0.2, 16384), 1);
    CHECK_EQUAL(slotDimension(15.001, 16384), 16);
    CHECK_EQUAL(slotDimension(16384, 16384), 16384);
    CHECK_EQUAL(slotDimension(16384.5, 16384), 0);
    CHECK_EQUAL(slotDimension(0, 16384), 0);
    CHECK_EQUAL(slotDimension(-3, 16384), 0);
    CHECK_EQUAL(slotDimension(NAN, 16384), 0);
    CHECK_EQUAL(slotDimension(INFINITY, 16384), 0);
    CHECK_EQUAL(nextPowerOfTwo(1), 1);
    CHECK_EQUAL(nextPowerOfTwo(3), 4);
    CHECK_EQUAL(nextPowerOfTwo(4096), 4096);
}

// The shared atlas takes slots up to half its limit on each side; larger ones take their own texture.
void admission() {
    CHECK_EQUAL(kSharedAtlasMaxDimension, 4096);
    CHECK(atlasAdmitsSlot(1, 1, kSharedAtlasMaxDimension));
    CHECK(atlasAdmitsSlot(2048, 2048, kSharedAtlasMaxDimension));
    CHECK_FALSE(atlasAdmitsSlot(2049, 16, kSharedAtlasMaxDimension));
    CHECK_FALSE(atlasAdmitsSlot(16, 2049, kSharedAtlasMaxDimension));
    // A large full-screen 3x mobile raster and a 3000-point tall list background.
    CHECK_FALSE(atlasAdmitsSlot(1206, 2622, kSharedAtlasMaxDimension));
    CHECK_FALSE(atlasAdmitsSlot(1206, 9000, kSharedAtlasMaxDimension));
    CHECK_FALSE(atlasAdmitsSlot(0, 16, kSharedAtlasMaxDimension));
    // A smaller device limit lowers the admission limit with it.
    CHECK_FALSE(atlasAdmitsSlot(2048, 16, 2048));
}

void atlasKinds() {
    CHECK(atlasKindForContent(false) == AtlasKind::ColorLow);
    CHECK(atlasKindForContent(true) == AtlasKind::ColorHigh);
}

void rebuildDecision() {
    std::vector<AtlasSlotRequest> requests = {{8, 8, {8, 8}}, {4, 6, {3.5, 5.5}}};
    std::vector<AtlasSlot> held = {{8, 8, {8, 8}, {0, 0, 8, 8}, true}, {4, 6, {3.5, 5.5}, {8, 0, 4, 6}, true}};
    auto existing = [&](size_t index) { return &held[index]; };
    CHECK_FALSE(atlasNeedsRebuild(held.size(), requests, existing));
    CHECK(atlasNeedsRebuild(1, requests, existing));
    CHECK(atlasNeedsRebuild(held.size(), requests, [&](size_t index) -> const AtlasSlot * { return index == 1 ? nullptr : &held[0]; }));
    requests[1].height = 7;
    CHECK(atlasNeedsRebuild(held.size(), requests, existing));
    requests[1].height = 6;
    requests[1].contentSize = {3.6, 5.5};
    CHECK_FALSE(atlasNeedsRebuild(held.size(), requests, existing));
    CHECK(slotNeedsRefresh(held[1], requests[1], false, false));
    CHECK_FALSE(slotNeedsRefresh(held[0], requests[0], false, false));
    CHECK(slotNeedsRefresh(held[0], requests[0], true, false));
    CHECK(slotNeedsRefresh(held[0], requests[0], false, true));
    held[0].valid = false;
    CHECK(slotNeedsRefresh(held[0], requests[0], false, false));
    held[0].valid = true;
    requests[0].encoding = field();
    CHECK(slotNeedsRefresh(held[0], requests[0], false, false));
}

void packing() {
    std::vector<AtlasSlotRequest> requests = {{8, 8, {8, 8}}, {8, 8, {8, 8}}, {8, 8, {8, 8}}, {8, 8, {8, 8}}};
    const auto layout = packAtlas(requests, 16384);
    CHECK(layout.fits);
    CHECK_EQUAL(layout.size, 16);
    CHECK_EQUAL(layout.order.size(), 4u);
    CHECK(layout.skipped.empty());
    for (size_t a = 0; a < 4; ++a) {
        CHECK_EQUAL(layout.rects[a].size.width, 8);
        CHECK_LESS_EQUAL(layout.rects[a].origin.x + 8, 16);
        CHECK_LESS_EQUAL(layout.rects[a].origin.y + 8, 16);
        for (size_t b = a + 1; b < 4; ++b) {
            CHECK_FALSE(overlaps(layout.rects[a], layout.rects[b]));
        }
    }
    // Largest first, so a tall slot forces the side before the small ones are placed.
    std::vector<AtlasSlotRequest> mixed = {{2, 2, {2, 2}}, {30, 3, {30, 3}}, {INT_MAX, INT_MAX, {1, 1}}};
    const auto mixedLayout = packAtlas(mixed, 16384);
    CHECK(mixedLayout.fits);
    CHECK_EQUAL(mixedLayout.size, 32);
    CHECK_EQUAL(mixedLayout.skipped.size(), 1u);
    CHECK_EQUAL(mixedLayout.skipped[0], 2u);
    CHECK_EQUAL(mixedLayout.order[0], 1u);
    CHECK_EQUAL(mixedLayout.rects[2].size.width, 0);
    // Two slots that each fit the limit but not together: the first is placed at the limit, the
    // other is unplaced rather than taking the first down with it.
    std::vector<AtlasSlotRequest> huge = {{9000, 9000, {9000, 9000}}, {9000, 9000, {9000, 9000}}};
    const auto hugeLayout = packAtlas(huge, 16384);
    CHECK_FALSE(hugeLayout.fits);
    CHECK_EQUAL(hugeLayout.size, 16384);
    CHECK_EQUAL(hugeLayout.order.size(), 1u);
    CHECK_EQUAL(hugeLayout.order[0], 0u);
    CHECK_EQUAL(hugeLayout.unplaced.size(), 1u);
    CHECK_EQUAL(hugeLayout.unplaced[0], 1u);
    CHECK_EQUAL(hugeLayout.rects[1].size.width, 0);
    // Normal slots next to one larger than the limit are all placed; the large one alone is unplaced.
    std::vector<AtlasSlotRequest> mixedHuge = {{40, 40, {40, 40}}, {100, 9000, {100, 9000}}, {60, 20, {60, 20}}};
    const auto mixedHugeLayout = packAtlas(mixedHuge, 4096);
    CHECK_FALSE(mixedHugeLayout.fits);
    CHECK_EQUAL(mixedHugeLayout.size, 64);
    CHECK_EQUAL(mixedHugeLayout.order.size(), 2u);
    CHECK_EQUAL(mixedHugeLayout.unplaced.size(), 1u);
    CHECK_EQUAL(mixedHugeLayout.unplaced[0], 1u);
    CHECK_EQUAL(mixedHugeLayout.rects[0].size.width, 40);
    CHECK_EQUAL(mixedHugeLayout.rects[2].size.width, 60);
    CHECK_LESS_EQUAL(mixedHugeLayout.rects[0].origin.x + 40, 64);
    CHECK_LESS_EQUAL(mixedHugeLayout.rects[2].origin.y + 20, 64);
    CHECK_FALSE(overlaps(mixedHugeLayout.rects[0], mixedHugeLayout.rects[2]));
    // Nothing packable: no size, no order, not a failure to fit.
    const auto empty = packAtlas({{0, 4, {0, 4}}}, 16384);
    CHECK_FALSE(empty.fits);
    CHECK(empty.order.empty());
    CHECK_EQUAL(empty.skipped.size(), 1u);
}

/// Slots as the renderer holds them after `placement`: one per request, at the placed rect.
std::vector<AtlasSlot> slotsFor(const std::vector<AtlasSlotRequest> &requests, const AtlasPlacement &placement) {
    std::vector<AtlasSlot> slots;
    for (size_t index = 0; index < requests.size(); ++index) {
        slots.push_back({requests[index].width, requests[index].height, requests[index].contentSize,
            placement.rects[index], true, requests[index].encoding});
    }
    return slots;
}

/// Every placed rect lies inside the atlas and no two overlap.
void checkDisjointInside(const AtlasPlacement &placement, const std::vector<AtlasSlotRequest> &requests) {
    for (size_t a = 0; a < requests.size(); ++a) {
        const auto &rect = placement.rects[a];
        if (rect.size.width == 0) {
            continue;
        }
        CHECK_EQUAL(rect.size.width, requests[a].width);
        CHECK_EQUAL(rect.size.height, requests[a].height);
        CHECK_GREATER_EQUAL(rect.origin.x, 0);
        CHECK_GREATER_EQUAL(rect.origin.y, 0);
        CHECK_LESS_EQUAL(rect.origin.x + rect.size.width, placement.size);
        CHECK_LESS_EQUAL(rect.origin.y + rect.size.height, placement.size);
        for (size_t b = a + 1; b < requests.size(); ++b) {
            CHECK_FALSE(overlaps(rect, placement.rects[b]));
        }
    }
}

void placementKeepsUnchangedSlots() {
    std::vector<AtlasSlotRequest> requests = {{40, 30, {40, 30}}, {20, 20, {20, 20}}, {60, 10, {60, 10}}, {16, 16, {16, 16}}};
    // Without an atlas every request is packed.
    const auto first = placeAtlasSlots(0, requests, std::vector<const AtlasSlot *>(requests.size(), nullptr), 16384);
    CHECK(first.fits);
    CHECK(first.repacked);
    CHECK_EQUAL(first.placed.size(), 4u);
    checkDisjointInside(first, requests);
    auto slots = slotsFor(requests, first);
    std::vector<const AtlasSlot *> held = {&slots[0], &slots[1], &slots[2], &slots[3]};

    // The same requests keep every rect and render nothing.
    const auto same = placeAtlasSlots(first.size, requests, held, 16384);
    CHECK(same.fits);
    CHECK_FALSE(same.repacked);
    CHECK(same.placed.empty());
    CHECK_EQUAL(same.size, first.size);
    for (size_t index = 0; index < requests.size(); ++index) {
        CHECK(same.rects[index] == first.rects[index]);
    }

    // One slot resized: only it moves; the others keep their rects.
    auto resized = requests;
    resized[1] = {24, 22, {23.5, 21.2}};
    const auto afterResize = placeAtlasSlots(first.size, resized, held, 16384);
    CHECK(afterResize.fits);
    CHECK_FALSE(afterResize.repacked);
    CHECK_EQUAL(afterResize.placed.size(), 1u);
    CHECK_EQUAL(afterResize.placed[0], 1u);
    for (const size_t index : {0u, 2u, 3u}) {
        CHECK(afterResize.rects[index] == first.rects[index]);
    }
    checkDisjointInside(afterResize, resized);

    // A removed content frees its space; an added one is the only placement.
    std::vector<AtlasSlotRequest> changed = {requests[0], requests[2], {12, 12, {12, 12}}};
    std::vector<const AtlasSlot *> changedHeld = {&slots[0], &slots[2], nullptr};
    const auto afterChange = placeAtlasSlots(first.size, changed, changedHeld, 16384);
    CHECK(afterChange.fits);
    CHECK_FALSE(afterChange.repacked);
    CHECK_EQUAL(afterChange.placed.size(), 1u);
    CHECK_EQUAL(afterChange.placed[0], 2u);
    CHECK(afterChange.rects[0] == first.rects[0]);
    CHECK(afterChange.rects[1] == first.rects[2]);
    checkDisjointInside(afterChange, changed);
}

void placementGrowsAndRepacks() {
    // A full 32 px atlas: an added slot does not fit, so the side doubles and the kept slots
    // keep their coordinates.
    std::vector<AtlasSlotRequest> requests = {{16, 16, {16, 16}}, {16, 16, {16, 16}}, {16, 16, {16, 16}}, {16, 16, {16, 16}}};
    const auto first = placeAtlasSlots(0, requests, std::vector<const AtlasSlot *>(4, nullptr), 16384);
    CHECK_EQUAL(first.size, 32);
    auto slots = slotsFor(requests, first);
    auto grown = requests;
    grown.push_back({16, 16, {16, 16}});
    std::vector<const AtlasSlot *> held = {&slots[0], &slots[1], &slots[2], &slots[3], nullptr};
    const auto afterGrowth = placeAtlasSlots(first.size, grown, held, 16384);
    CHECK(afterGrowth.fits);
    CHECK_FALSE(afterGrowth.repacked);
    CHECK_EQUAL(afterGrowth.size, 64);
    CHECK_EQUAL(afterGrowth.placed.size(), 1u);
    CHECK_EQUAL(afterGrowth.placed[0], 4u);
    for (size_t index = 0; index < 4; ++index) {
        CHECK(afterGrowth.rects[index] == first.rects[index]);
    }
    checkDisjointInside(afterGrowth, grown);

    // Growth cannot pass the dimension limit: everything is packed again at the limit, and the
    // request that does not fit is unplaced while the other four are placed.
    const auto limited = placeAtlasSlots(first.size, grown, held, 32);
    CHECK_FALSE(limited.fits);
    CHECK(limited.repacked);
    CHECK_EQUAL(limited.size, 32);
    CHECK_EQUAL(limited.placed.size(), 4u);
    CHECK_EQUAL(limited.unplaced.size(), 1u);
    checkDisjointInside(limited, grown);

    // An atlas four times the side its requests need is packed again, smaller.
    std::vector<AtlasSlotRequest> small = {{16, 16, {16, 16}}};
    std::vector<const AtlasSlot *> smallHeld = {&slots[0]};
    const auto shrunk = placeAtlasSlots(64, small, smallHeld, 16384);
    CHECK(shrunk.repacked);
    CHECK_EQUAL(shrunk.size, 16);
    CHECK_EQUAL(shrunk.placed.size(), 1u);
    // Twice the needed side is kept.
    const auto kept = placeAtlasSlots(32, small, smallHeld, 16384);
    CHECK_FALSE(kept.repacked);
    CHECK(kept.placed.empty());

    // A held slot whose rect no longer lies inside the atlas is placed again.
    AtlasSlot outside = slots[0];
    outside.rect = {40, 40, 16, 16};
    const std::vector<const AtlasSlot *> outsideHeld = {&outside};
    const auto moved = placeAtlasSlots(32, small, outsideHeld, 16384);
    CHECK_EQUAL(moved.placed.size(), 1u);
    checkDisjointInside(moved, small);

    // An overflowing request is skipped without disturbing the others.
    std::vector<AtlasSlotRequest> overflow = {requests[0], {INT_MAX, INT_MAX, {1, 1}}};
    std::vector<const AtlasSlot *> overflowHeld = {&slots[0], nullptr};
    const auto skipped = placeAtlasSlots(32, overflow, overflowHeld, 16384);
    CHECK(skipped.fits);
    CHECK_EQUAL(skipped.skipped.size(), 1u);
    CHECK_EQUAL(skipped.skipped[0], 1u);
    CHECK(skipped.rects[0] == first.rects[0]);
}

/// Random additions, removals and resizes: after every step the rects are disjoint and inside
/// the atlas, a kept slot has its previous rect unless the atlas was packed again, and exactly
/// the other requests are reported as placed.
void placementSequenceKeepsInvariants() {
    uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto next = [&state](int bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<int>(state % static_cast<uint64_t>(bound));
    };
    struct Item {
        int identity;
        AtlasSlotRequest request;
    };
    std::vector<Item> items;
    std::vector<int> identities;
    std::vector<AtlasSlot> slots;
    int size = 0;
    int nextIdentity = 0;
    size_t repacks = 0;
    for (int step = 0; step < 400; ++step) {
        const int action = next(10);
        if (action < 4 || items.empty()) {
            const int width = 1 + next(90);
            const int height = 1 + next(90);
            items.push_back({nextIdentity++, {width, height, {double(width), double(height)}}});
        } else if (action < 7) {
            items.erase(items.begin() + next(static_cast<int>(items.size())));
        } else if (action < 9) {
            auto &item = items[static_cast<size_t>(next(static_cast<int>(items.size())))];
            const int width = 1 + next(90);
            const int height = 1 + next(90);
            item.request = {width, height, {double(width), double(height)}};
        }
        std::vector<AtlasSlotRequest> requests;
        std::vector<const AtlasSlot *> held;
        for (const auto &item : items) {
            requests.push_back(item.request);
            const auto found = std::find(identities.begin(), identities.end(), item.identity);
            held.push_back(found == identities.end() ? nullptr : &slots[static_cast<size_t>(found - identities.begin())]);
        }
        const auto placement = placeAtlasSlots(size, requests, held, 16384);
        CHECK(placement.fits);
        checkDisjointInside(placement, requests);
        std::vector<bool> placed(requests.size(), false);
        for (const size_t index : placement.placed) {
            placed[index] = true;
        }
        for (size_t index = 0; index < requests.size(); ++index) {
            const bool keptSize = held[index] && held[index]->width == requests[index].width &&
                held[index]->height == requests[index].height;
            if (placement.repacked) {
                CHECK(placed[index]);
            } else {
                CHECK_EQUAL(placed[index], !keptSize);
                if (keptSize) {
                    CHECK(placement.rects[index] == held[index]->rect);
                }
            }
        }
        repacks += placement.repacked ? 1 : 0;
        size = placement.size;
        slots = slotsFor(requests, placement);
        identities.clear();
        for (const auto &item : items) {
            identities.push_back(item.identity);
        }
    }
    // Packing again is the exception: most steps place only what changed.
    CHECK_LESS(repacks, 40u);
}

/// Random requests against a small limit: every packable request either has a rect inside the
/// atlas or is unplaced, never both, and an unplaced request never costs another its rect.
void placementUnderLimitKeepsEveryRequestAccounted() {
    uint64_t state = 0x2545F4914F6CDD1Dull;
    const auto next = [&state](int bound) {
        state ^= state << 13;
        state ^= state >> 7;
        state ^= state << 17;
        return static_cast<int>(state % static_cast<uint64_t>(bound));
    };
    std::vector<AtlasSlotRequest> requests;
    std::vector<AtlasSlot> slots;
    int size = 0;
    size_t partial = 0;
    for (int step = 0; step < 200; ++step) {
        if (next(3) > 0 || requests.empty()) {
            const int width = 1 + next(120);
            const int height = 1 + next(120);
            requests.push_back({width, height, {double(width), double(height)}});
        } else {
            requests.erase(requests.begin() + next(static_cast<int>(requests.size())));
            slots.clear();
            size = 0;
        }
        std::vector<const AtlasSlot *> held(requests.size(), nullptr);
        for (size_t index = 0; index < slots.size() && index < requests.size(); ++index) {
            held[index] = &slots[index];
        }
        const auto placement = placeAtlasSlots(size, requests, held, 256);
        checkDisjointInside(placement, requests);
        std::vector<bool> unplaced(requests.size(), false);
        for (const size_t index : placement.unplaced) {
            unplaced[index] = true;
        }
        for (size_t index = 0; index < requests.size(); ++index) {
            const bool hasRect = placement.rects[index].size.width > 0;
            CHECK(hasRect != unplaced[index]);
        }
        CHECK_EQUAL(placement.fits, placement.unplaced.empty());
        CHECK_LESS_EQUAL(placement.size, 256);
        partial += placement.unplaced.empty() ? 0 : 1;
        size = placement.size;
        slots = slotsFor(requests, placement);
    }
    // The limit is reached, so some steps place only part of the requests.
    CHECK_GREATER(partial, 0u);
}

void rasterHelpers() {
    const auto raster = rasterRectForRect({10.25, -3.5, -4, 2}, 2, 16384);
    CHECK(raster.valid);
    CHECK_EQUAL(raster.pixelMinX, 12);
    CHECK_EQUAL(raster.pixelMinY, -7);
    CHECK_EQUAL(raster.pixelWidth, 9);
    CHECK_EQUAL(raster.pixelHeight, 4);
    const auto points = pointRect(raster, 2);
    CHECK_EQUAL(points.origin.x, 6);
    CHECK_EQUAL(points.size.height, 2);
    CHECK(sizeIsDrawable({1, 0.5}));
    CHECK_FALSE(sizeIsDrawable({0, 5}));
    CHECK_FALSE(sizeIsDrawable({INFINITY, 5}));
    CHECK_FALSE(sizeIsDrawable({NAN, 5}));
    const auto clip = clipSpaceRect({0, 0, 50, 25}, 2, {200, 100});
    CHECK_EQUAL(clip.left, -1);
    CHECK_EQUAL(clip.top, 1);
    CHECK_EQUAL(clip.right, 0);
    CHECK_EQUAL(clip.bottom, 0);
}

void marginOfChain() {
    const auto layer = std::make_shared<ipr::Layer>();
    CHECK_EQUAL(chainInputMargin(*layer), 0);
    layer->setFilters({std::make_shared<MarginFilter>(4), std::make_shared<MarginFilter>(9), std::make_shared<MarginFilter>(2)});
    CHECK_EQUAL(chainInputMargin(*layer), 9);
    layer->setFilters({std::make_shared<MarginFilter>(INFINITY)});
    CHECK_EQUAL(chainInputMargin(*layer), 0);
}

double area(const ipr::Rect &rect) {
    return rect.size.width * rect.size.height;
}

/// Every raster has its size, on a page within the limit, apart from every other raster.
void checkStagingLayout(const std::vector<ipr::Size> &sizes, int maxDimension) {
    const StagingLayout layout = layoutStagingRegions(sizes, maxDimension);
    CHECK_EQUAL(layout.rects.size(), sizes.size());
    for (size_t page = 0; page < layout.pages.size(); ++page) {
        const StagingPage &extent = layout.pages[page];
        CHECK(extent.width <= maxDimension && extent.height <= maxDimension);
        std::vector<ipr::Rect> rects;
        for (size_t index = 0; index < sizes.size(); ++index) {
            if (layout.pageOfRequest[index] == page) {
                CHECK_EQUAL(layout.rects[index].size.width, sizes[index].width);
                CHECK_EQUAL(layout.rects[index].size.height, sizes[index].height);
                rects.push_back(layout.rects[index]);
            }
        }
        double covered = 0;
        for (size_t a = 0; a < rects.size(); ++a) {
            const ipr::Rect &rect = rects[a];
            CHECK(rect.origin.x >= 0 && rect.origin.y >= 0);
            CHECK(rect.origin.x + rect.size.width <= extent.width && rect.origin.y + rect.size.height <= extent.height);
            covered += area(rect);
            for (size_t b = a + 1; b < rects.size(); ++b) {
                CHECK(!overlaps(rect, rects[b]));
            }
        }
        CHECK(covered <= static_cast<double>(extent.width) * extent.height);
    }
}

void stagingLayoutPlacesEveryRaster() {
    CHECK(layoutStagingRegions({}, 64).pages.empty());
    checkStagingLayout({{5, 3}}, 64);
    checkStagingLayout({{16, 16}, {16, 16}, {16, 16}, {16, 16}}, 64);
    checkStagingLayout({{7, 9}, {13, 2}, {1, 1}, {30, 5}, {3, 17}, {64, 1}, {1, 64}}, 64);
    // Rasters taller than one page holds together start new pages.
    const std::vector<ipr::Size> tall = {{40, 50}, {40, 50}, {40, 50}, {10, 3}};
    checkStagingLayout(tall, 64);
    CHECK(layoutStagingRegions(tall, 64).pages.size() >= 2);
    uint32_t seed = 12345;
    const auto next = [&seed](int limit) {
        seed = seed * 1664525u + 1013904223u;
        return 1 + static_cast<int>((seed >> 8) % static_cast<uint32_t>(limit));
    };
    for (int trial = 0; trial < 40; ++trial) {
        std::vector<ipr::Size> sizes;
        const int count = next(60);
        for (int index = 0; index < count; ++index) {
            sizes.push_back({static_cast<double>(next(120)), static_cast<double>(next(90))});
        }
        checkStagingLayout(sizes, 256);
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"slotDimensions", slotDimensions},
        {"admission", admission},
        {"atlasKinds", atlasKinds},
        {"rebuildDecision", rebuildDecision},
        {"packing", packing},
        {"placementKeepsUnchangedSlots", placementKeepsUnchangedSlots},
        {"placementGrowsAndRepacks", placementGrowsAndRepacks},
        {"placementSequenceKeepsInvariants", placementSequenceKeepsInvariants},
        {"placementUnderLimitKeepsEveryRequestAccounted", placementUnderLimitKeepsEveryRequestAccounted},
        {"rasterHelpers", rasterHelpers},
        {"marginOfChain", marginOfChain},
        {"stagingLayoutPlacesEveryRaster", stagingLayoutPlacesEveryRaster},
    });
}
