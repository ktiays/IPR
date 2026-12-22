//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RectGeometry.h"
#include "Rendering/SDFField.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/VariableBlurFilter.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>

using namespace ipr;
using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

namespace {

/// The union of a field's placed element rectangles in its own coordinates: it depends on the
/// element sublayers, as the renderer's field does.
std::optional<Rect> fieldExtent(const SDFLayer &field) {
    const auto sdf = sdfField(field);
    if (!sdf) {
        return std::nullopt;
    }
    std::optional<Rect> extent;
    for (const auto &element : sdf->elements) {
        const Rect &r = element.rect;
        for (const Point corner : {Point{r.origin.x, r.origin.y}, Point{r.origin.x + r.size.width, r.origin.y},
                 Point{r.origin.x + r.size.width, r.origin.y + r.size.height}, Point{r.origin.x, r.origin.y + r.size.height}}) {
            const Point placed = element.placement.apply(corner);
            extent = united(extent, Rect{placed.x, placed.y, 0, 0});
        }
    }
    return extent;
}

/// A layer with content covers its bounds, a field its elements; the backdrop and portal
/// layers have none of their own.
ProjectionBounds prepareContent(const std::shared_ptr<Layer> &layer, NodeID) {
    if (const auto *field = dynamic_cast<const SDFLayer *>(layer.get())) {
        const auto extent = fieldExtent(*field);
        return extent ? ProjectionBounds{ProjectionBoundsKind::Finite, *extent} : ProjectionBounds{};
    }
    if (layer->name() == std::optional<std::string>("content")) {
        return {ProjectionBoundsKind::Finite, layer->bounds()};
    }
    return {};
}

Transform3D scaling(double scale) {
    return Transform3D::scale(scale, scale);
}

Transform3D rotation(double angle) {
    return Transform3D::rotation(angle, 0, 0, 1);
}

std::shared_ptr<Layer> makeLayer(Rect bounds, Point position, bool content = true) {
    auto layer = std::make_shared<Layer>();
    layer->setBounds(bounds);
    layer->setPosition(position);
    if (content) {
        layer->setName("content");
    }
    return layer;
}

/// A snapshot driven the way the renderer drives it: the root's rendering observers deliver every
/// change, each frame begins incrementally, and verification compares it with a full walk.
struct Scene {
    std::shared_ptr<Layer> root = makeLayer({0, 0, 200, 200}, {100, 100});
    SceneSnapshot snapshot;
    std::vector<NodeID> finished;

    Scene() {
        root->addRenderingObserver(this, [this](Layer &changed, LayerChange change) {
            snapshot.noteChange(changed, change);
        });
    }

    ~Scene() {
        root->removeRenderingObserver(this);
    }

    /// Prepares one frame and returns whether the node table was reused.
    bool frame() {
        finished.clear();
        snapshot.beginIncrementalFrame();
        const bool reused = snapshot.prepareLayersIncrementally(root, prepareContent, [this](const auto &, const auto &geometry) {
            finished.push_back(geometry.node);
        }, 2);
        const auto differences = snapshot.verifyAgainstFullWalk(root, prepareContent, 2);
        for (const auto &difference : differences) {
            std::cerr << difference << '\n';
        }
        require(differences.empty(), "the incremental preparation matches a full walk");
        snapshot.updateComposition();
        requireCompositionMatchesFullWalk();
        snapshot.releaseFrame();
        return reused;
    }

    void requireCompositionMatchesFullWalk() {
        SceneSnapshot full;
        full.beginFrame();
        full.prepareLayers(root, [](const auto &layer) { return prepareContent(layer, noNode); }, [](const auto &, const auto &) {}, 2);
        full.updateComposition();
        const auto &expected = full.composition().nodes;
        const auto &actual = snapshot.composition().nodes;
        require(expected.size() == actual.size(), "the composition has one entry per node");
        for (size_t node = 0; node < expected.size(); ++node) {
            require(expected[node].route == actual[node].route && expected[node].projected == actual[node].projected &&
                expected[node].deferredProjection == actual[node].deferredProjection &&
                expected[node].deferredComposite == actual[node].deferredComposite &&
                expected[node].hasConsumers == actual[node].hasConsumers,
                ("the composition matches a full walk at node " + std::to_string(node)).c_str());
        }
        require(full.filterSources().size() == snapshot.filterSources().size(), "the filter sources match a full walk");
        for (size_t index = 0; index < full.filterSources().size(); ++index) {
            require(full.filterSources()[index].source == snapshot.filterSources()[index].source &&
                full.filterSources()[index].consumerNode == snapshot.filterSources()[index].consumerNode,
                "each filter source matches a full walk");
        }
    }

