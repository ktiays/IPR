//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SceneComposition.h"
#include "Rendering/ContextMapping.h"
#include "Rendering/RenderDependencies.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/BlurFilter.h"
#include "Scene/ColorMatrixFilter.h"
#include "Scene/GlassBackgroundFilter.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Rendering/FilterChain.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include "Scene/BackdropLayer.h"
#include "Scene/PortalLayer.h"
#include "Rendering/RasterGeometry.h"
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

static SceneNode child(NodeID parent, bool content = true) {
    SceneNode node;
    node.parent = parent;
    node.hasContent = content;
    return node;
}

static void explicitShadowCountsAsAContentContribution() {
    SceneNode layer;
    layer.hasShadow = true;
    layer.translucent = true;
    const auto shadowOnly = buildSceneComposition({layer}, {});
    require(
        shadowOnly.nodes[0].drawnEntries == 1 && !shadowOnly.nodes[0].groupsOpacity,
        "an explicit shadow alone is one content contribution"
    );
    layer.hasContent = true;
    const auto withContent = buildSceneComposition({layer}, {});
    require(
        withContent.nodes[0].drawnEntries == 2 && withContent.nodes[0].groupsOpacity,
        "shadow plus content applies layer opacity after their composition"
    );
    layer.hasContent = false;
    const auto withChild = buildSceneComposition({layer, child(0)}, {});
    require(
        withChild.nodes[0].drawnEntries == 2 && withChild.nodes[0].groupsOpacity,
        "shadow plus child is also a multi-content node"
    );
}

static void roundedClipGrouping() {
    SceneNode root;
    root.clipsRoundedBounds = true;
    auto single = buildSceneComposition({root, child(0)}, {});
    require(single.nodes[0].route == RenderRoute::Direct, "one rounded entry stays direct");
    auto multiple = buildSceneComposition({root, child(0), child(0)}, {});
    require(
        multiple.nodes[0].route == RenderRoute::Offscreen, "overlapping rounded children share edge coverage"
    );
    SceneNode masked = root;
    masked.masksCornersInPlace = true;
    auto inPlace = buildSceneComposition({masked, child(0), child(0)}, {});
    require(
        inPlace.nodes[0].route == RenderRoute::Direct,
        "a container that masks its corners in place stays direct over several entries"
    );
    SceneNode parent;
    parent.translucent = true;
    SceneNode nested = masked;
    nested.parent = 0;
    auto counted = buildSceneComposition({parent, nested, child(1), child(1)}, {});
    require(
        counted.nodes[1].drawnEntries == 2 && counted.nodes[0].route == RenderRoute::Offscreen,
        "its entries count as its parent's entries"
    );
}

/// A direct, axis-aligned container that clips to uniformly rounded bounds is drawn in place between
/// MaskCorners::begin and finish, with no entry count. A
/// container with an explicit radius array keeps IPR's own rule: in place, masking its corners, only
/// when an entry that reads the destination reaches a corner two or more of its entries reach;
/// otherwise its surface.
static void cornerMaskAdmission() {
    const auto scene = [](bool backdrop, ipr::Rect readerFrame, bool culled = false, bool explicitRadii = false) {
        auto root = std::make_shared<ipr::Layer>();
        root->setBounds({0, 0, 200, 200});
        auto container = std::make_shared<ipr::Layer>();
        container->setFrame({20, 20, 100, 60});
        if (explicitRadii) {
            container->setCornerRadii({12, 12, 12, 12});
        } else {
            container->setCornerRadius(12);
        }
        container->setClipToBounds(true);
        auto fill = std::make_shared<ipr::Layer>();
        fill->setFrame({-4, -4, 108, 68});
        std::shared_ptr<ipr::Layer> reader =
            backdrop ? std::static_pointer_cast<ipr::Layer>(std::make_shared<ipr::BackdropLayer>())
                     : std::make_shared<ipr::Layer>();
        reader->setFrame(readerFrame);
        if (culled) {
            reader->setOpacity(0);
        }
        if (backdrop) {
            auto blur = std::make_shared<ipr::BlurFilter>();
            blur->setRadius(4);
            reader->setFilters({blur});
        }
        container->addSublayer(fill);
        container->addSublayer(reader);
        // With the reader culled, a second entry in its corner keeps two entries there.
        auto second = std::make_shared<ipr::Layer>();
        second->setFrame({-2, -2, 16, 16});
        if (culled) {
            container->addSublayer(second);
        }
        root->addSublayer(container);
        // The fill and a plain reader draw their bounds; the backdrop draws what it captures.
        const auto prepare = [&](const std::shared_ptr<ipr::Layer> &layer, NodeID) {
            if (layer == fill || layer == second || (layer == reader && !backdrop)) {
                return ProjectionBounds{ProjectionBoundsKind::Finite, layer->bounds()};
            }
            return ProjectionBounds{};
        };
        SceneSnapshot snapshot;
        snapshot.beginIncrementalFrame();
        snapshot.prepareLayersIncrementally(root, prepare, [](const auto &, const auto &) {}, 1);
        snapshot.updateComposition(culled ? 0 : -1);
        return snapshot.composition().nodes[snapshot.nodeID(container)].route;
    };
    require(
        scene(true, {-2, -2, 30, 20}) == RenderRoute::Direct,
        "a backdrop in a corner the fill also reaches is drawn in the bracket"
    );
    require(
        scene(false, {-2, -2, 30, 20}) == RenderRoute::Direct,
        "overlapping entries that read nothing are drawn in the bracket: the clip is no surface reason"
    );
    require(
        scene(true, {40, 20, 20, 20}) == RenderRoute::Direct,
        "a backdrop away from every corner is drawn in the bracket"
    );
    require(
        scene(false, {-2, -2, 30, 20}, false, true) == RenderRoute::Direct,
        "an explicit radius array is drawn in the bracket too"
    );
    require(
        scene(true, {-2, -2, 30, 20}, false, true) == RenderRoute::Direct,
        "an explicit radius array with a reader in a reached corner masks the corner in place"
    );
    // Culling a transparent entry never changes the remaining pixels' rounded-clip coverage
    // (`applyCompositionCulling`): a container admitted for a reader that is culled stays in place,
    // and its masked corners cover the same pixels as with the reader. A group surface would change
    // the corner pixels on the frame the reader is culled; staying costs a copy and restoration while
    // the reader is invisible.
    require(
        scene(true, {-2, -2, 30, 20}, true, true) == RenderRoute::Direct,
        "a container whose only corner reader is culled stays in place, as routed with the reader"
    );
}

static void compositeAccessOrdering() {
    const ipr::Rect left{0, 0, 10, 10};
    const ipr::Rect right{20, 0, 10, 10};
    std::vector<CompositeAccess> accesses{
        {left, {}, false},
        {left, left, false},
        {left, left, false},
        {right, {}, false},
        {right, right, false},
        {right, right, false},
    };
    require(
        orderCompositeAccesses(accesses) == std::vector<size_t>({0, 3, 1, 4, 2, 5}),
        "independent material stages execute together"
    );
    const ipr::Rect third{40, 0, 10, 10};
    const ipr::Rect fourth{60, 0, 10, 10};
    const std::vector<CompositeAccess> crossRead{
        {left, {}, false},
        {left, right, false},
        {right, {}, false},
        {right, right, false},
        {third, {}, false},
        {third, third, false},
        {fourth, {}, false},
        {fourth, fourth, false},
    };
    const auto order = orderCompositeAccesses(crossRead);
    require(
        order == std::vector<size_t>({0, 4, 6, 1, 5, 7, 2, 3}),
        "a reordered schedule groups independent stages"
    );
    require(
        std::find(order.begin(), order.end(), 1) < std::find(order.begin(), order.end(), 2),
        "a later write cannot change an earlier capture"
    );
    accesses[2].barrier = true;
    require(orderCompositeAccesses(accesses).empty(), "unknown dependencies isolate both sides of a barrier");
    const std::vector<CompositeAccess> weakGrouping{
        {left, {}, false},
        {left, left, false},
        {right, right, false},
    };
    require(
        orderCompositeAccesses(weakGrouping).empty(),
        "small grouping opportunities retain material-local execution"
    );
    std::vector<CompositeAccess> large(257, {left, left, false});
    for (size_t index = 2; index < large.size(); ++index) {
        large[index].write = {20.0 * index, 0, 10, 10};
        large[index].read = large[index].write;
    }
    require(
        orderCompositeAccesses(large).empty(),
        "large lists retain declaration order without a redundant schedule"
    );
    require(orderCompositeAccesses({}).empty(), "empty lists retain declaration order");
    const std::vector<CompositeAccess> alreadyGrouped{
        {left, {}, false},
        {right, {}, false},
        {left, left, false},
        {right, right, false},
    };
    require(
        orderCompositeAccesses(alreadyGrouped).empty(),
        "an admitted schedule with unchanged order preserves painter-order optimizations"
    );
}

