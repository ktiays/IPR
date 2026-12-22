//
//  Created by ktiays on 2026/10/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropUpdate.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ChromaticAberrationFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/LuminanceColorMapFilter.h"
#include "Scene/ImageContent.h"
#include "Support/TestSupport.h"
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

using namespace ipr::rendering;
using iprtest::require;

class TestBuffer : public BackdropBuffer {};

const PixelBounds updateBounds{0, 0, 400, 300};

std::shared_ptr<ipr::BackdropLayer>
member(ipr::Rect bounds, std::vector<std::shared_ptr<ipr::Filter>> filters = {}) {
    auto layer = std::make_shared<ipr::BackdropLayer>();
    layer->setBounds(bounds);
    layer->setGroupName("group");
    layer->setFilters(std::move(filters));
    return layer;
}

std::shared_ptr<ipr::BlurFilter> blur(double radius) {
    auto filter = std::make_shared<ipr::BlurFilter>();
    filter->setRadius(radius);
    return filter;
}

/// Prepares `layers` in order, each placed at its offset in the update's pixels.
struct Members {
    BackdropLists lists;
    std::vector<std::shared_ptr<ipr::BackdropLayer>> layers;
    std::vector<ipr::Point> offsets;
    std::vector<std::shared_ptr<BackdropState>> states;

    void add(const std::shared_ptr<ipr::BackdropLayer> &layer, ipr::Point offset = {}) {
        layers.push_back(layer);
        offsets.push_back(offset);
    }

    BackdropUpdate
    prepare(uint32_t seed, double time = 0, bool invalidates = true, const void *target = nullptr) {
        BackdropUpdate update(lists, seed, time, updateBounds, target);
        states.clear();
        for (size_t index = 0; index < layers.size(); ++index) {
            const auto state = lists.commitLayer(layers[index]);
            states.push_back(state);
            update.prepareLayer(
                state,
                *layers[index],
                backdropMemberProperties(*layers[index]),
                index,
                translation(offsets[index].x, offsets[index].y),
                {ProjectionBoundsKind::Finite, layers[index]->bounds()},
                true
            );
        }
        if (invalidates) {
            update.invalidateBackdrops(updateBounds, nullptr, 0);
        }
        update.addedAllContexts();
        return update;
    }

    BackdropGroup &group() {
        return *states.front()->group;
    }
};

std::shared_ptr<ipr::ChromaticAberrationFilter> aberration(double red, double blue, bool extendsEdges) {
    auto filter = std::make_shared<ipr::ChromaticAberrationFilter>();
    filter->setRedOffset({red, 0});
    filter->setBlueOffset({blue, 0});
    filter->setExtendsEdges(extendsEdges);
    return filter;
}

