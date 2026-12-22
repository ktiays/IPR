//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RasterCache.h"
#include "Rendering/ResourceBudget.h"
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace ipr;
using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

namespace {

constexpr uint64_t megabyte = 1024 * 1024;

void coldAdmissionFitsTheRoomLeft() {
    ResourceBudget budget(100 * megabyte);
    budget.setReportedBytes(ResourceCategory::Pool, 60 * megabyte);
    budget.setReportedBytes(ResourceCategory::Atlas, 10 * megabyte);
    require(
        budget.admit(ResourceCategory::Raster, 20 * megabyte, 1) != 0,
        "an entry that fits beside the reported bytes is admitted"
    );
    require(
        budget.admit(ResourceCategory::Backdrop, 20 * megabyte, 1) == 0,
        "one that does not fit is rejected without anything to evict"
    );
    require(budget.residentBytes() == 90 * megabyte, "the total counts reported bytes and entries");
    require(
        budget.bytes(ResourceCategory::Raster) == 20 * megabyte &&
            budget.bytes(ResourceCategory::Backdrop) == 0,
        "each category reports its own bytes"
    );
    require(
        budget.admit(ResourceCategory::Raster, 200 * megabyte, 1e12) == 0,
        "an entry larger than the total is never admitted"
    );
    require(budget.statistics().rejections == 2, "both rejections are counted");
    budget.setReportedBytes(ResourceCategory::Shadow, 3 * megabyte);
    require(
        budget.bytes(ResourceCategory::Shadow) == 3 * megabyte && budget.residentBytes() == 93 * megabyte,
        "retained shadow textures contribute once to reported resident bytes"
    );
    budget.setReportedBytes(ResourceCategory::Shadow, 0);
    require(budget.residentBytes() == 90 * megabyte, "releasing shadow textures clears their report");
}

void leastRecentlyUsedEvictionAcrossCaches() {
    ResourceBudget budget(30 * megabyte);
    std::vector<ResourceBudget::EntryID> evicted;
    budget.setEvict(ResourceCategory::Raster, [&](ResourceBudget::EntryID id) { evicted.push_back(id); });
    budget.setEvict(ResourceCategory::Backdrop, [&](ResourceBudget::EntryID id) { evicted.push_back(id); });
    const auto oldest = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    budget.endFrame(1);
    const auto middle = budget.admit(ResourceCategory::Backdrop, 10 * megabyte, 1);
    budget.endFrame(2);
    const auto newest = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    budget.endFrame(3);
    budget.completeSubmission(3);
    const auto incoming = budget.admit(ResourceCategory::Backdrop, 10 * megabyte, 1);
    require(incoming != 0, "a full budget admits by evicting");
    require(
        evicted.size() == 1 && evicted[0] == oldest,
        "the least recently used entry goes first, whatever its cache"
    );
    require(
        budget.bytes(ResourceCategory::Raster) == 10 * megabyte &&
            budget.bytes(ResourceCategory::Backdrop) == 20 * megabyte,
        "the evicted bytes leave their category"
    );
    (void)middle;
    (void)newest;
}

void warmEntriesAreProtectedByTheirReuse() {
    ResourceBudget budget(20 * megabyte);
    const auto reused = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    const auto idle = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    for (uint64_t submission = 1; submission <= 4; ++submission) {
        budget.use(reused);
        budget.endFrame(submission);
    }
    budget.completeSubmission(4);
    require(
        budget.admit(ResourceCategory::Backdrop, 10 * megabyte, 1) != 0,
        "a cheap entry may replace an idle one"
    );
    require(
        budget.entryCount() == 2 && budget.bytes(ResourceCategory::Raster) == 10 * megabyte,
        "the reused entry stays and the idle one is evicted"
    );
    budget.endFrame(5);
    budget.completeSubmission(5);
    require(
        budget.admit(ResourceCategory::Backdrop, 20 * megabyte, 1) == 0,
        "an entry worth less per byte than the reused one cannot evict it"
    );
    (void)idle;
}

void costOutweighsRecency() {
    ResourceBudget budget(20 * megabyte);
    const auto expensive = budget.admit(ResourceCategory::Backdrop, 10 * megabyte, 1000);
    budget.endFrame(1);
    budget.completeSubmission(1);
    require(
        budget.admit(ResourceCategory::Raster, 10 * megabyte, 1) != 0, "the room left admits a cheap entry"
    );
    budget.endFrame(2);
    budget.completeSubmission(2);
    require(
        budget.admit(ResourceCategory::Raster, 10 * megabyte, 1) != 0, "a cheap entry evicts the cheap one"
    );
    require(
        budget.bytes(ResourceCategory::Backdrop) == 10 * megabyte,
        "the expensive entry, although older, stays"
    );
    (void)expensive;
}

void entriesInFlightRetireUntilCompletion() {
    ResourceBudget budget(20 * megabyte);
    const auto entry = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    budget.use(entry);
    budget.endFrame(7);
    require(
        budget.admit(ResourceCategory::Raster, 20 * megabyte, 1e9) == 0,
        "an entry a submission still reads is not evicted to make room"
    );
    budget.release(entry);
    require(
        budget.bytes(ResourceCategory::Raster) == 0 &&
            budget.bytes(ResourceCategory::Retired) == 10 * megabyte,
        "a released entry in flight is counted as retired"
    );
    budget.setReportedBytes(ResourceCategory::Retired, 3 * megabyte);
    require(
        budget.bytes(ResourceCategory::Retired) == 13 * megabyte,
        "the pool's retired textures add to the budget's own"
    );
    budget.completeSubmission(6);
    require(budget.retiredEntryBytes() == 10 * megabyte, "an earlier completion releases nothing");
    budget.completeSubmission(7);
    require(budget.retiredEntryBytes() == 0, "the reading submission's completion releases the bytes");
}

void growthOfAReportedCategoryTrimsTheCaches() {
    ResourceBudget budget(40 * megabyte);
    std::vector<ResourceBudget::EntryID> evicted;
    budget.setEvict(ResourceCategory::Raster, [&](ResourceBudget::EntryID id) { evicted.push_back(id); });
    const auto first = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    budget.endFrame(1);
    const auto second = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    budget.endFrame(2);
    budget.completeSubmission(2);
    budget.setReportedBytes(ResourceCategory::Pool, 25 * megabyte);
    budget.endFrame(0);
    require(
        evicted.size() == 1 && evicted[0] == first,
        "frame end evicts least recently used entries until the total fits"
    );
    require(budget.residentBytes() <= 40 * megabyte, "and the total fits");
    (void)second;
}

void memoryPressureEvictsEverything() {
    ResourceBudget budget(100 * megabyte);
    size_t evictions = 0;
    budget.setEvict(ResourceCategory::Raster, [&](ResourceBudget::EntryID) { evictions += 1; });
    budget.setEvict(ResourceCategory::Backdrop, [&](ResourceBudget::EntryID) { evictions += 1; });
    const auto inFlight = budget.admit(ResourceCategory::Raster, 10 * megabyte, 1);
    budget.admit(ResourceCategory::Backdrop, 10 * megabyte, 1);
    budget.use(inFlight);
    budget.endFrame(3);
    budget.completeSubmission(2);
    budget.evictAll();
    require(evictions == 2 && budget.entryCount() == 0, "every entry is evicted");
    require(
        budget.bytes(ResourceCategory::Retired) == 20 * megabyte,
        "entries the last submission reads stay counted"
    );
    budget.completeSubmission(3);
    require(budget.residentBytes() == 0, "until it completes");
}

void rasterCacheFollowsTheBudget() {
    ResourceBudget budget(12 * megabyte);
    RasterCache<int> cache;
    cache.attachBudget(&budget, ResourceCategory::Raster);
    auto first = std::make_shared<Layer>();
    auto second = std::make_shared<Layer>();
    const RasterCacheKey key{1, {}, 1};
    const auto retain = [] { return std::make_shared<int>(1); };
    cache.beginFrame([](const auto &) { return true; });
    cache.store(first, key, 8 * megabyte, retain, 1);
    cache.store(first, key, 8 * megabyte, retain, 1);
    require(
        cache.find(first, key) != nullptr && budget.bytes(ResourceCategory::Raster) == 8 * megabyte,
        "a stable raster is admitted and counted"
    );
    budget.endFrame(1);
    budget.completeSubmission(1);
    cache.beginFrame([](const auto &) { return true; });
    cache.store(second, key, 8 * megabyte, retain, 1);
    cache.store(second, key, 8 * megabyte, retain, 1);
    require(cache.find(second, key) != nullptr, "the second raster is admitted");
    require(
        cache.find(first, key) == nullptr && cache.bytes() == 8 * megabyte,
        "the evicted first raster left the cache"
    );
    budget.endFrame(2);
    cache.beginFrame([&](const auto &layer) { return layer != second; });
    require(
        budget.bytes(ResourceCategory::Raster) == 0 &&
            budget.bytes(ResourceCategory::Retired) == 8 * megabyte,
        "a raster whose layer left the scene is released and retires while in flight"
    );
    cache.store(first, key, 64 * megabyte, retain, 1);
    cache.store(first, key, 64 * megabyte, retain, 1);
    require(cache.find(first, key) == nullptr, "the cache's own cap still applies");
}

void defaultTotal() {
    require(
        defaultResourceBudgetBytes(2ull * 1024 * megabyte) == 256 * megabyte, "a small device keeps 256 MB"
    );
    require(
        defaultResourceBudgetBytes(8ull * 1024 * megabyte) == 512 * megabyte,
        "a sixteenth of memory in between"
    );
    require(defaultResourceBudgetBytes(128ull * 1024 * megabyte) == 1024 * megabyte, "at most 1 GB");
}

} // namespace

int main() {
    try {
        coldAdmissionFitsTheRoomLeft();
        leastRecentlyUsedEvictionAcrossCaches();
        warmEntriesAreProtectedByTheirReuse();
        costOutweighsRecency();
        entriesInFlightRetireUntilCompletion();
        growthOfAReportedCategoryTrimsTheCaches();
        memoryPressureEvictsEverything();
        rasterCacheFollowsTheBudget();
        if (!std::getenv("IPR_RESOURCE_BUDGET_MB")) {
            defaultTotal();
        }
        std::cout << "Resource budget tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