static void directResponseRequiresUnobservedOutput() {
    auto root = std::make_shared<ipr::Layer>();
    auto response = std::make_shared<ipr::BackdropLayer>();
    auto filter = std::make_shared<ipr::VibrantColorMatrixFilter>();
    response->setFilters({filter});
    auto consumer = std::make_shared<ipr::Layer>();
    SceneSnapshot scene;
    std::shared_ptr<ipr::Layer> child;
    auto eligible = [&] {
        scene.beginFrame();
        scene.appendLayer(root, noNode);
        scene.appendLayer(response, 0);
        scene.appendLayer(consumer, 0);
        if (child) {
            scene.appendLayer(child, 1);
        }
        scene.updateComposition();
        return scene.canCompositeBackdropFilter(1);
    };
    require(eligible(), "an unobserved pointwise response may composite directly");
    consumer->setContent(
        std::make_shared<ipr::LayerOutputContent>(std::make_shared<ipr::LayerOutput>(response))
    );
    require(!eligible(), "a live output requires the response's local raster");
    consumer->setContent(nullptr);
    auto reader = std::make_shared<ipr::Filter>();
    response->setFilters({filter, reader});
    require(!eligible(), "a following filter retains the ordinary chain");
    response->setFilters({filter});
    child = std::make_shared<ipr::Layer>();
    require(!eligible(), "a backdrop layer's sublayers draw over its filtered capture");
    child->setCompositesInParent(false);
    require(eligible(), "a sublayer kept out of its parent's drawing does not require color composition");
    child = std::make_shared<ipr::BackdropLayer>();
    child->setCompositesInParent(false);
    require(!eligible(), "a hidden backdrop child still requires deferred execution");
}

/// An ordinary layer whose only filter is a vibrant colour matrix reads the target beneath it: it is routed as a
/// backdrop whose content and sublayers are its coverage, so they do not keep it from compositing in
/// place; among other filters the matrix is not built.
static void vibrantCoverageRouting() {
    auto root = std::make_shared<ipr::Layer>();
    auto vibrant = std::make_shared<ipr::Layer>();
    vibrant->setFrame({0, 0, 20, 20});
    auto filter = std::make_shared<ipr::VibrantColorMatrixFilter>();
    filter->setBackdropAware(true);
    vibrant->setFilters({filter});
    auto glyph = std::make_shared<ipr::Layer>();
    glyph->setFrame({2, 2, 8, 8});
    SceneSnapshot scene;
    auto update = [&] {
        scene.beginFrame();
        scene.appendLayer(root, noNode);
        scene.appendLayer(vibrant, 0);
        scene.appendLayer(glyph, 1);
        scene.updateComposition();
    };
    update();
    require(
        scene.nodes()[1].drawsVibrantCoverage && scene.nodes()[1].capturesBackdrop,
        "a lone vibrant matrix draws over coverage"
    );
    require(
        scene.composition().nodes[1].route == RenderRoute::Backdrop,
        "a vibrant coverage layer is routed as a backdrop"
    );
    require(scene.composition().nodes[0].containsBackdrop, "its ancestors contain a backdrop");
    require(scene.canCompositeBackdropFilter(1), "its coverage does not keep it from compositing in place");
    require(
        ipr::rendering::vibrantCoverageFilter(*vibrant) == filter.get(),
        "the coverage filter is the layer's only filter"
    );
    vibrant->setFilters({filter, std::make_shared<ipr::ColorMatrixFilter>()});
    update();
    require(
        !scene.nodes()[1].drawsVibrantCoverage && ipr::rendering::hasUnbuiltVibrantFilter(*vibrant),
        "a vibrant matrix among other filters is not built"
    );
    auto backdrop = std::make_shared<ipr::BackdropLayer>();
    backdrop->setFilters({filter});
    require(
        !ipr::rendering::vibrantCoverageFilter(*backdrop) &&
            !ipr::rendering::hasUnbuiltVibrantFilter(*backdrop),
        "a backdrop layer's vibrant matrix maps its capture"
    );
}

static void colorMatrixRouting() {
    auto root = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 300, 240});
    auto parent = std::make_shared<ipr::Layer>();
    parent->setFrame({10, 10, 280, 220});
    auto group = std::make_shared<ipr::Layer>();
    group->setFrame({20, 20, 160, 120});
    auto first = std::make_shared<ipr::Layer>();
    first->setFrame({10, 10, 80, 60});
    first->setOpacity(0.5);
    group->addSublayer(first);
    parent->addSublayer(group);
    root->addSublayer(parent);
    ipr::ColorMatrix matrix;
    matrix.m11 = 0.2f;
    matrix.m12 = 0.7f;
    matrix.m13 = 0.1f;
    auto filter = std::make_shared<ipr::ColorMatrixFilter>();
    filter->setColorMatrix(matrix);
    group->setFilters({filter});
    std::vector<ipr::Layer *> drawn{first.get()};
    SceneSnapshot scene;
    const auto prepare = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root,
            [&](const auto &layer) {
                const bool draws = std::find(drawn.begin(), drawn.end(), layer.get()) != drawn.end();
                return draws ? ProjectionBounds{ProjectionBoundsKind::Finite, layer->bounds()}
                             : ProjectionBounds{};
            },
            [](const auto &, const auto &) {},
            2
        );
        scene.updateComposition();
    };
    const auto route = [&] { return scene.composition().nodes[scene.nodeID(group)].route; };
    prepare();
    require(route() == RenderRoute::Offscreen, "a color matrix over one entry renders its input offscreen");
    auto identity = std::make_shared<ipr::ColorMatrixFilter>();
    group->setFilters({identity, filter});
    prepare();
    require(
        route() == RenderRoute::Offscreen,
        "an identity filter is skipped and the matrix still renders offscreen"
    );
    group->setFilters({identity});
    prepare();
    require(
        route() == RenderRoute::Direct, "a layer whose filters are all identities needs no offscreen group"
    );
    auto blur = std::make_shared<ipr::BlurFilter>();
    blur->setRadius(0);
    group->setFilters({blur});
    prepare();
    require(route() == RenderRoute::Direct, "a zero-radius blur is an identity");
    blur->setRadius(4);
    prepare();
    require(route() == RenderRoute::Offscreen, "a positive radius blurs");
}

static void dependencyOrdering() {
    RenderDependencies graph{{{1, 2}, {3}, {3}, {}, {5}, {4}, {4}, {}}};
    const auto result = orderRenderDependencies(graph);
    require(
        result.executionOrder == std::vector<size_t>({3, 1, 2, 0, 7}),
        "shared inputs execute once, independent branches survive cycles"
    );
    require(
        result.failed == std::vector<bool>({false, false, false, false, true, true, true, false}),
        "cycles invalidate every dependent consumer"
    );
    require(
        result.cycles == std::vector<std::vector<size_t>>({{4, 5, 4}}),
        "cycle diagnostics retain a closed dependency path"
    );
    const auto invalid = orderRenderDependencies(RenderDependencies{{{0}, {20}, {1}, {}}});
    require(
        invalid.executionOrder == std::vector<size_t>({3}),
        "self references and unavailable dependencies fail without hiding unrelated output"
    );
}

static void preparedSceneGeometry() {
    auto root = std::make_shared<ipr::Layer>();
    auto first = std::make_shared<ipr::Layer>();
    auto second = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 10, 10});
    first->setFrame({20, 0, 10, 10});
    second->setFrame({0, 20, 10, 10});
    root->addSublayer(first);
    root->addSublayer(second);
    SceneSnapshot snapshot;
    std::vector<size_t> calls;
    snapshot.beginFrame();
    snapshot.prepareLayers(
        root,
        [&](const auto &layer) {
            const auto node = snapshot.nodeID(layer);
            calls.push_back(node * 2);
            if (layer == root) {
                root->setOpacity(0.5);
            }
            return ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 5, 5}};
        },
        [&](const auto &layer, const SceneSnapshot::LayerGeometryResult &geometry) {
            calls.push_back(geometry.node * 2 + 1);
            require(!geometry.cropsBackdropOutput, "ordinary geometry has no backdrop diagnostic");
            if (layer == root) {
                require(
                    geometry.boundingBox.rect == ipr::Rect(0, 0, 25, 25),
                    "parent geometry includes completed child extents at their layout origins, not bounds "
                    "that draw nothing"
                );
            }
        }
    );
    snapshot.updateComposition();
    require(
        calls == std::vector<size_t>({0, 2, 3, 4, 5, 1}),
        "preparation is pre-order and geometry completion is post-order"
    );
    require(
        !snapshot.composition().nodes[0].groupsOpacity,
        "routing captures layer state before content preparation callbacks"
    );
    require(
        snapshot.composition().executionOrder == std::vector<NodeID>({1, 2, 0}),
        "prepared geometry retains sibling painter order"
    );
}