void testMergedFilters() {
    {
        // Chromatic aberration filters merge when their three channel offsets match, ignoring `extendsEdges`.
        Members members;
        members.add(member({0, 0, 40, 30}, {aberration(-2, 2, true), blur(10)}));
        members.add(member({0, 0, 40, 30}, {aberration(-2, 2, false), blur(10)}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.size() == 2, "aberrations of equal offsets merge");
        require(ipr::rendering::filtersMerge(*aberration(-2, 2, true), *aberration(-2, 2, false)), "the edge mode is not compared");
        require(!ipr::rendering::filtersMerge(*aberration(-2, 2, true), *aberration(-2, 3, true)), "a blue offset differs");
        auto green = aberration(-2, 2, true);
        green->setGreenOffset({0, 1});
        require(!ipr::rendering::filtersMerge(*aberration(-2, 2, true), *green), "a green offset differs");
    }
    {
        Members members;
        members.add(member({0, 0, 40, 30}, {aberration(-2, 2, true)}));
        members.add(member({0, 0, 40, 30}, {aberration(-1, 2, true)}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.empty(), "aberrations of different offsets do not merge");
    }
    {
        Members members;
        members.add(member({0, 0, 40, 30}, {blur(10)}));
        members.add(member({0, 0, 40, 30}, {blur(10)}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.size() == 1, "equal blurs merge");
    }
    {
        Members members;
        members.add(member({0, 0, 40, 30}, {blur(10)}));
        members.add(member({0, 0, 40, 30}, {blur(12)}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.empty(), "blurs of different radii do not merge");
    }
    {
        Members members;
        auto matrix = std::make_shared<ipr::ColorMatrixFilter>();
        members.add(member({0, 0, 40, 30}, {blur(10), matrix}));
        members.add(member({0, 0, 40, 30}, {blur(10), std::make_shared<ipr::GlassBackgroundFilter>()}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.size() == 1, "the prefix ends at the first difference");
    }
    {
        Members members;
        members.add(member({0, 0, 40, 30}, {std::make_shared<ipr::GlassBackgroundFilter>()}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.empty(), "the glass never merges, even with itself");
    }
    {
        Members members;
        members.add(member({0, 0, 40, 30}, {blur(10)}));
        auto second = member({0, 0, 40, 30}, {blur(10)});
        second->setDisableFilterCache(true);
        members.add(second);
        members.prepare(1).finish();
        require(members.group().mergedFilters.empty(), "disableFilterCache drops the merged filters");
    }
    {
        class StubMap final : public ipr::ImageSource {
        public:
            ipr::Size pixelSize() const override { return {4, 1}; }
            bool rasterize(size_t w, size_t h, ipr::Size, std::vector<uint8_t> &out) const override {
                out.assign(w * h * 4, 0);
                return true;
            }
        };
        auto mapA = std::make_shared<StubMap>();
        auto mapB = std::make_shared<StubMap>();
        auto makeColorMap = [](std::shared_ptr<const ipr::ImageSource> map, double amount, double overlay, double addWhite) {
            auto filter = std::make_shared<ipr::LuminanceColorMapFilter>();
            filter->setColorMap(std::move(map));
            filter->setAmount(amount);
            filter->setOverlayOpacity(overlay);
            filter->setAddWhite(addWhite);
            return filter;
        };
        Members members;
        members.add(member({0, 0, 40, 30}, {makeColorMap(mapA, 0.31, 0.4, 0.37275), blur(10)}));
        members.add(member({0, 0, 40, 30}, {makeColorMap(mapA, 0.31, 0.4, 0.37275), blur(10)}));
        members.prepare(1).finish();
        require(members.group().mergedFilters.size() == 2, "equal luminanceColorMap filters merge");
        require(!members.group().items[0].inPlace, "luminanceColorMap never filters in place");
        require(!ipr::rendering::filtersMerge(*makeColorMap(mapA, 0.31, 0.4, 0.37), *makeColorMap(mapB, 0.31, 0.4, 0.37)), "distinct colorMaps do not merge");
        require(!ipr::rendering::filtersMerge(*makeColorMap(mapA, 0.31, 0.4, 0.37), *makeColorMap(mapA, 0.5, 0.4, 0.37)), "different amounts do not merge");
        require(!ipr::rendering::filtersMerge(*makeColorMap(mapA, 0.31, 0.4, 0.37), *makeColorMap(mapA, 0.31, 0.2, 0.37)), "different overlayOpacities do not merge");
        require(!ipr::rendering::filtersMerge(*makeColorMap(mapA, 0.31, 0.4, 0.37), *makeColorMap(mapA, 0.31, 0.4, 0.2)), "different addWhites do not merge");
        auto withColor = makeColorMap(mapA, 0.31, 0.4, 0.37);
        withColor->setAddColor(ipr::Color{1, 0, 0, 1});
        require(!ipr::rendering::filtersMerge(*makeColorMap(mapA, 0.31, 0.4, 0.37), *withColor), "addColor difference prevents merge");
    }
    {
        Members members;
        members.add(member({0, 0, 0, 0}, {blur(10)}));
        members.prepare(1).finish();
        require(
            members.group().mergedFilters.empty(),
            "a layer whose bounds match its blur filter's input bounds aborts merging"
        );
    }
}

void testOrderMasterAndGroupRect() {
    Members members;
    members.add(member({0, 0, 40, 30}), {100, 100});
    members.add(member({0, 0, 20, 10}), {110, 105});
    members.add(member({0, 0, 60, 40}), {90, 90});
    auto update = members.prepare(1);
    const auto &group = members.group();
    require(group.items.size() == 3, "each member has an item");
    require(group.items.back().state == members.states[2].get(), "the master is the last member prepared");
    require(
        group.groupRect == ipr::Rect(0, 0, 60, 40),
        "the group rect is the master's rect united with the others' mapped into its layer"
    );
    require(group.items[0].contained && group.items[1].contained, "members inside the master are contained");
    require(update.records().size() == 3 && update.records()[2].index == 3, "records are numbered from one");
    update.finish();
    require(
        group.items[0].node == noNode && !group.items[0].contained,
        "the update's end releases the items' nodes"
    );
}

void testRecaptureTriggers() {
    int target = 0;
    Members members;
    members.add(member({0, 0, 40, 30}, {blur(10)}), {10, 10});
    // Without damage, only the triggers recapture.
    members.prepare(1, 0, false, &target).finish();
    auto &group = members.group();
    require(!group.recaptureRegion.empty(), "a group without a buffer recaptures its visible region");
    group.buffer = std::make_unique<TestBuffer>();
    group.buffer->target = &target;
    group.recaptureRegion.clear();
    members.prepare(2, 0, false, &target).finish();
    require(group.recaptureRegion.empty(), "an unchanged group with a buffer recaptures nothing");
    members.layers[0]->setBounds({0, 0, 50, 30});
    members.prepare(3, 0, false, &target).finish();
    require(group.recaptureRegion == group.visibleRegion, "a changed rect recaptures the visible region");
    group.recaptureRegion.clear();
    members.layers[0]->setFilters({});
    members.prepare(4, 0, false, &target).finish();
    require(!group.recaptureRegion.empty(), "a changed merged-filter count recaptures");
    group.recaptureRegion.clear();
    int other = 0;
    members.prepare(5, 0, false, &other).finish();
    require(!group.recaptureRegion.empty(), "a buffer of another target recaptures");
}

void testUpdateRate() {
    int target = 0;
    Members members;
    auto layer = member({0, 0, 40, 30});
    layer->setUpdateRate(0.25);
    members.add(layer, {10, 10});
    members.prepare(1, 10, true, &target).finish();
    auto &group = members.group();
    auto &state = *members.states[0];
    group.buffer = std::make_unique<TestBuffer>();
    group.buffer->target = &target;
    state.lastCaptureTime = 10;
    group.recaptureRegion.clear();
    members.prepare(2, 10.1, true, &target).finish();
    require(state.pending && group.recaptureRegion.empty(), "damage before the rate has passed is held");
    members.prepare(3, 10.3, true, &target).finish();
    require(!group.recaptureRegion.empty(), "a pending state recaptures once the rate has passed");
    require(state.dueSeed == 3, "the state is due in that update");
}

void testScaledDamageOutset() {
    int target = 0;
    Members members;
    auto layer = member({0, 0, 40, 30});
    layer->setScale(0.5);
    members.add(layer, {10, 10});
    members.prepare(1, 0, false, &target).finish();
    auto &group = members.group();
    group.buffer = std::make_unique<TestBuffer>();
    group.buffer->target = &target;
    group.recaptureRegion.clear();
    BackdropUpdate update(members.lists, 2, 0, updateBounds, &target);
    update.prepareLayer(
        members.lists.commitLayer(layer),
        *layer,
        backdropMemberProperties(*layer),
        0,
        translation(10, 10),
        {ProjectionBoundsKind::Finite, layer->bounds()},
        true
    );
    update.invalidateBackdrops({20, 20, 4, 4}, nullptr, 0);
    update.addedAllContexts();
    require(
        group.recaptureRegion.size() == 1 && group.recaptureRegion[0] == PixelBounds{19, 19, 6, 6},
        "a scaled group's damage is outset by ceil(0.5 / scale)"
    );
    update.finish();
}

} // namespace

int main() {
    try {
        testMergedFilters();
        testOrderMasterAndGroupRect();
        testRecaptureTriggers();
        testUpdateRate();
        testScaledDamageOutset();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Backdrop update tests passed\n";
    return 0;
}
