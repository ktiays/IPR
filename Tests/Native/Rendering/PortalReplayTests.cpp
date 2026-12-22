//
//  Created by ktiays on 2026/11/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/PortalReplay.h"
#include "Rendering/SceneSnapshot.h"
#include "Scene/PortalLayer.h"
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace ipr;
using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;


namespace {

std::shared_ptr<Layer> makeLayer(Rect bounds, Point position) {
    auto layer = std::make_shared<Layer>();
    layer->setBounds(bounds);
    layer->setPosition(position);
    return layer;
}

Transform3D scaling(double x, double y) {
    return Transform3D::scale(x, y);
}

Transform3D rotation(double angle) {
    return Transform3D::rotation(angle, 0, 0, 1);
}

void prepare(SceneSnapshot &scene, const std::shared_ptr<Layer> &root) {
    scene.beginFrame();
    scene.prepareLayers(
        root,
        [](const auto &layer) { return ProjectionBounds{ProjectionBoundsKind::Finite, layer->bounds()}; },
        [](const auto &, const auto &) {}
    );
    scene.updateComposition();
}

/// The node's space mapped to the root's, through every placement the scene holds.
ProjectionMatrix toRoot(const SceneSnapshot &scene, NodeID node) {
    ProjectionMatrix matrix = translation(0, 0);
    for (NodeID current = node; current != noNode && current != 0; current = scene.parentNode(current)) {
        matrix = multiply(scene.sublayerProjection(current), matrix);
    }
    return matrix;
}

Point mapPoint(const ProjectionMatrix &m, Point p) {
    const double w = m[2] * p.x + m[5] * p.y + m[8];
    return {(m[0] * p.x + m[3] * p.y + m[6]) / w, (m[1] * p.x + m[4] * p.y + m[7]) / w};
}

bool near(Point a, Point b, double tolerance = 1e-9) {
    return std::fabs(a.x - b.x) <= tolerance && std::fabs(a.y - b.y) <= tolerance;
}

/// Whether the two instances of `layer` cover the same points of the root: the replay sits on its
/// source.
bool coincide(const SceneSnapshot &scene, NodeID first, NodeID second, double tolerance = 1e-9) {
    const auto &bounds = scene.layers()[first]->bounds();
    const auto a = toRoot(scene, first);
    const auto b = toRoot(scene, second);
    for (const Point corner :
         {bounds.origin,
          Point{bounds.origin.x + bounds.size.width, bounds.origin.y},
          Point{bounds.origin.x + bounds.size.width, bounds.origin.y + bounds.size.height},
          Point{bounds.origin.x, bounds.origin.y + bounds.size.height}}) {
        if (!near(mapPoint(a, corner), mapPoint(b, corner), tolerance)) {
            return false;
        }
    }
    return true;
}

void unmatchedReplayIsCentredOnThePortalsAnchorPoint() {
    auto root = makeLayer({0, 0, 400, 400}, {200, 200});
    auto source = makeLayer({10, 20, 40, 30}, {300, 300});
    source->setTransform(rotation(0.5));
    source->setOpacity(0);
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({5, 5, 100, 60});
    portal->setAnchorPoint({0.25, 0.75});
    portal->setPosition({50, 50});
    portal->setSourceLayer(source);
    root->addSublayer(source);
    root->addSublayer(portal);
    SceneSnapshot scene;
    prepare(scene, root);
    const NodeID replay = scene.instances(*source)[1];
    const auto &placement = scene.replayPlacement(replay);
    require(placement.has_value(), "the replay root has a placement");
    require(
        placement->position == Point{25, 45} && placement->anchorPoint == Point{0.5, 0.5},
        "without matchesPosition the copy is centred on the portal's bounds size times its anchor point"
    );
    require(placement->transform == Transform3D{}, "without matchesTransform the copy is untransformed");
    require(
        placement->opacity == 1 && scene.opacity(replay) == 1,
        "without matchesOpacity a source at opacity 0 replays opaque"
    );
    require(scene.opacity(scene.instances(*source)[0]) == 0, "the source's own instance keeps its opacity");
    // The source's bounds centre (30, 35) lands on (25, 45) of the portal's space.
    require(
        near(mapPoint(scene.sublayerProjection(replay), {30, 35}), {25, 45}),
        "the bounds centre sits on that point"
    );
}

void matchedReplaySitsOnItsSource() {
    auto root = makeLayer({0, 0, 400, 400}, {200, 200});
    auto window = makeLayer({0, 0, 400, 400}, {200, 200});
    auto group = makeLayer({0, 0, 200, 200}, {150, 120});
    group->setTransform(scaling(1.5, 0.75));
    auto source = makeLayer({0, 0, 80, 40}, {60, 50});
    source->setAnchorPoint({0.2, 0.3});
    source->setTransform(rotation(0.3));
    group->addSublayer(source);
    window->addSublayer(group);
    auto host = makeLayer({-10, -10, 120, 120}, {260, 300});
    host->setTransform(rotation(-0.2));
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({0, 0, 50, 50});
    portal->setPosition({40, 30});
    portal->setSourceLayer(source);
    portal->setHidesSourceLayer(true);
    portal->setMatchesPosition(true);
    portal->setMatchesTransform(true);
    host->addSublayer(portal);
    root->addSublayer(window);
    root->addSublayer(host);
    SceneSnapshot scene;
    prepare(scene, root);
    const NodeID ordinary = scene.instances(*source)[0];
    const NodeID replay = scene.instances(*source)[1];
    require(
        scene.replayRoot(replay) && !scene.compositesInParent(ordinary),
        "the replay hides the ordinary placement"
    );
    require(
        coincide(scene, ordinary, replay, 1e-9), "with both match flags the replay covers its source's points"
    );
    require(
        scene.replayPlacement(replay)->anchorPoint == Point{0.2, 0.3},
        "matchesPosition keeps the source's anchor point"
    );

    // The portal's own transform still applies to the replay's shape; its anchor stays on the source's.
    portal->setTransform(scaling(2, 2));
    prepare(scene, root);
    const auto sourceAnchor = mapPoint(toRoot(scene, ordinary), source->anchor());
    require(
        near(mapPoint(toRoot(scene, replay), source->anchor()), sourceAnchor, 1e-9),
        "a transformed portal keeps the replay's anchor on the source's"
    );
    require(!coincide(scene, ordinary, replay, 1e-3), "and scales the replay about it");

    // matchesPosition alone: the anchor matches, the copy is untransformed in the portal's space.
    portal->setTransform(Transform3D{});
    portal->setMatchesTransform(false);
    prepare(scene, root);
    require(
        scene.replayPlacement(replay)->transform == Transform3D{},
        "without matchesTransform the copy is untransformed"
    );
    require(
        near(mapPoint(toRoot(scene, replay), source->anchor()), sourceAnchor, 1e-9),
        "matchesPosition alone places the anchor"
    );
}

void matchedOpacityIsRelativeToThePortalsAncestors() {
    auto root = makeLayer({0, 0, 400, 400}, {200, 200});
    auto group = makeLayer({0, 0, 200, 200}, {100, 100});
    group->setOpacity(0.8);
    auto source = makeLayer({0, 0, 40, 40}, {20, 20});
    source->setOpacity(0.5);
    group->addSublayer(source);
    auto host = makeLayer({0, 0, 200, 200}, {300, 300});
    host->setOpacity(0.5);
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({0, 0, 40, 40});
    portal->setPosition({20, 20});
    portal->setOpacity(0.25);
    portal->setSourceLayer(source);
    portal->setMatchesOpacity(true);
    host->addSublayer(portal);
    root->addSublayer(group);
    root->addSublayer(host);
    SceneSnapshot scene;
    prepare(scene, root);
    const NodeID replay = scene.instances(*source)[1];
    // Source 128/255 × 204/255 over the portal's ancestors 128/255, as single-precision bytes from
    // the source up (0.8 rounds to byte 204).
    float sourceProduct = 128.0f * ((1.0f / 255.0f) * 1.0f);
    sourceProduct = 204.0f * ((1.0f / 255.0f) * sourceProduct);
    sourceProduct = 255.0f * ((1.0f / 255.0f) * sourceProduct);
    const float parents = ((((1.0f * (1.0f / 255.0f)) * 128.0f) * (1.0f / 255.0f)) * 255.0f);
    const auto byte =
        static_cast<uint8_t>(static_cast<int32_t>(std::fma(sourceProduct / parents, 255.0f, 0.5f)));
    require(
        std::fabs(scene.opacity(replay) - byte / 255.0) < 1e-12,
        "matchesOpacity divides the source's product by the parents'"
    );
    require(byte == 204, "which is the source's opacity times its group's over the host's, clamped");
    host->setOpacity(0.1);
    prepare(scene, root);
    require(scene.opacity(replay) == 1, "the ratio clamps to 1");
    host->setOpacity(0);
    prepare(scene, root);
    require(scene.opacity(replay) == 0, "an infinite ratio gives 0");
}

void nestedMatchedReplaysUseTheInnermostSourcePlacement() {
    auto root = makeLayer({0, 0, 400, 400}, {200, 200});
    // The morph container, below everything; it holds a portal of content elsewhere in the tree.
    auto container = makeLayer({0, 0, 400, 400}, {200, 200});
    auto blob = makeLayer({0, 0, 100, 60}, {120, 80});
    container->addSublayer(blob);
    auto list = makeLayer({0, 0, 80, 40}, {250, 250});
    auto inner = std::make_shared<PortalLayer>();
    inner->setBounds({0, 0, 80, 40});
    inner->setPosition({50, 30});
    inner->setSourceLayer(list);
    inner->setHidesSourceLayer(true);
    blob->addSublayer(inner);
    // Two reparenting portals of the container at different depths.
    auto barHost = makeLayer({0, 0, 100, 40}, {60, 30});
    auto menuHost = makeLayer({0, 0, 200, 200}, {300, 200});
    menuHost->setTransform(scaling(0.9, 0.9));
    std::shared_ptr<PortalLayer> reparenting[2];
    for (size_t index = 0; index < 2; ++index) {
        auto portal = std::make_shared<PortalLayer>();
        portal->setBounds({0, 0, 400, 400});
        portal->setPosition({200, 200});
        portal->setSourceLayer(container);
        portal->setHidesSourceLayer(true);
        portal->setMatchesPosition(true);
        portal->setMatchesTransform(true);
        (index == 0 ? barHost : menuHost)->addSublayer(portal);
        reparenting[index] = portal;
    }
    root->addSublayer(container);
    root->addSublayer(list);
    root->addSublayer(barHost);
    root->addSublayer(menuHost);
    SceneSnapshot scene;
    prepare(scene, root);
    const auto containers = scene.instances(*container);
    require(containers.size() == 3, "the container is placed once and replayed by both portals");
    require(!scene.compositesInParent(containers[0]), "its ordinary placement is hidden");
    for (size_t index = 1; index < 3; ++index) {
        require(
            coincide(scene, containers[0], containers[index], 1e-9), "each replay of the container sits on it"
        );
    }
    const auto blobs = scene.instances(*blob);
    for (size_t index = 1; index < blobs.size(); ++index) {
        require(coincide(scene, blobs[0], blobs[index], 1e-9), "and so does the blob inside each replay");
    }
    // The container's own placement comes before the list in the walk, so its inner portal does not find the
    // list there; both outer replays come after the list and replay it.
    const auto lists = scene.instances(*list);
    require(lists.size() == 3, "the list is placed once and replayed inside each outer replay");
    std::vector<NodeID> replays;
    for (const NodeID node : lists) {
        if (scene.replayRoot(node)) {
            replays.push_back(node);
        } else {
            require(!scene.compositesInParent(node), "the inner portal hides the list's ordinary placement");
        }
    }
    require(replays.size() == 2, "the inner portal replays the list in each container replay");
    for (const NodeID node : replays) {
        require(scene.compositesInParent(node), "every inner replay draws");
        require(
            coincide(scene, replays[0], node, 1e-9),
            "and the inner replays coincide inside both outer replays"
        );
    }
}

void translatedMatchedReplayIsUntransformed() {
    auto root = makeLayer({0, 0, 2000, 2000}, {1000, 1000});
    auto group = makeLayer({0.1, 0.3, 900, 900}, {903.7, 517.9});
    auto source = makeLayer({0, 0, 37.3, 41.9}, {611.13, 977.71});
    group->addSublayer(source);
    auto host = makeLayer({0, 0, 500, 500}, {1250.77, 1333.33});
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({0, 0, 37.3, 41.9});
    portal->setPosition({18.65, 20.95});
    portal->setSourceLayer(source);
    portal->setMatchesPosition(true);
    portal->setMatchesTransform(true);
    host->addSublayer(portal);
    root->addSublayer(group);
    root->addSublayer(host);
    SceneSnapshot scene;
    prepare(scene, root);
    const NodeID replay = scene.instances(*source)[1];
    require(
        scene.replayPlacement(replay)->transform == Transform3D{} &&
            scene.nodes()[replay].transformClass == TransformClass::Identity,
        "a source only translated against the portal replays untransformed, without rounding residue"
    );
    require(coincide(scene, scene.instances(*source)[0], replay, 1e-9), "and still sits on its source");
}

void portalAtTheRootKeepsTheSourcesGeometry() {
    auto source = makeLayer({0, 0, 40, 40}, {70, 80});
    source->setTransform(scaling(2, 3));
    source->setOpacity(0.5);
    auto portal = std::make_shared<PortalLayer>();
    portal->setBounds({0, 0, 400, 400});
    portal->setPosition({200, 200});
    portal->setSourceLayer(source);
    SceneSnapshot scene;
    prepare(scene, portal);
    const auto &placement = scene.replayPlacement(1);
    require(
        placement && placement->position == Point{70, 80} && placement->transform == scaling(2, 3) &&
            placement->opacity == 1,
        "a portal without a parent node leaves the copy's position and transform the source's, opaque"
    );
}

// Traversal finds a portal's source only once it has been visited, from the innermost replay
// scope outwards: a portal drawn before its source replays nothing of it and hides nothing.
void portalReplaysOnlyAnEnteredSource() {
    auto root = makeLayer({0, 0, 400, 400}, {200, 200});
    auto source = makeLayer({0, 0, 50, 50}, {100, 100});
    auto makePortal = [&](bool hides) {
        auto portal = std::make_shared<PortalLayer>();
        portal->setBounds({0, 0, 50, 50});
        portal->setPosition({300, 300});
        portal->setSourceLayer(source);
        portal->setHidesSourceLayer(hides);
        return portal;
    };
    auto before = makePortal(true);
    auto after = makePortal(false);
    root->addSublayer(before);
    root->addSublayer(source);
    root->addSublayer(after);
    SceneSnapshot scene;
    prepare(scene, root);
    const auto sources = scene.instances(*source);
    require(sources.size() == 2, "only the portal after the source replays it");
    require(!scene.replayRoot(sources[0]) && scene.replayRoot(sources[1]), "the replay follows the source");
    require(
        scene.compositesInParent(sources[0]), "a portal that did not find its source does not hide it"
    );

    // A layer entered in place stays found after another portal's replay of its container, whose own
    // dependence group is released when that replay ends.
    auto outerRoot = makeLayer({0, 0, 400, 400}, {200, 200});
    auto container = makeLayer({0, 0, 100, 100}, {50, 50});
    auto inside = makeLayer({0, 0, 20, 20}, {10, 10});
    container->addSublayer(inside);
    auto holder = makeLayer({0, 0, 400, 400}, {200, 200});
    holder->addSublayer(container);
    auto reparenting = std::make_shared<PortalLayer>();
    reparenting->setBounds({0, 0, 100, 100});
    reparenting->setPosition({50, 50});
    reparenting->setSourceLayer(container);
    auto late = std::make_shared<PortalLayer>();
    late->setBounds({0, 0, 20, 20});
    late->setPosition({10, 10});
    late->setSourceLayer(inside);
    outerRoot->addSublayer(holder);
    outerRoot->addSublayer(reparenting);
    outerRoot->addSublayer(late);
    SceneSnapshot nested;
    prepare(nested, outerRoot);
    require(
        nested.instances(*inside).size() == 3,
        "a source entered in place is found again after a replay of its container"
    );
}

} // namespace

int main() {
    try {
        unmatchedReplayIsCentredOnThePortalsAnchorPoint();
        matchedReplaySitsOnItsSource();
        matchedOpacityIsRelativeToThePortalsAncestors();
        nestedMatchedReplaysUseTheInnermostSourcePlacement();
        translatedMatchedReplayIsUntransformed();
        portalAtTheRootKeepsTheSourcesGeometry();
        portalReplaysOnlyAnEnteredSource();
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
    std::cout << "Portal replay tests passed\n";
    return EXIT_SUCCESS;
}