static void glassOutputGeometry() {
    auto panel = std::make_shared<ipr::BackdropLayer>();
    panel->setFrame({0, 0, 480, 380});
    auto shape = std::make_shared<ipr::SDFLayer>();
    shape->setFrame(panel->bounds());
    shape->setEffect(ipr::SDFOutputEffect{});
    panel->addSublayer(shape);
    auto element = std::make_shared<ipr::SDFElementLayer>();
    element->setFrame({156, 136, 168, 108});
    element->setCornerRadius(54);
    shape->addSublayer(element);
    auto glass = std::make_shared<ipr::GlassBackgroundFilter>();
    glass->setShape(shape);
    panel->setFilters({glass});
    LayerGeometry geometry(panel->bounds(), {});
    geometry.applyFiltersAndClip(*panel, 2);
    require(
        geometry.boundingBox().rect == ipr::Rect{155, 135, 170, 110},
        "glass output uses the analytic silhouette plus a two-pixel guard"
    );
    require(shape->bounds() == panel->bounds(), "output restriction preserves the source domain");
    // The drop shadow reaches past the silhouette: the shape moved by its offset and outset by
    // twice its radius, plus the guard.
    glass->setDropShadow({0.4, 24, 0, 8, {0, 0, 0, 1}});
    LayerGeometry shadowed(panel->bounds(), {});
    shadowed.applyFiltersAndClip(*panel, 2);
    require(
        shadowed.boundingBox().rect == ipr::Rect{107, 95, 266, 206},
        "glass output includes its drop shadow's reach"
    );
    glass->setDropShadow(ipr::defaultGlassDropShadow());
    shape->setTransform(ipr::Transform3D::scale(2, 1));
    LayerGeometry fallback(panel->bounds(), {});
    fallback.applyFiltersAndClip(*panel, 2);
    require(fallback.boundingBox().rect == panel->bounds(), "transformed fields keep conservative bounds");
    shape->setTransform({});
    panel->addSublayer(std::make_shared<ipr::Layer>());
    LayerGeometry compositionFallback(panel->bounds(), {});
    compositionFallback.applyFiltersAndClip(*panel, 2);
    require(
        compositionFallback.boundingBox().rect == panel->bounds(),
        "additional children keep conservative bounds for refracted input"
    );
}

static void opacityAndBackdrop() {
    std::vector<SceneNode> nodes = {{}, child(0, false), child(1), child(1), child(0, false)};
    nodes[1].translucent = true;
    nodes[4].capturesBackdrop = true;
    const auto composition = buildSceneComposition(nodes, {});
    require(composition.valid, "valid tree");
    require(
        composition.executionOrder == std::vector<NodeID>({2, 3, 1, 4, 0}),
        "execution preserves child-before-parent and sibling order"
    );
    require(composition.nodes[0].containsBackdrop, "backdrop propagates to root");
    require(!composition.nodes[1].containsBackdrop, "backdrop does not affect siblings");
    require(composition.nodes[1].groupsOpacity, "overlapping entries require group opacity");
    require(composition.nodes[1].route == RenderRoute::Offscreen, "group isolation route");
    require(composition.nodes[0].drawnEntries == 2, "isolated groups contribute one entry each");
    require(composition.nodes[4].deferredComposite, "backdrop needs composite-time capture");
    require(composition.nodes[0].children == std::vector<NodeID>({1, 4}), "painter child order");

    nodes[1].hasFilters = true;
    nodes[1].translucent = false;
    nodes[3].capturesBackdrop = true;
    auto deferred = buildSceneComposition(nodes, {});
    require(deferred.nodes[1].deferredComposite, "ancestor color group defers for nested capture");
    nodes[1].transformClass = TransformClass::Projected;
    deferred = buildSceneComposition(nodes, {});
    require(
        deferred.nodes[1].deferredComposite && deferred.nodes[1].deferredProjection,
        "projected ancestor defers capture until composition"
    );
    require(deferred.nodes[1].projected, "projection is separate from untransformed route");
    nodes[1].hasRasterizer = true;
    deferred = buildSceneComposition(nodes, {});
    require(deferred.nodes[1].route == RenderRoute::Field, "field precedes ordinary color isolation");
    require(
        !deferred.nodes[1].deferredComposite && !deferred.nodes[1].deferredProjection,
        "field cannot capture a color target"
    );
}

static void sourceRouting() {
    std::vector<SceneNode> nodes = {{}, child(0, false), child(1), child(1), child(0)};
    nodes[0].hasFilters = true;
    nodes[1].translucent = true;
    auto composition = buildSceneComposition(nodes, {{2, 0}, {2, 1}, {4, 1}, {0, 0}, {noNode, 0}});
    require(
        composition.bindings ==
            std::vector<BindingStatus>{
                BindingStatus::Accepted,
                BindingStatus::Accepted,
                BindingStatus::Accepted,
                BindingStatus::Accepted,
                BindingStatus::MissingSource
            },
        "shared, sibling and self dependencies are represented; only missing instances are rejected before "
        "cycle detection"
    );
    require(composition.nodes[2].rastersOffscreen(), "a source owns one output");
    require(composition.nodes[1].groupsOpacity, "source references preserve parent opacity isolation");
    require(
        composition.nodes[1].route == RenderRoute::Offscreen,
        "references do not suppress ordinary composition"
    );
    for (int kind = 0; kind < 4; ++kind) {
        auto grouped = nodes;
        grouped[1].transformClass = kind == 0 ? TransformClass::Projected : TransformClass::Identity;
        grouped[1].hasFilters = kind == 1;
        grouped[1].hasRasterizer = kind == 2;
        grouped[1].capturesBackdrop = kind == 3;
        composition = buildSceneComposition(grouped, {{2, 0}});
        require(
            composition.bindings[0] == BindingStatus::Accepted,
            "intermediate rendering state does not change reference ownership"
        );
    }
}

static void nestedBindingsAreDeterministic() {
    const std::vector<SceneNode> nodes = {{}, child(0), child(1), child(2)};
    for (const auto &bindings : {
             std::vector<SourceBinding>{{1, 0}, {2, 0}, {3, 0}},
             std::vector<SourceBinding>{{3, 0}, {2, 0}, {1, 0}},
         }) {
        const auto composition = buildSceneComposition(nodes, bindings);
        require(composition.nodes[1].hasConsumers, "outer source retained");
        require(composition.nodes[2].hasConsumers, "middle source retained");
        require(composition.nodes[3].hasConsumers, "inner source retained regardless of declaration order");
        for (size_t i = 0; i < bindings.size(); ++i) {
            require(
                composition.bindings[i] == BindingStatus::Accepted, "nested outputs keep independent bindings"
            );
        }
    }
    const auto independentConsumer = buildSceneComposition(nodes, {{1, 0}, {2, 1}});
    require(
        independentConsumer.bindings[1] == BindingStatus::Accepted,
        "a source may itself consume its own descendant without an intervening bound source"
    );
}

static void treeValidationAndDeepTraversal() {
    require(buildSceneComposition({}, {}).valid, "empty composition");
    require(!buildSceneComposition({}, {{0, 0}}).valid, "bindings without a tree");
    require(!buildSceneComposition({child(0)}, {}).valid, "cyclic root");
    require(!buildSceneComposition({{}, {}}, {}).valid, "multiple roots");
    require(!buildSceneComposition({{}, child(2), child(0)}, {}).valid, "forward parent rejected");
    std::vector<SceneNode> nodes(10000);
    for (size_t i = 1; i < nodes.size(); ++i) {
        nodes[i] = child(i - 1, false);
    }
    nodes.back().hasContent = true;
    const auto composition = buildSceneComposition(nodes, {});
    require(composition.valid && composition.nodes[0].drawnEntries == 1, "deep traversal does not recurse");
}

static void rasterAlignment() {
    const auto fractional = rasterRectForEdges(-1.25, -2.5, 9.25, 18.25, 2, 16384);
    require(fractional.valid, "fractional raster is valid");
    require(fractional.pixelMinX == -3 && fractional.pixelMinY == -5, "negative origin rounds outward");
    require(
        fractional.pixelWidth == 22 && fractional.pixelHeight == 42, "pixel edges cover fractional bounds"
    );
    require(rasterRectForEdges(0, 0, 16384, 1, 1, 16384).valid, "dimension limit is inclusive");
    require(!rasterRectForEdges(0, 0, 16385, 1, 1, 16384).valid, "oversized raster rejected");
    require(!rasterRectForEdges(0, 0, 1, 1, 1, 0).valid, "caller controls backend dimension limit");
    require(!rasterRectForEdges(0, 0, 0, 1, 1, 16384).valid, "zero integral extent is invalid");
    const auto tiny = rasterRectForEdges(0.25, 0.25, 0.5, 0.5, 1, 16384);
    require(tiny.valid && tiny.pixelWidth == 1 && tiny.pixelHeight == 1, "subpixel region covers one pixel");
}

