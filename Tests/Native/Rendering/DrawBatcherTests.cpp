//
//  Created by ktiays on 2026/9/13.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/DrawBatcher.h"
#include <cmath>
#include <memory>

#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

struct Item {
    int id;
};
using Batcher = DrawBatcher<std::shared_ptr<Item>, int>;

std::shared_ptr<Item> append(Batcher &batcher, int key, ipr::Rect rect) {
    static int next = 0;
    auto item = std::make_shared<Item>(Item{next++});
    batcher.append(item, key, rect);
    return item;
}

void rectGeometry() {
    CHECK(hasExtent({0, 0, 1, 1}));
    CHECK(hasExtent({0, 0, -1, 1}));
    CHECK_FALSE(hasExtent({0, 0, 0, 1}));
    CHECK_FALSE(hasExtent({NAN, 0, 1, 1}));
    CHECK_FALSE(hasExtent({INFINITY, INFINITY, 0, 0}));
    CHECK(overlaps({0, 0, 10, 10}, {5, 5, 10, 10}));
    CHECK_FALSE(overlaps({0, 0, 10, 10}, {10, 0, 10, 10}));
    CHECK(overlaps({10, 10, -10, -10}, {5, 5, 1, 1}));
    CHECK_FALSE(overlaps({0, 0, 10, 10}, {5, 5, 0, 10}));
    const ipr::Rect both = united(ipr::Rect{0, 0, 2, 2}, {5, -1, 1, 1});
    CHECK_EQUAL(both.origin.x, 0);
    CHECK_EQUAL(both.origin.y, -1);
    CHECK_EQUAL(both.size.width, 6);
    CHECK_EQUAL(both.size.height, 3);
}

// Overlapping items with one key share a draw; painter's order is kept across keys.
void mergesOverlappingItemsWithOneKey() {
    Batcher batcher;
    const auto a = append(batcher, 1, {0, 0, 10, 10});
    const auto b = append(batcher, 1, {5, 5, 10, 10});
    const auto c = append(batcher, 1, {12, 12, 10, 10});
    CHECK_EQUAL(batcher.batches().size(), 1u);
    const auto &items = batcher.batches().front().items;
    CHECK(items.size() == 3 && items[0] == a && items[1] == b && items[2] == c);
    batcher.reset();
    CHECK(batcher.batches().empty());
}

void keepsPaintersOrderAcrossKeys() {
    Batcher batcher;
    const auto a = append(batcher, 1, {0, 0, 10, 10});
    const auto b = append(batcher, 2, {5, 5, 10, 10});     // overlaps a: new batch
    const auto c = append(batcher, 1, {12, 12, 10, 10});   // overlaps b: cannot rejoin a
    CHECK_EQUAL(batcher.batches().size(), 3u);
    const auto d = append(batcher, 1, {40, 40, 10, 10});   // nearest key-1 batch is the last
    const auto e = append(batcher, 2, {60, 60, 10, 10});   // overlaps nothing: joins b's batch
    CHECK_EQUAL(batcher.batches().size(), 3u);
    const auto f = append(batcher, 2, {41, 41, 5, 5});
    CHECK_EQUAL(batcher.batches().size(), 4u);
    const auto &batches = batcher.batches();
    CHECK(batches[0].items == std::vector<std::shared_ptr<Item>>{a});
    CHECK(batches[1].items == std::vector<std::shared_ptr<Item>>({b, e}));
    CHECK(batches[2].items == std::vector<std::shared_ptr<Item>>({c, d}));
    CHECK(batches[3].items == std::vector<std::shared_ptr<Item>>{f});
    CHECK(batches[0].key == 1 && batches[1].key == 2);
}

void rectWithoutExtentNeverBlocks() {
    Batcher batcher;
    const auto a = append(batcher, 1, {0, 0, 10, 10});
    append(batcher, 2, {0, 0, 0, 0});
    append(batcher, 2, {NAN, 0, 10, 10});
    append(batcher, 2, {INFINITY, INFINITY, 0, 0});
    const auto c = append(batcher, 1, {5, 5, 10, 10});   // overlaps a, but nothing between them has extent
    CHECK_EQUAL(batcher.batches().size(), 2u);
    CHECK(batcher.batches()[0].items == std::vector<std::shared_ptr<Item>>({a, c}));
    CHECK_EQUAL(batcher.batches()[1].items.size(), 3u);
    CHECK_FALSE(batcher.batches()[1].bounds.has_value());
}

void lookBackIsCapped() {
    Batcher batcher;
    append(batcher, 0, {0, 0, 1, 1});
    for (int key = 1; key <= static_cast<int>(Batcher::kMaxLookBack); ++key) {
        append(batcher, key, {100.0 * key, 0, 1, 1});   // disjoint batches with foreign keys
    }
    append(batcher, 0, {0, 50, 1, 1});   // key 0 lies beyond the cap: a new batch
    CHECK_EQUAL(batcher.batches().size(), Batcher::kMaxLookBack + 2);
}

void backdropReadsIncludeMarginsAndPixelAlignment() {
    Batcher batcher;
    append(batcher, 0, {0, 0, 10, 10});
    CHECK_FALSE(batcher.requiresFlushForRead({12, 0, 5, 5}, 0, 2));
    CHECK(batcher.requiresFlushForRead({12, 0, 5, 5}, 3, 2));
    CHECK(batcher.requiresFlushForRead({9, 0, 5, 5}, 0, 2));
    append(batcher, 1, {20, 0, 0.25, 5});
    CHECK(batcher.requiresFlushForRead({20.4, 0, 5, 5}, 0, 2));
    CHECK_FALSE(batcher.requiresFlushForRead({20.4, 0, 5, 5}, 0, 10));
    for (int key = 2; key < 30; ++key) {
        append(batcher, key, {100.0 * key, 0, 1, 1});
    }
    CHECK(batcher.requiresFlushForRead({0, 0, 5, 5}, 0, 2));
    CHECK(batcher.requiresFlushForRead({0, 0, 5, 5}, NAN, 2));
    CHECK(batcher.requiresFlushForRead({0, 0, 5, 5}, 0, 0));
    batcher.reset();
    CHECK_FALSE(batcher.requiresFlushForRead({0, 0, 5, 5}, 0, 2));
}

} // namespace

int main() {
    return iprtest::runTests({
        {"rectGeometry", rectGeometry},
        {"backdropReadsIncludeMarginsAndPixelAlignment", backdropReadsIncludeMarginsAndPixelAlignment},
        {"mergesOverlappingItemsWithOneKey", mergesOverlappingItemsWithOneKey},
        {"keepsPaintersOrderAcrossKeys", keepsPaintersOrderAcrossKeys},
        {"rectWithoutExtentNeverBlocks", rectWithoutExtentNeverBlocks},
        {"lookBackIsCapped", lookBackIsCapped},
    });
}