    NodeID node(const std::shared_ptr<Layer> &layer, size_t instance = 0) const {
        return snapshot.instances(*layer)[instance];
    }

    bool finishedNode(NodeID node) const {
        return std::find(finished.begin(), finished.end(), node) != finished.end();
    }
};

void unchangedFramesRecomputeNothing() {
    Scene scene;
    auto child = makeLayer({0, 0, 20, 20}, {10, 10});
    scene.root->addSublayer(child);
    require(!scene.frame(), "the first frame builds the table");
    require(scene.frame(), "a frame without changes reuses it");
    require(scene.snapshot.recomputedNodes() == 0 && scene.finished.empty(), "and recomputes no node");
}

void hierarchyChangesRebuild() {
    Scene scene;
    auto child = makeLayer({0, 0, 20, 20}, {10, 10});
    scene.root->addSublayer(child);
    scene.frame();
    scene.root->addSublayer(makeLayer({0, 0, 5, 5}, {50, 50}));
    require(!scene.frame(), "an added sublayer rebuilds the table");
    child->removeFromSuperlayer();
    require(!scene.frame(), "a removed sublayer rebuilds it");
    require(scene.frame(), "and the next unchanged frame reuses it");
}

void portalInstancesFollowTheirModel() {
    Scene scene;
    auto source = makeLayer({0, 0, 30, 30}, {20, 20});
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({0, 0, 60, 60});
    portal->setPosition({120, 120});
    portal->setSourceLayer(source);
    scene.root->addSublayer(source);
    scene.root->addSublayer(portal);
    scene.frame();
    require(scene.snapshot.instances(*source).size() == 2, "the source has its own instance and the portal's replay");
    source->setBounds({0, 0, 90, 90});
    require(scene.frame(), "a size change reuses the table");
    require(scene.finishedNode(scene.node(source, 0)) && scene.finishedNode(scene.node(source, 1)),
        "both instances of the model are recomputed");
    require(scene.finishedNode(scene.node(portal)), "the portal's extent includes its replay");
}

void matchedReplayFollowsItsSourcesAncestors() {
    Scene scene;
    auto group = makeLayer({0, 0, 100, 100}, {50, 50}, false);
    auto source = makeLayer({0, 0, 30, 30}, {20, 20});
    group->addSublayer(source);
    auto host = makeLayer({0, 0, 100, 100}, {150, 150}, false);
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({0, 0, 30, 30});
    portal->setPosition({15, 15});
    portal->setSourceLayer(source);
    portal->setMatchesPosition(true);
    portal->setMatchesTransform(true);
    host->addSublayer(portal);
    scene.root->addSublayer(group);
    scene.root->addSublayer(host);
    scene.frame();
    const NodeID replay = scene.node(source, 1);
    require(
        scene.snapshot.replayPlacement(replay)->position == Point{-80, -80}, "the replay sits on its source"
    );
    // Neither the portal nor the source changes: the source's superlayer moves.
    group->setPosition({70, 60});
    require(scene.frame(), "a moved source ancestor reuses the table");
    require(
        scene.snapshot.replayPlacement(replay)->position == Point{-60, -70},
        "and the replay follows the source"
    );
    require(
        scene.finishedNode(replay) && scene.finishedNode(scene.node(portal)),
        "the replay and its portal are recomputed"
    );
    // The portal's ancestor moves: the replay stays on the source.
    host->setPosition({160, 150});
    require(scene.frame(), "a moved portal ancestor reuses the table");
    require(
        scene.snapshot.replayPlacement(replay)->position == Point{-70, -70},
        "and the replay stays on its source"
    );
    portal->setMatchesPosition(false);
    scene.frame();
    require(
        scene.snapshot.replayPlacement(replay)->position == Point{15, 15},
        "clearing the flag centres the replay on the portal"
    );
}

void movingChildUpdatesAncestors() {
    Scene scene;
    auto container = makeLayer({0, 0, 40, 40}, {20, 20}, false);
    auto child = makeLayer({0, 0, 10, 10}, {5, 5});
    auto sibling = makeLayer({0, 0, 10, 10}, {150, 150});
    container->addSublayer(child);
    scene.root->addSublayer(container);
    scene.root->addSublayer(sibling);
    scene.frame();
    const auto before = scene.snapshot.geometry(scene.node(container)).boundingBox;
    child->setPosition({300, 5});
    require(scene.frame(), "a moved child reuses the table");
    require(!(scene.snapshot.geometry(scene.node(container)).boundingBox.rect == before.rect),
        "the container's extent follows the child although the child's size is unchanged");
    require(!scene.finishedNode(scene.node(sibling)), "an unaffected sibling is not recomputed");
}

void contentOffsetShiftsSublayers() {
    Scene scene;
    auto scroller = makeLayer({0, 0, 100, 100}, {50, 50}, false);
    auto row = makeLayer({0, 0, 100, 20}, {50, 10});
    scroller->addSublayer(row);
    scene.root->addSublayer(scroller);
    scene.frame();
    scroller->setBounds({0, 40, 100, 100});
    require(scene.frame(), "a content offset reuses the table");
    require(scene.finishedNode(scene.node(scroller)), "the scrolled container is recomputed");
}

void backdropContainerTransformRoundTrip() {
    Scene scene;
    auto container = makeLayer({0, 0, 100, 100}, {50, 50}, false);
    auto content = makeLayer({0, 0, 100, 100}, {50, 50});
    auto backdrop = std::make_shared<BackdropLayer>();
    backdrop->setBounds({0, 0, 40, 40});
    backdrop->setPosition({50, 50});
    backdrop->setFilters({std::make_shared<ColorMatrixFilter>()});
    container->addSublayer(content);
    container->addSublayer(backdrop);
    scene.root->addSublayer(container);
    scene.frame();
    container->setTransform(scaling(1.5));
    require(scene.frame(), "a transform reuses the table");
    const auto &scaled = scene.snapshot.composition().nodes[scene.node(container)];
    require(scaled.mapped && !scaled.projected, "the scaled container draws its per-pixel backdrop under its mapping");
    backdrop->setFilters({std::make_shared<VariableBlurFilter>()});
    require(scene.frame(), "a filter change reuses the table");
    require(scene.snapshot.composition().nodes[scene.node(container)].projected,
        "a filter that cannot carry the scale keeps its scaled container projected");
    backdrop->setFilters({std::make_shared<ColorMatrixFilter>()});
    const Transform3D rotation{0.8, 0.6, 0, 0, -0.6, 0.8, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    container->setTransform(rotation);
    require(scene.frame(), "a rotation reuses the table");
    require(scene.snapshot.composition().nodes[scene.node(container)].projected, "the rotated container is projected");
    container->setTransform(Transform3D{});
    require(scene.frame(), "and so does the return to identity");
    const auto &identity = scene.snapshot.composition().nodes[scene.node(container)];
    require(!identity.projected && !identity.mapped, "the container is direct again");
}

void colorOnlyChangeKeepsExtents() {
    Scene scene;
    auto container = makeLayer({0, 0, 60, 60}, {30, 30}, false);
    auto tile = makeLayer({0, 0, 20, 20}, {10, 10});
    container->addSublayer(tile);
    scene.root->addSublayer(container);
    scene.frame();
    const uint64_t rootRevision = scene.root->rasterRevision();
    tile->setNeedsContentUpdate();
    require(scene.frame(), "a content change reuses the table");
    require(scene.root->rasterRevision() > rootRevision, "the content version reaches the root");
    require(scene.finishedNode(scene.node(tile)) && scene.finishedNode(scene.node(container)),
        "the changed layer and its parent are recomputed");
    require(!scene.finishedNode(0), "the extent stops at the first ancestor whose extent is unchanged");
}

void opacityChangesTheRoute() {
    Scene scene;
    auto group = makeLayer({0, 0, 60, 60}, {30, 30}, false);
    group->addSublayer(makeLayer({0, 0, 40, 40}, {20, 20}));
    group->addSublayer(makeLayer({0, 0, 40, 40}, {30, 30}));
    scene.root->addSublayer(group);
    scene.frame();
    const auto direct = scene.snapshot.composition().nodes[scene.node(group)].route;
    group->setOpacity(0.5);
    require(scene.frame(), "an opacity change reuses the table");
    require(scene.snapshot.composition().nodes[scene.node(group)].route != direct,
        "overlapping translucent children move the group offscreen");
}

void filterSourceSwitch() {
    Scene scene;
    auto first = makeLayer({0, 0, 20, 20}, {10, 10});
    auto second = makeLayer({0, 0, 20, 20}, {40, 10});
    auto consumer = makeLayer({0, 0, 60, 60}, {100, 100});
    auto filter = std::make_shared<DisplacementMapFilter>();
    filter->setAmount(4);
    filter->setMap(first);
    consumer->setFilters({filter});
    scene.root->addSublayer(first);
    scene.root->addSublayer(second);
    scene.root->addSublayer(consumer);
    scene.frame();
    require(scene.snapshot.composition().nodes[scene.node(first)].hasConsumers, "the first map feeds the consumer");
    filter->setMap(second);
    require(scene.frame(), "a filter source change reuses the table");
    require(scene.snapshot.composition().nodes[scene.node(second)].hasConsumers &&
        !scene.snapshot.composition().nodes[scene.node(first)].hasConsumers,
        "the bindings follow the new source and release the old one");
}

void ancestorTransform() {
    Scene scene;
    auto outer = makeLayer({0, 0, 80, 80}, {40, 40}, false);
    auto inner = makeLayer({0, 0, 40, 40}, {20, 20}, false);
    inner->addSublayer(makeLayer({0, 0, 10, 10}, {5, 5}));
    outer->addSublayer(inner);
    scene.root->addSublayer(outer);
    scene.frame();
    outer->setTransform(rotation(0.3));
    require(scene.frame(), "an ancestor transform reuses the table");
}

void filterSupportGrowsTheAncestor() {
    Scene scene;
    auto container = makeLayer({0, 0, 100, 100}, {50, 50}, false);
    auto blurred = makeLayer({0, 0, 20, 20}, {50, 50});
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(2);
    blurred->setFilters({blur});
    container->addSublayer(blurred);
    scene.root->addSublayer(container);
    scene.frame();
    const auto before = scene.snapshot.geometry(scene.node(blurred)).boundingBox.rect;
    blur->setRadius(40);
    require(scene.frame(), "a filter parameter change reuses the table");
    const auto after = scene.snapshot.geometry(scene.node(blurred)).boundingBox.rect;
    require(after.size.width > before.size.width, "the blurred layer's extent grows with the filter's support");
    require(scene.finishedNode(scene.node(container)), "and its ancestor is recomputed");
}

void hiddenConsumer() {
    Scene scene;
    auto map = makeLayer({0, 0, 20, 20}, {10, 10});
    auto consumer = makeLayer({0, 0, 60, 60}, {100, 100});
    auto filter = std::make_shared<DisplacementMapFilter>();
    filter->setAmount(4);
    filter->setMap(map);
    consumer->setFilters({filter});
    consumer->setCompositesInParent(false);
    scene.root->addSublayer(map);
    scene.root->addSublayer(consumer);
    scene.frame();
    map->setBounds({0, 0, 30, 30});
    require(scene.frame(), "a hidden consumer's source change reuses the table");
    consumer->setCompositesInParent(true);
    require(scene.frame(), "and so does showing the consumer");
}

void releasedLayersRebuild() {
    Scene scene;
    auto child = makeLayer({0, 0, 20, 20}, {10, 10});
    scene.root->addSublayer(child);
    scene.frame();
    std::weak_ptr<Layer> released = child;
    child->removeFromSuperlayer();
    child.reset();
    require(released.expired(), "the snapshot keeps no strong reference between frames");
    require(!scene.frame(), "a released layer rebuilds the table");
}

void glassRegionFollowsItsShapeField() {
    Scene scene;
    auto panel = std::make_shared<BackdropLayer>();
    panel->setBounds({0, 0, 128, 128});
    panel->setPosition({64, 64});
    auto shape = std::make_shared<SDFLayer>();
    shape->setBounds({0, 0, 128, 128});
    shape->setPosition({64, 64});
    shape->setEffect(SDFOutputEffect{});
    auto element = std::make_shared<SDFElementLayer>();
    element->setFrame({24, 24, 80, 80});
    element->setCornerRadius(40);
    shape->addSublayer(element);
    panel->addSublayer(shape);
    auto glass = std::make_shared<GlassBackgroundFilter>();
    glass->setShape(shape);
    panel->setFilters({glass});
    scene.root->addSublayer(panel);
    scene.frame();
    const auto before = scene.snapshot.geometry(scene.node(panel)).boundingBox.rect;
    element->setFrame({44, 44, 40, 40});
    element->setCornerRadius(20);
    require(scene.frame(), "an element geometry change reuses the table");
    const auto after = scene.snapshot.geometry(scene.node(panel)).boundingBox.rect;
    require(after.size.width < before.size.width, "the panel's output region shrinks with its shape's field");
}

void subtreeEndsFollowPreOrder() {
    Scene scene;
    auto container = makeLayer({0, 0, 40, 40}, {20, 20}, false);
    auto nested = makeLayer({0, 0, 20, 20}, {10, 10}, false);
    nested->addSublayer(makeLayer({0, 0, 5, 5}, {2, 2}));
    container->addSublayer(nested);
    container->addSublayer(makeLayer({0, 0, 5, 5}, {30, 30}));
    auto sibling = makeLayer({0, 0, 5, 5}, {150, 150});
    scene.root->addSublayer(container);
    scene.root->addSublayer(sibling);
    scene.frame();
    require(scene.snapshot.subtreeEnd(0) == 6, "the root's subtree is the whole table");
    require(scene.snapshot.subtreeEnd(scene.node(container)) == scene.node(sibling), "a subtree ends where its next sibling starts");
    require(scene.snapshot.subtreeEnd(scene.node(sibling)) == scene.node(sibling) + 1, "a leaf's subtree is itself");
}

void unreportedChangeFailsVerification() {
    auto root = makeLayer({0, 0, 200, 200}, {100, 100});
    auto child = makeLayer({0, 0, 20, 20}, {10, 10});
    root->addSublayer(child);
    SceneSnapshot snapshot;
    const auto prepare = [&] {
        snapshot.beginIncrementalFrame();
        snapshot.prepareLayersIncrementally(root, prepareContent, [](const auto &, const auto &) {}, 2);
    };
    prepare();
    snapshot.releaseFrame();
    child->setBounds({0, 0, 80, 80});
    prepare();
    require(!snapshot.verifyAgainstFullWalk(root, prepareContent, 2).empty(),
        "a change the snapshot was not told about is reported as a difference");
    snapshot.releaseFrame();
}

} // namespace

int main() {
    try {
        unchangedFramesRecomputeNothing();
        hierarchyChangesRebuild();
        portalInstancesFollowTheirModel();
        matchedReplayFollowsItsSourcesAncestors();
        movingChildUpdatesAncestors();
        contentOffsetShiftsSublayers();
        backdropContainerTransformRoundTrip();
        colorOnlyChangeKeepsExtents();
        opacityChangesTheRoute();
        filterSourceSwitch();
        ancestorTransform();
        filterSupportGrowsTheAncestor();
        hiddenConsumer();
        releasedLayersRebuild();
        glassRegionFollowsItsShapeField();
        subtreeEndsFollowPreOrder();
        unreportedChangeFailsVerification();
        std::cout << "Scene incremental tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