static void portalSourceHidingIsInstanceLocal() {
    auto root = std::make_shared<ipr::Layer>();
    auto container = std::make_shared<ipr::Layer>();
    auto source = std::make_shared<ipr::Layer>();
    auto first = std::make_shared<ipr::PortalLayer>();
    auto second = std::make_shared<ipr::PortalLayer>();
    auto outer = std::make_shared<ipr::PortalLayer>();
    root->addSublayer(container);
    container->addSublayer(source);
    first->setSourceLayer(source);
    second->setSourceLayer(source);
    outer->setSourceLayer(container);
    root->addSublayer(first);
    root->addSublayer(second);
    root->addSublayer(outer);
    SceneSnapshot scene;
    auto prepare = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root,
            [](const auto &) { return ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 16, 16}}; },
            [](const auto &, const auto &) {}
        );
        scene.updateComposition();
        scene.prepareRasterCaching(true, {});
    };
    auto visibleSources = [&] {
        size_t visible = 0;
        for (NodeID node = 0; node < scene.layers().size(); ++node) {
            if (scene.layers()[node] == source && scene.compositesInParent(node)) {
                ++visible;
            }
        }
        return visible;
    };
    prepare();
    require(visibleSources() == 4, "source hiding is opt-in for existing portals");
    const auto ordinarySignature = scene.rasterCacheState(scene.nodeID(container)).routingSignature;
    first->setHidesSourceLayer(true);
    prepare();
    require(
        visibleSources() == 3 && source->compositesInParent(),
        "ordinary placement is hidden without mutating source state or replays"
    );
    require(
        scene.rasterCacheState(scene.nodeID(container)).eligible &&
            scene.rasterCacheState(scene.nodeID(container)).routingSignature != ordinarySignature,
        "instance hiding changes the key of a dependency-closed cached parent"
    );
    first->setOpacity(0);
    prepare();
    require(visibleSources() == 3, "hiding is structural and remains stable while portal opacity animates");
    first->setHidesSourceLayerInOtherPortals(true);
    prepare();
    require(
        visibleSources() == 2,
        "ancestor replay hides the source but direct "
        "source replays remain visible"
    );
    first->setHidesSourceLayer(false);
    prepare();
    require(
        visibleSources() == 4 && scene.compositesInParent(scene.nodeID(source)),
        "other-portal suppression only extends an active source hiding request"
    );
    second->setHidesSourceLayer(true);
    first->removeFromSuperlayer();
    prepare();
    require(visibleSources() == 2, "removing one hiding portal preserves the remaining request");
    second->setSourceLayer(nullptr);
    prepare();
    require(visibleSources() == 2, "clearing the last source reference restores ordinary placement");
    require(
        scene.rasterCacheState(scene.nodeID(container)).eligible,
        "source restoration can reuse ordinary raster caching"
    );
    second->setSourceLayer(source);
    source->setCompositesInParent(false);
    prepare();
    // The replay preserves the source's hidden bit: a hidden source is hidden in every replay as well.
    require(visibleSources() == 0, "a source kept out of its parent is kept out of its replays too");
    second->removeFromSuperlayer();
    prepare();
    require(
        visibleSources() == 0 && !source->compositesInParent(),
        "removing a portal never undoes explicit source suppression"
    );
    source->setCompositesInParent(true);
    source->addSublayer(second);
    prepare();
    require(
        scene.compositesInParent(scene.nodeID(source)),
        "recursive replay cannot hide its otherwise valid ordinary source"
    );
    second->removeFromSuperlayer();
    container->removeFromSuperlayer();
    first->setHidesSourceLayer(true);
    first->setHidesSourceLayerInOtherPortals(false);
    container->addSublayer(first);
    prepare();
    require(
        visibleSources() == 1 && !scene.compositesInParent(scene.nodeID(source)),
        "a portal inside a detached ancestor replay hides its local sibling source"
    );
}

static void transformClassification() {
    auto make = [](std::initializer_list<std::pair<size_t, double>> terms) {
        auto entries = ipr::Transform3D::identity.values();
        for (auto [index, value] : terms) {
            entries[index] = value;
        }
        return ipr::Transform3D::fromValues(entries);
    };
    require(transformClass({}) == TransformClass::Identity, "the identity matrix is the identity class");
    require(
        transformClass(make({{12, 3}, {13, -0.5}})) == TransformClass::Rectilinear,
        "a translation is rectilinear"
    );
    require(
        transformClass(make({{0, 1.04}, {5, 1.04}})) == TransformClass::Rectilinear,
        "a uniform scale is rectilinear"
    );
    require(
        transformClass(make({{0, 1.015449}, {5, 1.013748}, {13, 0.24}})) == TransformClass::Rectilinear,
        "a non-uniform scale with a translation is rectilinear"
    );
    require(
        transformClass(make({{0, 2}, {5, 2}, {10, 0}, {14, 7}, {2, 3}})) == TransformClass::Rectilinear,
        "terms that act only on z do not change the class"
    );
    require(
        transformClass(make({{1, 1e-13}, {4, -1e-13}})) == TransformClass::Rectilinear,
        "floating-point residue in the off-diagonal terms is tolerated"
    );
    require(
        transformClass(make({{1, 1e-6}})) == TransformClass::Projected,
        "a skew beyond the residue is projected"
    );
    const double angle = 0.1;
    require(
        transformClass(
            make({{0, std::cos(angle)}, {1, std::sin(angle)}, {4, -std::sin(angle)}, {5, std::cos(angle)}})
        ) == TransformClass::Projected,
        "a rotation is projected"
    );
    require(transformClass(make({{4, 0.2}})) == TransformClass::Projected, "a skew is projected");
    require(
        transformClass(make({{11, -1.0 / 500}})) == TransformClass::Rectilinear,
        "a perspective term on z alone does not act on the plane"
    );
    require(
        transformClass(make({{3, 1e-12}})) == TransformClass::Projected,
        "a perspective term on x is projected"
    );
    require(transformClass(make({{15, 2}})) == TransformClass::Projected, "a homogeneous scale is projected");
    require(transformClass(make({{0, -1}})) == TransformClass::Projected, "a reflection is projected");
    require(transformClass(make({{5, 0}})) == TransformClass::Projected, "a degenerate scale is projected");

    auto root = std::make_shared<ipr::Layer>();
    auto scaled = std::make_shared<ipr::Layer>();
    root->addSublayer(scaled);
    SceneSnapshot snapshot;
    auto capture = [&] {
        snapshot.beginFrame();
        const auto parent = snapshot.appendLayer(root, noNode);
        snapshot.appendLayer(scaled, parent);
        snapshot.setHasContent(1, true);
        snapshot.updateComposition();
        return snapshot.composition().nodes[1];
    };
    scaled->setTransform(make({{0, 1.02}, {5, 1.02}}));
    require(capture().mapped && !capture().projected, "a rectilinear leaf draws under its context mapping");
    scaled->setFlipsHorizontalAxis(true);
    require(capture().projected && !capture().mapped, "a mirrored layer is routed as projected");
}

