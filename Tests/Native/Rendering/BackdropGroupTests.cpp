//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropGroup.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/BackdropLayer.h"
#include "Scene/PortalLayer.h"
#include "Support/TestSupport.h"
#include <iostream>
#include <memory>
#include <stdexcept>

namespace {

using ipr::rendering::BackdropBuffer;
using ipr::rendering::BackdropLists;
using iprtest::require;

std::shared_ptr<ipr::BackdropLayer> backdrop(std::optional<std::string> name, double scale = 1) {
    auto layer = std::make_shared<ipr::BackdropLayer>();
    layer->setBounds({0, 0, 40, 30});
    layer->setGroupName(std::move(name));
    layer->setScale(scale);
    return layer;
}

void testGroupIdentity() {
    BackdropLists lists;
    const auto first = lists.commitLayer(backdrop("bar"));
    const auto second = lists.commitLayer(backdrop("bar"));
    require(first != second && first->group == second->group, "layers of one name share a group");
    require(
        lists.commitLayer(backdrop("bar", 0.5))->group != first->group, "a different scale is another group"
    );
    require(lists.commitLayer(backdrop("other"))->group != first->group, "a different name is another group");
    auto global = backdrop("bar");
    global->setGroupNamespace(ipr::BackdropGroupNamespace::global);
    require(lists.commitLayer(global)->group != first->group, "a different namespace is another group");
    // The scale is compared as the float the render copy carries.
    require(
        lists.commitLayer(backdrop("bar", 0.1))->group ==
            lists.commitLayer(backdrop("bar", (double)0.1f))->group,
        "scales equal as floats share a group"
    );
    const auto unnamed = lists.commitLayer(backdrop(std::nullopt));
    require(
        unnamed->group != lists.commitLayer(backdrop(std::nullopt))->group,
        "a layer without a name has a group of its own"
    );
    auto inPlace = backdrop("bar");
    inPlace->setAllowsInPlaceFiltering(true);
    require(lists.commitLayer(inPlace)->group != first->group, "in-place filtering drops the group name");
}

void testReuseAcrossCommits() {
    BackdropLists lists;
    auto named = backdrop("bar");
    const auto state = lists.commitLayer(named);
    require(lists.commitLayer(named) == state, "an unchanged layer keeps its state");
    named->setUpdateRate(0.25);
    require(lists.commitLayer(named) == state, "a changed named layer finds its state again");
    named->setGroupName("other");
    const auto renamed = lists.commitLayer(named);
    require(renamed != state && renamed->group != state->group, "a new name is a new state in another group");

    auto unnamed = backdrop(std::nullopt);
    const auto unnamedState = lists.commitLayer(unnamed);
    require(lists.commitLayer(unnamed) == unnamedState, "an unchanged unnamed layer keeps its state");
    unnamed->setUpdateRate(0.25);
    const auto recommitted = lists.commitLayer(unnamed);
    require(
        recommitted != unnamedState && recommitted->group != unnamedState->group,
        "a changed unnamed layer is a new state with a new group"
    );
}

void testSubStates() {
    BackdropLists lists;
    const auto state = lists.commitLayer(backdrop("bar"));
    require(lists.update(state, {}, false, 1) == state, "a node outside replays uses the layer's state");
    const auto replay = lists.update(state, {7}, false, 1);
    require(replay != state && replay->isSubState, "a replay uses a sub-state");
    require(replay->group == state->group, "a replay that joins groups shares the group by name");
    require(lists.update(state, {7}, false, 1) == replay, "a replay keeps its sub-state");
    const auto isolated = lists.update(state, {8}, true, 1);
    require(isolated->group != state->group, "a replay that does not join groups has a group of its own");
    lists.collect(2, nullptr);
    require(state->subStates.empty(), "collect releases the sub-states the update did not use");
}

class TestBuffer : public BackdropBuffer {};

void testCollect() {
    BackdropLists lists;
    int target = 0;
    const auto visible = lists.commitLayer(backdrop("visible"));
    const auto hidden = lists.commitLayer(backdrop("hidden"));
    hidden->empty = true;
    for (const auto &state : {visible, hidden}) {
        state->group->buffer = std::make_unique<TestBuffer>();
        state->group->buffer->target = &target;
        state->group->items.push_back({state.get(), 3, true, 1});
    }
    lists.collect(1, &target);
    require(visible->group->buffer && visible->group->items.size() == 1, "a visible state keeps its group");
    require(
        !hidden->group->buffer && hidden->group->items.empty(), "a group without a visible state is collected"
    );

    const auto other = lists.commitLayer(backdrop("other"));
    other->empty = true;
    other->group->buffer = std::make_unique<TestBuffer>();
    int otherTarget = 0;
    other->group->buffer->target = &otherTarget;
    lists.collect(2, &target);
    require(other->group->buffer != nullptr, "collect releases only the buffers of its target");
    lists.collect(3, nullptr);
    require(!other->group->buffer, "collect without a target releases every buffer");
}

void testFinishUpdate() {
    BackdropLists lists;
    const auto state = lists.commitLayer(backdrop("bar"));
    auto &group = *state->group;
    group.updateSeed = 4;
    group.finalizeSeed = 4;
    group.items.push_back({state.get(), 2, true, 4});
    group.buffer = std::make_unique<TestBuffer>();
    group.groupRect = ipr::Rect(0, 0, 40, 30);
    lists.finishUpdate({state}, 4, nullptr);
    require(group.updateSeed == 0 && group.finalizeSeed == 0, "the update's end leaves the group");
    require(
        group.items.size() == 1 && group.items[0].node == ipr::rendering::noNode && !group.items[0].contained,
        "items lose their node and containment"
    );
    require(group.buffer != nullptr, "a group with a rect keeps its buffer");
    group.updateSeed = 5;
    group.groupRect = ipr::Rect(0, 0, 40, 0);
    lists.finishUpdate({state}, 5, nullptr);
    require(!group.buffer, "a group whose rect is empty releases its buffer");
}

void testSceneSnapshot() {
    using namespace ipr::rendering;
    auto root = std::make_shared<ipr::Layer>();
    auto content = std::make_shared<ipr::Layer>();
    auto member = backdrop("bar");
    content->addSublayer(member);
    root->addSublayer(content);
    auto sharing = std::make_shared<ipr::PortalLayer>();
    sharing->setSourceLayer(content);
    sharing->setAllowsBackdropGroups(true);
    root->addSublayer(sharing);
    auto isolating = std::make_shared<ipr::PortalLayer>();
    isolating->setSourceLayer(content);
    root->addSublayer(isolating);

    SceneSnapshot scene;
    const auto prepare = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root, [](const auto &) { return ProjectionBounds{}; }, [](const auto &, const auto &) {}, 2
        );
        scene.updateComposition();
        return scene.updateBackdrops(0, {0, 0, 400, 300}, 2, nullptr).seed();
    };
    prepare();
    const auto instances = scene.instances(*member);
    require(instances.size() == 3, "the member has its placement and two replays");
    const auto &own = scene.backdropState(instances[0]);
    const auto &shared = scene.backdropState(instances[1]);
    const auto &isolated = scene.backdropState(instances[2]);
    require(own && !own->isSubState, "the placement uses the layer's state");
    require(
        shared->isSubState && shared->group == own->group &&
            shared->source == BackdropSourceKey{sharing->renderID()},
        "a replay through a portal that allows groups shares the group, keyed by its portal"
    );
    require(isolated->isSubState && isolated->group != own->group, "the other replay has a group of its own");
    scene.finishBackdropUpdate();
    scene.releaseFrame();
    prepare();
    require(
        scene.backdropState(scene.instances(*member)[1]) == shared, "the next update reuses the sub-state"
    );
    scene.finishBackdropUpdate();
    scene.releaseFrame();
}

} // namespace

int main() {
    try {
        testGroupIdentity();
        testReuseAcrossCommits();
        testSubStates();
        testCollect();
        testFinishUpdate();
        testSceneSnapshot();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    std::cout << "Backdrop group tests passed\n";
    return 0;
}