static void rectilinearRouting() {
    const auto scale = ipr::Transform3D::scale(1.015449, 1.013748);
    // Root, a scaled container, and two children of it.
    auto build = [&](auto configure) {
        std::vector<SceneNode> nodes = {child(noNode, false), child(0, false), child(1), child(1)};
        nodes[1].transformClass = TransformClass::Rectilinear;
        configure(nodes);
        return buildSceneComposition(nodes, {});
    };
    auto plain = build([](auto &) {});
    require(
        plain.nodes[1].mapped && !plain.nodes[1].projected && plain.nodes[1].route == RenderRoute::Direct,
        "a plain scaled container draws its children directly"
    );
    require(
        offscreenReason(child(0, false), plain.nodes[1]) == ipr::RenderPassReason::unattributed,
        "a mapped container has no pass reason"
    );
    auto nested = build([](auto &nodes) { nodes[3].transformClass = TransformClass::Rectilinear; });
    require(nested.nodes[1].mapped && nested.nodes[3].mapped, "nested rectilinear transforms compose");
    const auto projects = [&](auto configure, const char *message) {
        const auto composition = build(configure);
        require(composition.nodes[1].projected && !composition.nodes[1].mapped, message);
    };
    projects(
        [](auto &nodes) { nodes[3].transformClass = TransformClass::Projected; },
        "a rotated descendant keeps its scaled ancestor projected"
    );
    auto glass = build([](auto &nodes) { nodes[3].capturesBackdrop = true; });
    require(
        glass.nodes[1].mapped && glass.nodes[3].route == RenderRoute::Backdrop &&
            !glass.nodes[1].deferredComposite,
        "a backdrop under a scaled container captures the destination directly"
    );
    auto scaledGlass = build([](auto &nodes) {
        nodes[3].capturesBackdrop = true;
        nodes[3].transformClass = TransformClass::Rectilinear;
    });
    require(
        scaledGlass.nodes[1].mapped && scaledGlass.nodes[3].mapped &&
            scaledGlass.nodes[3].route == RenderRoute::Backdrop,
        "a scaled backdrop is drawn under the mapping too, capturing the target texel for texel"
    );
    projects(
        [](auto &nodes) {
            nodes[3].capturesBackdrop = true;
            nodes[3].transformClass = TransformClass::Projected;
        },
        "a rotated backdrop keeps its ancestor projected"
    );
    projects(
        [](auto &nodes) {
            nodes[3].capturesBackdrop = true;
            nodes[3].filtersCarryAxisScale = false;
        },
        "a backdrop filter measuring in layer points keeps its ancestor projected"
    );
    {
        // A group holding a backdrop keeps the target's grid too, so its own filters must carry the scale.
        std::vector<SceneNode> filtered = {child(noNode, false), child(0, false), child(1, false), child(2)};
        filtered[1].transformClass = TransformClass::Rectilinear;
        filtered[2].hasFilters = true;
        filtered[2].filtersCarryAxisScale = false;
        filtered[3].capturesBackdrop = true;
        require(
            buildSceneComposition(filtered, {}).nodes[1].projected,
            "a filtered group holding a backdrop whose filter cannot carry the scale keeps its ancestor "
            "projected"
        );
        filtered[2].filtersCarryAxisScale = true;
        require(
            buildSceneComposition(filtered, {}).nodes[1].mapped,
            "one whose filters carry it draws under the mapping"
        );
    }
    auto heldGlass = build([](auto &nodes) {
        nodes[3].capturesBackdrop = true;
        nodes[1].translucent = true;
    });
    require(
        heldGlass.nodes[1].mapped && heldGlass.nodes[1].route == RenderRoute::Offscreen &&
            heldGlass.nodes[1].deferredComposite,
        "a scaled group holding a backdrop composites over the target beneath it"
    );
    {
        std::vector<SceneNode> nested = {child(noNode, false), child(0, false), child(1), child(2)};
        nested[1].transformClass = TransformClass::Rectilinear;
        nested[2].capturesBackdrop = true;
        nested[3].capturesBackdrop = true;
        require(
            buildSceneComposition(nested, {}).nodes[1].projected,
            "a backdrop holding a backdrop keeps the container projected"
        );
    }
    // A surface inside is rasterized in its layer's space and composited stretched.
    auto filtered = build([](auto &nodes) { nodes[3].hasFilters = true; });
    require(
        filtered.nodes[1].mapped && filtered.nodes[3].route == RenderRoute::Offscreen,
        "a filtered descendant keeps its surface under the mapping"
    );
    auto grouped = build([](auto &nodes) { nodes[1].translucent = true; });
    require(
        grouped.nodes[1].mapped && grouped.nodes[1].route == RenderRoute::Offscreen,
        "a scaled group draws its surface under the mapping"
    );
    require(
        build([](auto &nodes) { nodes[3].drawsField = true; }).nodes[1].mapped,
        "a field is data under the mapping"
    );
    {
        std::vector<SceneNode> fieldWithGlass = {child(noNode, false), child(0, false), child(1), child(2)};
        fieldWithGlass[1].transformClass = TransformClass::Rectilinear;
        fieldWithGlass[2].hasRasterizer = true;
        fieldWithGlass[3].capturesBackdrop = true;
        require(
            buildSceneComposition(fieldWithGlass, {}).nodes[1].projected,
            "a backdrop in a field keeps the container projected"
        );
    }
    require(
        build([](auto &nodes) { nodes[3].drawsOutput = true; }).nodes[1].mapped,
        "an output reference draws under the mapping"
    );
    require(
        build([](auto &nodes) { nodes[3].replaysSource = true; }).nodes[1].mapped,
        "a portal replays under the mapping"
    );
    projects(
        [](auto &nodes) { nodes[3].minifiesTrilinearly = true; },
        "trilinear minification keeps the container projected"
    );
    projects(
        [](auto &nodes) { nodes[2].antialiasesEdges = true; },
        "antialiased edges keep the container projected"
    );
    std::vector<SceneNode> bound = {child(noNode, false), child(0, false), child(1), child(0)};
    bound[1].transformClass = TransformClass::Rectilinear;
    const auto reading = buildSceneComposition(bound, {{3, 2}});
    require(
        reading.nodes[1].projected,
        "a filter reading a source across the transform keeps its scaled ancestor projected"
    );
    const auto read = buildSceneComposition(bound, {{2, 3}});
    require(
        read.nodes[1].projected,
        "a filter source read across the transform keeps its scaled ancestor projected"
    );
    std::vector<SceneNode> sibling = {child(noNode, false), child(0, false), child(1), child(1)};
    sibling[1].transformClass = TransformClass::Rectilinear;
    const auto within = buildSceneComposition(sibling, {{3, 2}});
    require(within.nodes[1].mapped, "a binding under one transformed ancestor draws under its mapping");
    sibling[3].drawsOutput = true;
    require(
        buildSceneComposition(sibling, {{2, 3}}).nodes[1].mapped,
        "a layer output rasterized in its layer's space is mapped"
    );
    sibling.push_back(child(2));
    sibling[4].capturesBackdrop = true;
    require(
        buildSceneComposition(sibling, {{2, 3}}).nodes[1].projected,
        "a layer output whose source holds a backdrop keeps the container projected"
    );
    auto translucentLeaf = build([](auto &nodes) { nodes[2].translucent = true; });
    require(translucentLeaf.nodes[1].mapped, "a translucent leaf distributes its opacity under the mapping");

    // Culling a descendant does not move the container between projection and direct drawing.
    auto root = std::make_shared<ipr::Layer>();
    auto container = std::make_shared<ipr::Layer>();
    auto visible = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 64, 64});
    container->setFrame(root->bounds());
    container->setTransform(scale);
    auto hidden = std::make_shared<ipr::Layer>();
    hidden->setMinificationFilter(ipr::ContentFilter::Trilinear);
    hidden->setOpacity(0);
    container->addSublayer(visible);
    container->addSublayer(hidden);
    root->addSublayer(container);
    SceneSnapshot scene;
    root->addRenderingObserver(&scene, [&](ipr::Layer &layer, ipr::LayerChange change) {
        scene.noteChange(layer, change);
    });
    const auto prepare = [](const auto &, NodeID) {
        return ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 32, 32}};
    };
    auto update = [&](double threshold) {
        scene.releaseFrame();
        scene.beginIncrementalFrame();
        scene.prepareLayersIncrementally(root, prepare, [](const auto &, const auto &) {}, 1);
        scene.updateComposition(threshold);
        require(
            scene.verifyAgainstFullWalk(root, prepare, 1, threshold).empty(),
            "incremental routing of a scaled container matches a full rebuild"
        );
    };
    update(-1);
    const auto node = scene.nodeID(container);
    require(scene.composition().nodes[node].projected, "a trilinear child keeps the container projected");
    update(0);
    require(
        !scene.composition().nodes[scene.nodeID(hidden)].live && scene.composition().nodes[node].projected &&
            !scene.composition().nodes[node].mapped,
        "culling the transparent trilinear child keeps the container projected"
    );
    root->removeRenderingObserver(&scene);
}

static void sceneSnapshotComposition() {
    auto root = std::make_shared<ipr::Layer>();
    auto source = std::make_shared<ipr::SDFLayer>();
    root->addSublayer(source);
    auto first = std::make_shared<ipr::GlassForegroundFilter>();
    first->setShape(source);
    auto second = std::make_shared<ipr::GlassForegroundFilter>();
    second->setShape(source);
    root->setFilters({first, second});
    SceneSnapshot snapshot;
    auto capture = [&] {
        snapshot.beginFrame();
        const auto parent = snapshot.appendLayer(root, noNode);
        snapshot.appendLayer(source, parent);
        snapshot.setHasContent(parent, true);
        snapshot.updateComposition();
    };
    capture();
    require(
        snapshot.compositionChanged() && snapshot.composition().valid,
        "layer snapshots produce a valid composition"
    );
    require(
        snapshot.nodeID(root) == 0 && snapshot.nodeID(source) == 1 &&
            snapshot.layers() == std::vector<std::shared_ptr<ipr::Layer>>{root, source},
        "frame-local identity preserves append order"
    );
    require(
        snapshot.composition().bindings ==
                std::vector<BindingStatus>{BindingStatus::Accepted, BindingStatus::Accepted} &&
            snapshot.filterSources()[0].filter == first && snapshot.filterSources()[1].filter == second,
        "source declaration order preserves every accepted filter"
    );
    capture();
    require(!snapshot.compositionChanged(), "unchanged frame inputs reuse composition");
    root->setOpacity(0.5);
    capture();
    require(snapshot.compositionChanged(), "crossing opaque opacity changes the scene snapshot");
    root->setOpacity(0.25);
    capture();
    require(!snapshot.compositionChanged(), "opacity changes within translucency reuse composition");

    const std::weak_ptr<ipr::Filter> previous = first;
    auto replacement = std::make_shared<ipr::GlassForegroundFilter>();
    replacement->setShape(source);
    root->setFilters({replacement, second});
    first.reset();
    require(!previous.expired(), "the frame retains its captured filter identity until the next frame");
    capture();
    require(
        previous.expired() && !snapshot.compositionChanged() &&
            snapshot.filterSources()[0].filter == replacement,
        "equivalent topology reuses composition while refreshing filter ownership"
    );

    auto outside = std::make_shared<ipr::SDFLayer>();
    replacement->setShape(outside);
    capture();
    require(
        snapshot.nodeID(outside) == noNode && snapshot.compositionChanged() &&
            snapshot.composition().bindings ==
                std::vector<BindingStatus>{BindingStatus::MissingSource, BindingStatus::Accepted},
        "sources outside this frame invalidate the binding without claiming its valid sibling"
    );
    snapshot.beginFrame();
    const auto parent = snapshot.appendLayer(root, noNode);
    root->setOpacity(1);
    snapshot.appendLayer(source, parent);
    snapshot.setHasContent(parent, true);
    snapshot.updateComposition();
    require(!snapshot.compositionChanged(), "later model edits do not rewrite already captured node facts");
    capture();
    require(snapshot.compositionChanged(), "the next frame observes model changes made after capture");
}

static void rasterCacheEligibility() {
    auto root = std::make_shared<ipr::Layer>();
    auto field = std::make_shared<ipr::SDFLayer>();
    auto sibling = std::make_shared<ipr::Layer>();
    root->addSublayer(field);
    root->addSublayer(sibling);
    SceneSnapshot scene;
    auto capture = [&] {
        scene.beginFrame();
        scene.appendLayer(root, noNode);
        scene.appendLayer(field, 0);
        scene.appendLayer(sibling, 0);
        scene.setHasContent(1, true);
        scene.setHasContent(2, true);
        scene.updateComposition();
    };
    capture();
    scene.prepareRasterCaching(true, {});
    require(
        scene.rasterCacheState(0).eligible && !scene.rasterCacheState(1).eligible &&
            scene.rasterCacheState(1).reusable && scene.rasterCacheState(2).eligible,
        "an SDF field is no layer raster of its own, but a raster containing it is"
    );
    sibling->setFilters({std::make_shared<ipr::Filter>()});
    capture();
    scene.prepareRasterCaching(true, {});
    require(
        !scene.rasterCacheState(0).eligible && !scene.rasterCacheState(2).eligible,
        "unknown filters retain their non-cacheable default"
    );
    sibling->setFilters({std::make_shared<ipr::BlurFilter>()});
    capture();
    const NodeID excluded[] = {1, noNode};
    scene.prepareRasterCaching(true, excluded);
    require(
        !scene.rasterCacheState(0).eligible && !scene.rasterCacheState(1).eligible &&
            scene.rasterCacheState(2).eligible,
        "backend preparation exclusions propagate only through affected ancestors"
    );
    scene.prepareRasterCaching(true, {});
    const auto revision = scene.rasterCacheState(2).revision;
    sibling->setBounds({0, 0, 20, 20});
    require(
        scene.rasterCacheState(2).revision == revision && revision != sibling->rasterRevision(),
        "a mutation after preparation cannot replace the revision used to admit this frame's raster"
    );
    scene.prepareRasterCaching(false, {});
    require(
        !scene.rasterCacheState(0).eligible && !scene.rasterCacheState(1).eligible &&
            !scene.rasterCacheState(2).eligible,
        "disabling raster reuse excludes the entire scene"
    );

    scene.beginFrame();
    scene.appendLayer(root, noNode);
    scene.appendLayer(std::make_shared<ipr::BackdropLayer>(), 0);
    scene.appendLayer(sibling, 0);
    scene.updateComposition();
    scene.prepareRasterCaching(true, {});
    require(
        !scene.rasterCacheState(0).eligible && !scene.rasterCacheState(1).eligible &&
            scene.rasterCacheState(2).eligible,
        "backdrop dependency excludes its ancestors without excluding an independent sibling"
    );
}

static void frozenOutputDropsCaptureRouting() {
    auto root = std::make_shared<ipr::Layer>();
    auto source = std::make_shared<ipr::BackdropLayer>();
    source->setFilters({std::make_shared<ipr::BlurFilter>()});
    auto output = std::make_shared<ipr::LayerOutput>(source, ipr::LayerOutputUpdateMode::Manual);
    auto consumer = std::make_shared<ipr::Layer>();
    consumer->setContent(std::make_shared<ipr::LayerOutputContent>(output));
    root->addSublayer(source);
    root->addSublayer(consumer);
    SceneSnapshot scene;
    bool captured = false;
    scene.needsOutputUpdate = [&](const auto &) { return !captured; };
    auto prepare = [&] {
        scene.beginFrame();
        scene.appendLayer(root, noNode);
        scene.appendLayer(source, 0);
        scene.appendLayer(consumer, 0);
        scene.updateComposition();
    };
    prepare();
    require(scene.composition().nodes[2].deferredComposite, "first capture waits for source backdrop");
    captured = true;
    prepare();
    require(scene.compositionChanged(), "freezing removes the capture dependency from cached routing");
    require(
        !scene.composition().nodes[2].containsBackdrop && !scene.composition().nodes[2].deferredComposite,
        "frozen pixels retain no source capture routing"
    );
    captured = false;
    prepare();
    require(scene.composition().nodes[2].deferredComposite, "refresh restores the capture dependency");
}

static void explicitCompositingBoundaries() {
    std::vector<SceneNode> nodes{child(noNode, false), child(0, false), child(1), child(1)};
    nodes[1].blendsSubtree = true;
    auto composition = buildSceneComposition(nodes, {});
    require(
        composition.nodes[1].route == RenderRoute::Offscreen,
        "non-source-over subtrees flatten before parent composition"
    );
    nodes[2].capturesBackdrop = true;
    composition = buildSceneComposition(nodes, {});
    require(composition.nodes[1].deferredComposite, "ordinary groups retain enclosing backdrop scope");
    nodes[1].isolatesCompositing = true;
    composition = buildSceneComposition(nodes, {});
    require(
        !composition.nodes[1].deferredComposite && composition.nodes[2].deferredComposite,
        "isolated groups execute descendant captures against their local target"
    );
    auto parent = std::make_shared<ipr::Layer>();
    auto layer = std::make_shared<ipr::Layer>();
    parent->addSublayer(layer);
    const auto original = layer->rasterRevision();
    const auto parentOriginal = parent->rasterRevision();
    layer->setCompositingMode(ipr::CompositingMode::DestinationOut);
    require(
        layer->rasterRevision() == original && parent->rasterRevision() > parentOriginal,
        "outer blend changes preserve intrinsic pixels and invalidate the parent"
    );
    layer->setIsolatesCompositing(true);
    require(layer->rasterRevision() > original, "isolation changes invalidate intrinsic pixels");
}

// A layer draws as a group when a sublayer blends inside it and the layer allows group blending.
static void sublayerBlendGroupsItsSuperlayer() {
    auto root = std::make_shared<ipr::Layer>();
    auto group = std::make_shared<ipr::Layer>();
    auto content = std::make_shared<ipr::Layer>();
    auto blend = std::make_shared<ipr::Layer>();
    group->addSublayer(content);
    group->addSublayer(blend);
    root->addSublayer(group);
    SceneSnapshot scene;
    auto update = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root,
            [](const auto &) { return ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 16, 16}}; },
            [](const auto &, const auto &) {},
            1
        );
        scene.updateComposition();
    };
    const auto groupNode = [&] { return scene.nodeID(group); };
    const auto routed = [&] { return scene.composition().nodes[groupNode()].route; };
    update();
    require(!scene.nodes()[groupNode()].groupsBlending, "source-over sublayers group nothing");
    require(routed() == RenderRoute::Direct, "a container of source-over sublayers draws in place");
    for (const auto mode : {ipr::CompositingMode::DestinationOut, ipr::CompositingMode::DestinationIn, ipr::CompositingMode::Multiply}) {
        blend->setCompositingMode(mode);
        update();
        require(scene.nodes()[groupNode()].groupsBlending, "a blending sublayer groups its superlayer");
        require(routed() == RenderRoute::Offscreen, "the superlayer of a blending sublayer is drawn offscreen");
        require(
            offscreenReason(scene.nodes()[groupNode()], scene.composition().nodes[groupNode()]) ==
                ipr::RenderPassReason::isolation,
            "a blending group is attributed to isolation"
        );
        require(!scene.nodes()[scene.nodeID(root)].groupsBlending, "only the direct superlayer groups the blend");
    }
    group->setAllowsGroupBlending(false);
    update();
    require(
        !scene.nodes()[groupNode()].groupsBlending && routed() == RenderRoute::Direct,
        "without group blending the blend reaches the superlayer's target"
    );
    group->setAllowsGroupBlending(true);
    blend->setCompositingMode(ipr::CompositingMode::DestinationOut);
    blend->setOpacity(0);
    update();
    require(
        !scene.nodes()[groupNode()].groupsBlending,
        "a transparent destination-out sublayer leaves the destination unchanged and groups nothing"
    );
    blend->setCompositingMode(ipr::CompositingMode::DestinationIn);
    update();
    require(
        scene.nodes()[groupNode()].groupsBlending,
        "a transparent destination-in sublayer still clears the destination and groups its superlayer"
    );
    blend->setCompositesInParent(false);
    update();
    require(!scene.nodes()[groupNode()].groupsBlending, "a hidden sublayer groups nothing");
    blend->setCompositesInParent(true);
    group->setFilters({std::make_shared<ipr::BlurFilter>()});
    update();
    require(
        !scene.nodes()[groupNode()].groupsBlending && routed() == RenderRoute::Offscreen,
        "a filtered superlayer is already drawn into a surface of its own"
    );
}

static void portalProjectionDefersDestinationCapture() {
    std::vector<SceneNode> nodes{child(noNode, false), child(0, false), child(1, false)};
    nodes[1].transformClass = TransformClass::Projected;
    nodes[1].replaysSource = true;
    nodes[1].hasFilters = true;
    nodes[2].capturesBackdrop = true;
    auto composition = buildSceneComposition(nodes, {});
    require(
        composition.nodes[1].deferredProjection && composition.nodes[1].deferredComposite,
        "a filtered Portal must retain backdrop barriers until destination composition"
    );
    nodes[1].isolatesCompositing = true;
    composition = buildSceneComposition(nodes, {});
    require(
        !composition.nodes[1].deferredProjection && !composition.nodes[1].deferredComposite,
        "an isolated Portal captures its own local target before projection"
    );
    nodes[1].isolatesCompositing = false;
    nodes[1].replaysSource = false;
    composition = buildSceneComposition(nodes, {});
    require(
        composition.nodes[1].deferredProjection && composition.nodes[1].deferredComposite,
        "ordinary transformed containers retain destination capture until projection"
    );
    nodes[1].isolatesCompositing = true;
    composition = buildSceneComposition(nodes, {});
    require(
        !composition.nodes[1].deferredProjection && !composition.nodes[1].deferredComposite,
        "ordinary isolated containers retain local capture"
    );
    nodes[1].isolatesCompositing = false;
    nodes[1].capturesBackdrop = true;
    composition = buildSceneComposition(nodes, {});
    require(
        composition.nodes[1].deferredProjection,
        "a transformed backdrop defers its projection, capturing the destination mapped into its space"
    );
    nodes[1].capturesBackdrop = false;
    nodes[1].replaysSource = true;
    nodes[1].hasFilters = false;
    composition = buildSceneComposition(nodes, {});
    require(
        composition.nodes[1].deferredProjection && !composition.nodes[1].rastersOffscreen(),
        "a direct Portal also waits for destination capture"
    );
}

// A meshed group holding a backdrop: the meshed group is
// a surface in another space, where a deeper backdrop's capture stops, so the group is drawn when traversed
// and its backdrops read its own surface; a backdrop layer drawn as a meshed group is captured before its
// group, so that group waits for the destination and maps it into the layer's space.
static void meshedGroupsHoldingBackdrops() {
    std::vector<SceneNode> nodes{child(noNode, false), child(0, false), child(1, false)};
    nodes[1].meshed = true;
    nodes[2].capturesBackdrop = true;
    auto composition = buildSceneComposition(nodes, {});
    require(composition.nodes[1].containsBackdrop && composition.nodes[1].projected, "a meshed group is projected");
    require(!meshReadsDestination(nodes[1]), "a meshed container does not read the destination");
    require(
        !composition.nodes[1].deferredProjection && !composition.nodes[1].deferredComposite,
        "a meshed container holding a backdrop is drawn when traversed"
    );
    nodes[1].capturesBackdrop = true;
    nodes[2].capturesBackdrop = false;
    composition = buildSceneComposition(nodes, {});
    require(meshReadsDestination(nodes[1]), "a meshed backdrop reads the destination");
    require(
        composition.nodes[1].route == RenderRoute::Backdrop && composition.nodes[1].deferredProjection &&
            composition.nodes[1].deferredComposite,
        "a meshed backdrop's group waits for the destination"
    );
    nodes[1].isolatesCompositing = true;
    composition = buildSceneComposition(nodes, {});
    require(!composition.nodes[1].deferredProjection, "an isolated meshed backdrop captures its own target");
}

static void earlySubtreeCulling() {
    auto root = std::make_shared<ipr::Layer>();
    auto group = std::make_shared<ipr::Layer>();
    auto glass = std::make_shared<ipr::BackdropLayer>();
    auto sibling = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 64, 64});
    group->setFrame(root->bounds());
    group->setOpacity(0.5);
    glass->setFrame(root->bounds());
    glass->setOpacity(0);
    group->addSublayer(glass);
    group->addSublayer(sibling);
    root->addSublayer(group);
    SceneSnapshot scene;
    root->addRenderingObserver(&scene, [&](ipr::Layer &layer, ipr::LayerChange change) {
        scene.noteChange(layer, change);
    });
    const auto prepare = [](const auto &, NodeID) {
        return ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 32, 32}};
    };
    bool reused = false;
    auto update = [&](double threshold) {
        scene.releaseFrame();
        scene.beginIncrementalFrame();
        reused = scene.prepareLayersIncrementally(root, prepare, [](const auto &, const auto &) {}, 1);
        scene.updateComposition(threshold);
        require(
            scene.verifyAgainstFullWalk(root, prepare, 1, threshold).empty(),
            "incremental visibility and routing match a full rebuild"
        );
    };
    update(-1);
    require(
        scene.composition().nodes[scene.nodeID(group)].deferredComposite,
        "disabled culling retains the baseline backdrop route"
    );
    update(0);
    const auto glassNode = scene.nodeID(glass);
    require(
        !scene.composition().nodes[glassNode].live && scene.composition().nodes[glassNode].culledSubtreeRoot,
        "transparent backdrop is removed before routing"
    );
    require(
        !scene.composition().nodes[scene.nodeID(group)].deferredComposite &&
            !scene.composition().nodes[0].containsBackdrop,
        "dead glass does not contaminate ancestors"
    );
    require(
        scene.composition().nodes[scene.nodeID(group)].route == RenderRoute::Offscreen,
        "removing dead entries preserves the opacity group's sampling boundary"
    );
    require(
        std::find(
            scene.composition().executionOrder.begin(), scene.composition().executionOrder.end(), glassNode
        ) == scene.composition().executionOrder.end(),
        "dead nodes are not scheduled"
    );
    glass->setOpacity(0.3);
    update(0);
    require(
        reused && scene.compositionChanged() && scene.composition().nodes[0].containsBackdrop,
        "crossing zero restores backdrop routing"
    );
    glass->setOpacity(0.4);
    update(0);
    require(!scene.compositionChanged(), "positive opacity animation reuses composition");
    glass->setOpacity(0);
    update(0);
    require(
        scene.compositionChanged() && !scene.composition().nodes[0].containsBackdrop,
        "returning to zero removes backdrop routing"
    );
    update(-1);
    require(
        scene.compositionChanged() && scene.composition().nodes[0].containsBackdrop,
        "changing threshold invalidates effective composition"
    );

    auto consumer = std::make_shared<ipr::Layer>();
    auto output = std::make_shared<ipr::LayerOutput>(glass);
    consumer->setContent(std::make_shared<ipr::LayerOutputContent>(output));
    root->addSublayer(consumer);
    group->setOpacity(0);
    update(0);
    require(
        scene.composition().nodes[scene.nodeID(glass)].live &&
            scene.composition().nodes[scene.nodeID(group)].live,
        "an outside output reader preserves production and the ancestor context"
    );
    const auto participationBuilds = scene.dependencyBuilds();
    glass->setCompositesInParent(false);
    update(0);
    require(
        scene.composition().nodes[scene.nodeID(glass)].live && !scene.compositesInParent(scene.nodeID(glass)),
        "a referenced source remains produced when its parent composition flag changes"
    );
    require(
        scene.dependencyBuilds() == participationBuilds && !scene.compositionChanged(),
        "referenced source participation changes reuse dependencies and effective routing"
    );
    glass->setCompositesInParent(true);
    update(0);
    require(
        scene.composition().nodes[scene.nodeID(glass)].live &&
            scene.compositesInParent(scene.nodeID(glass)) &&
            scene.dependencyBuilds() == participationBuilds && !scene.compositionChanged(),
        "restoring referenced source participation reuses dependencies and effective routing"
    );
    const auto builds = scene.dependencyBuilds();
    update(0);
    require(
        scene.dependencyBuilds() == builds && !scene.compositionChanged(),
        "unchanged references reuse conservative dependencies and effective routing"
    );
    consumer->removeFromSuperlayer();
    update(0);
    require(
        !scene.composition().nodes[scene.nodeID(group)].live,
        "removing the last outside reader permits ancestor culling"
    );
    root->removeRenderingObserver(&scene);
}

static void earlyCullPortalAndFieldGuards() {
    auto root = std::make_shared<ipr::Layer>();
    auto source = std::make_shared<ipr::Layer>();
    auto glass = std::make_shared<ipr::BackdropLayer>();
    auto portal = std::make_shared<ipr::PortalLayer>();
    source->addSublayer(glass);
    portal->setSourceLayer(source);
    portal->setHidesSourceLayer(true);
    root->addSublayer(source);
    root->addSublayer(portal);
    SceneSnapshot scene;
    auto update = [&] {
        scene.beginFrame();
        scene.prepareLayers(
            root,
            [](const auto &) { return ProjectionBounds{ProjectionBoundsKind::Finite, {0, 0, 16, 16}}; },
            [](const auto &, const auto &) {},
            1
        );
        scene.updateComposition(0);
    };
    update();
    require(
        !scene.composition().nodes[scene.nodeID(source)].live,
        "portal-hidden original may be culled independently"
    );
    for (const auto instance : scene.instances(*source)) {
        if (scene.replayRoot(instance)) {
            require(scene.composition().nodes[instance].live, "the portal replay remains live");
        }
    }
    portal->setHidesSourceLayer(false);
    update();
    require(
        scene.compositionChanged() && scene.composition().nodes[scene.nodeID(source)].live,
        "source hiding changes invalidate effective composition"
    );
    portal->setHidesSourceLayer(true);
    auto invalidFilter = std::make_shared<ipr::DisplacementMapFilter>();
    invalidFilter->setMap(portal);
    portal->setFilters({invalidFilter});
    update();
    require(
        scene.failed(scene.nodeID(portal)) && scene.compositesInParent(scene.nodeID(source)) &&
            scene.composition().nodes[scene.nodeID(source)].live,
        "a failed portal must not hide or cull the original source"
    );
    portal->setFilters({});
    update();
    require(
        !scene.failed(scene.nodeID(portal)) && !scene.composition().nodes[scene.nodeID(source)].live,
        "portal recovery reapplies source hiding and effective routing"
    );
    auto field = std::make_shared<ipr::SDFLayer>();
    field->setOpacity(0);
    root->addSublayer(field);
    update();
    require(
        scene.composition().nodes[scene.nodeID(field)].live,
        "zero-opacity field production remains conservative"
    );

    // An opacity-0 ancestor replaying a portal source (with nested portals and SDF fields inside)
    // has no external portal consumer resolving inside it and must be culled, while a visible sibling
    // replay stays live and a zero-opacity canonical source with an outside portal is retained.
    auto reparentedSource = std::make_shared<ipr::Layer>();
    auto nestedField = std::make_shared<ipr::SDFLayer>();
    nestedField->setEffect(ipr::SDFOutputEffect{});
    auto nestedContainer = std::make_shared<ipr::Layer>();
    nestedField->addSublayer(nestedContainer);
    auto nestedCopyField = std::make_shared<ipr::SDFLayer>();
    auto nestedPortal = std::make_shared<ipr::PortalLayer>();
    nestedPortal->setSourceLayer(nestedContainer);
    nestedCopyField->addSublayer(nestedPortal);
    reparentedSource->addSublayer(nestedField);
    reparentedSource->addSublayer(nestedCopyField);
    root->addSublayer(reparentedSource);

    auto fadedReparenting = std::make_shared<ipr::Layer>();
    fadedReparenting->setOpacity(0);
    auto fadedPortal = std::make_shared<ipr::PortalLayer>();
    fadedPortal->setSourceLayer(reparentedSource);
    fadedPortal->setHidesSourceLayer(true);
    fadedReparenting->addSublayer(fadedPortal);
    root->addSublayer(fadedReparenting);

    auto activeReparenting = std::make_shared<ipr::Layer>();
    auto activePortal = std::make_shared<ipr::PortalLayer>();
    activePortal->setSourceLayer(reparentedSource);
    activePortal->setHidesSourceLayer(true);
    activeReparenting->addSublayer(activePortal);
    root->addSublayer(activeReparenting);

    auto hiddenCanonicalHost = std::make_shared<ipr::Layer>();
    hiddenCanonicalHost->setOpacity(0);
    auto canonicalSource = std::make_shared<ipr::Layer>();
    hiddenCanonicalHost->addSublayer(canonicalSource);
    root->addSublayer(hiddenCanonicalHost);
    auto outsidePortal = std::make_shared<ipr::PortalLayer>();
    outsidePortal->setSourceLayer(canonicalSource);
    outsidePortal->setHidesSourceLayer(false);
    root->addSublayer(outsidePortal);

    update();
    require(
        !scene.composition().nodes[scene.nodeID(fadedReparenting)].live,
        "a zero-opacity ancestor containing only a portal replay is culled"
    );
    require(
        !scene.composition().nodes[scene.nodeID(fadedPortal)].live,
        "the portal inside a zero-opacity replay host is culled with it"
    );
    require(
        scene.composition().nodes[scene.nodeID(activeReparenting)].live &&
            scene.composition().nodes[scene.nodeID(activePortal)].live,
        "a visible sibling replay of the same source remains live"
    );
    require(
        scene.composition().nodes[scene.nodeID(hiddenCanonicalHost)].live,
        "a zero-opacity ancestor holding a canonical source referenced by an outside portal is retained"
    );
}

static void unitScaleRestorationAndHiddenPortalSource() {
    ContextMapping mapping = ContextMapping::translation({10, 20});
    mapping = mapping.transformed({0, 0}, 0.35, 0.35);
    require(!mapping.isTranslation(), "non-unit scale leaves translation state");
    mapping = mapping.transformed({0, 0}, 1.0 / 0.35, 1.0 / 0.35);
    require(mapping.isTranslation(), "inverse scale cancellation snaps back to pure translation");

    auto root = std::make_shared<ipr::Layer>();
    root->setBounds({0, 0, 400, 400});
    auto sourceHost = std::make_shared<ipr::Layer>();
    sourceHost->setFrame({40, 40, 200, 240});
    auto glass = std::make_shared<ipr::BackdropLayer>();
    glass->setFrame(sourceHost->bounds());
    auto shape = std::make_shared<ipr::SDFLayer>();
    shape->setFrame(sourceHost->bounds());
    shape->setEffect(ipr::SDFOutputEffect{});
    auto glassFilter = std::make_shared<ipr::GlassBackgroundFilter>();
    glassFilter->setShape(shape);
    glass->setFilters({glassFilter});
    sourceHost->addSublayer(glass);
    sourceHost->addSublayer(shape);
    auto separator = std::make_shared<ipr::Layer>();
    separator->setFrame({10, 80, 180, 1});
    separator->setAllowsEdgeAntialiasing(true);
    sourceHost->addSublayer(separator);
    auto icon = std::make_shared<ipr::Layer>();
    icon->setFrame({10, 10, 24, 24});
    icon->setMinificationFilter(ipr::ContentFilter::Trilinear);
    sourceHost->addSublayer(icon);
    auto highlight = std::make_shared<ipr::Layer>();
    highlight->setFrame({10, 40, 180, 30});
    highlight->setOpacity(0);
    sourceHost->addSublayer(highlight);
    root->addSublayer(sourceHost);

    auto scaledMenu = std::make_shared<ipr::Layer>();
    scaledMenu->setFrame({40, 40, 200, 240});
    scaledMenu->setTransform(ipr::Transform3D::scale(0.35, 0.35));
    root->addSublayer(scaledMenu);

    // A source-hidden child directly under the scaled menu mimics morphing contentHost_.
    auto hiddenOriginal = std::make_shared<ipr::Layer>();
    hiddenOriginal->setFrame({0, 0, 200, 240});
    hiddenOriginal->setAllowsEdgeAntialiasing(true);
    hiddenOriginal->setMinificationFilter(ipr::ContentFilter::Trilinear);
    scaledMenu->addSublayer(hiddenOriginal);
    auto hidingPortal = std::make_shared<ipr::PortalLayer>();
    hidingPortal->setSourceLayer(hiddenOriginal);
    hidingPortal->setHidesSourceLayer(true);
    hidingPortal->setCompositesInParent(false);
    root->addSublayer(hidingPortal);

    // The portal inside scaledMenu matches sourceHost's unscaled transform, cancelling 0.35 back to 1.0.
    auto portal = std::make_shared<ipr::PortalLayer>();
    portal->setFrame(scaledMenu->bounds());
    portal->setSourceLayer(sourceHost);
    portal->setMatchesPosition(true);
    portal->setMatchesTransform(true);
    portal->setHidesSourceLayer(true);
    scaledMenu->addSublayer(portal);

    const auto prepare = [](const auto &layer, NodeID) {
        return ProjectionBounds{ProjectionBoundsKind::Finite, layer->bounds()};
    };
    SceneSnapshot scene;
    root->addRenderingObserver(&scene, [&](ipr::Layer &layer, ipr::LayerChange change) {
        scene.noteChange(layer, change);
    });
    auto update = [&] {
        scene.releaseFrame();
        scene.beginIncrementalFrame();
        scene.prepareLayersIncrementally(root, prepare, [](const auto &, const auto &) {}, 2);
        scene.updateComposition(0);
        require(
            scene.verifyAgainstFullWalk(root, prepare, 2, 0).empty(),
            "unit-scale restoration matches full walk"
        );
    };
    update();
    const NodeID menuNode = scene.nodeID(scaledMenu);
    require(
        scene.composition().nodes[menuNode].mapped && !scene.composition().nodes[menuNode].projected &&
            !scene.composition().nodes[menuNode].deferredProjection,
        "a scaled menu containing only a unit-scale-restoring portal replay and a portal-hidden original stays mapped"
    );
    NodeID replayNode = noNode;
    for (const NodeID instance : scene.instances(*sourceHost)) {
        if (scene.replayRoot(instance)) {
            replayNode = instance;
            break;
        }
    }
    require(replayNode != noNode, "portal replay root exists");
    require(
        scene.nodes()[replayNode].restoresUnitScale && scene.composition().nodes[replayNode].mapped &&
            !scene.composition().nodes[replayNode].projected,
        "the portal replay root restores unit scale under the mapping"
    );

    // Adding a rotated sibling forces scaledMenu to project, so the replay must fall back safely too.
    auto rotated = std::make_shared<ipr::Layer>();
    rotated->setFrame({0, 0, 20, 20});
    ipr::Transform3D rotation;
    rotation.m11 = 0.0;
    rotation.m12 = 1.0;
    rotation.m21 = -1.0;
    rotation.m22 = 0.0;
    rotated->setTransform(rotation);
    scaledMenu->addSublayer(rotated);
    update();
    const NodeID menuAfter = scene.nodeID(scaledMenu);
    NodeID replayAfter = noNode;
    for (const NodeID instance : scene.instances(*sourceHost)) {
        if (scene.replayRoot(instance)) {
            replayAfter = instance;
            break;
        }
    }
    require(
        scene.composition().nodes[menuAfter].projected && !scene.composition().nodes[menuAfter].mapped,
        "a rotated sibling projects the scaled container"
    );
    require(
        replayAfter != noNode && scene.composition().nodes[replayAfter].projected &&
            !scene.composition().nodes[replayAfter].mapped,
        "a replay under a projected ancestor cannot assume its inverse scale restores unit scale"
    );
    root->removeRenderingObserver(&scene);
}

int main() {
    try {
        earlySubtreeCulling();
        earlyCullPortalAndFieldGuards();
        unitScaleRestorationAndHiddenPortalSource();
        portalProjectionDefersDestinationCapture();
        meshedGroupsHoldingBackdrops();
        explicitCompositingBoundaries();
        sublayerBlendGroupsItsSuperlayer();
        frozenOutputDropsCaptureRouting();
        portalSourceHidingIsInstanceLocal();
        transformClassification();
        rectilinearRouting();
        sceneSnapshotComposition();
        rasterCacheEligibility();
        rasterAlignment();
        dependencyOrdering();
        directResponseRequiresUnobservedOutput();
        vibrantCoverageRouting();
        colorMatrixRouting();
        compositeAccessOrdering();
        explicitShadowCountsAsAContentContribution();
        roundedClipGrouping();
        cornerMaskAdmission();
        preparedSceneGeometry();
        glassOutputGeometry();
        opacityAndBackdrop();
        sourceRouting();
        nestedBindingsAreDeterministic();
        treeValidationAndDeepTraversal();
        std::cout << "Scene composition tests passed\n";
        return EXIT_SUCCESS;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
