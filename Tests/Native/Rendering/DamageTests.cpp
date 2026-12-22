//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/BackdropUpdate.h"
#include "Rendering/DamageRegion.h"
#include "Rendering/LayerGeometry.h"
#include "Rendering/SceneSnapshot.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/BackdropLayer.h"
#include "Scene/BlurFilter.h"
#include "Scene/VibrantColorMatrixFilter.h"
#include "Scene/DisplacementMapFilter.h"
#include "Scene/MeshTransform.h"
#include "Scene/PortalLayer.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <memory>

using namespace ipr;
using namespace ipr::rendering;
using iprtest::require;

namespace {

bool regionContains(const DamageRegion &region, PixelBounds rect) {
    for (const auto &held : region.rects()) {
        if (containsPixelBounds(held, rect)) {
            return true;
        }
    }
    return false;
}

PixelBounds grown(PixelBounds rect, int32_t by) {
    return {rect.x - by, rect.y - by, rect.width + 2 * by, rect.height + 2 * by};
}

/// A scene whose changes reach the snapshot through the root's rendering observers, prepared as
/// the renderer prepares a frame: the layers listed in `drawing` draw their bounds.
struct DamageScene {
    std::shared_ptr<Layer> root = std::make_shared<Layer>();
    SceneSnapshot scene;
    std::vector<std::shared_ptr<Layer>> drawing;
    double scale = 1;

    DamageScene() {
        root->setBounds({0, 0, 100, 100});
        root->addRenderingObserver(&scene, [this](Layer &layer, LayerChange change) {
            scene.noteChange(layer, change);
        });
    }

    ~DamageScene() {
        root->removeRenderingObserver(&scene);
    }

    std::shared_ptr<Layer> addDrawing(const std::shared_ptr<Layer> &parent, Rect frame) {
        auto layer = std::make_shared<Layer>();
        layer->setFrame(frame);
        parent->addSublayer(layer);
        drawing.push_back(layer);
        return layer;
    }

    const DamageRegion &update() {
        scene.releaseFrame();
        scene.beginIncrementalFrame();
        const auto prepare = [this](const std::shared_ptr<Layer> &layer, NodeID) {
            for (const auto &drawn : drawing) {
                if (drawn == layer) {
                    return ProjectionBounds{ProjectionBoundsKind::Finite, layer->bounds()};
                }
            }
            return ProjectionBounds{};
        };
        scene.prepareLayersIncrementally(root, prepare, [](const auto &, const auto &) {}, scale);
        return scene.damage();
    }
};

void regionHoldsRectangles() {
    DamageRegion region;
    region.add(PixelBounds{});
    require(region.isEmpty(), "an empty rectangle adds nothing");
    region.add({0, 0, 10, 10});
    region.add({2, 2, 4, 4});
    require(region.rects().size() == 1, "a contained rectangle is dropped");
    region.add({-5, -5, 30, 30});
    require(region.rects().size() == 1 && region.rects().front() == PixelBounds{-5, -5, 30, 30},
        "a rectangle replaces the ones it contains");
    region.add({40, 40, 10, 10});
    require(region.rects().size() == 2 && region.boundingBox() == PixelBounds{-5, -5, 55, 55}, "disjoint rectangles stay apart");
    region.intersect({0, 0, 45, 45});
    require(region.rects().size() == 2 && region.boundingBox() == PixelBounds{0, 0, 45, 45}, "intersection clips every rectangle");
    region.intersect({100, 100, 5, 5});
    require(region.isEmpty(), "rectangles outside the bounds are removed");
}

void regionCollapsesAtSixtyFiveRectangles() {
    DamageRegion region;
    for (int32_t index = 0; index < int32_t(DamageRegion::kMaxRects); ++index) {
        region.add({index * 10, 0, 5, 5});
    }
    require(region.rects().size() == DamageRegion::kMaxRects && !region.collapsed(), "64 rectangles are held apart");
    region.add({0, 100, 5, 5});
    require(region.collapsed() && region.rects().size() == 1, "the 65th collapses the region");
    require(region.rects().front() == PixelBounds{0, 0, 635, 105}, "to the bounding rectangle");
    region.add({1000, 1000, 1, 1});
    require(region.rects().size() == 1 && region.rects().front() == PixelBounds{0, 0, 1001, 1001},
        "a collapsed region only grows its rectangle");
    region.clear();
    require(region.isEmpty() && !region.collapsed(), "clearing restores a rectangle list");
}

void firstAndUnchangedFrames() {
    DamageScene scene;
    scene.addDrawing(scene.root, {10, 10, 20, 20});
    const auto &first = scene.update();
    require(scene.scene.fullDamage() && first.rects().size() == 1 && first.rects().front() == PixelBounds{0, 0, 100, 100},
        "a rebuilt node table damages the whole frame");
    const auto &unchanged = scene.update();
    require(!scene.scene.fullDamage() && unchanged.isEmpty(), "a frame without changes damages nothing");
}

void movedLayerDamagesOldAndNewBounds() {
    DamageScene scene;
    const auto child = scene.addDrawing(scene.root, {10, 10, 20, 20});
    scene.update();
    child->setFrame({40, 10, 20, 20});
    const auto &damage = scene.update();
    require(!scene.scene.fullDamage(), "a moved layer does not rebuild the table");
    require(damage.rects().size() == 2, "the old and new bounds are separate rectangles");
    require(regionContains(damage, {9, 9, 22, 22}) && regionContains(damage, {39, 9, 22, 22}),
        "each grown by a pixel for antialiased edges");
    require(damage.rectArea() == 2 * 22 * 22, "and nothing more");
    require(scene.scene.frameBounds(1) == PixelBounds{39, 9, 22, 22}, "the node keeps its new bounds");
}

void damageIsInFramePixels() {
    DamageScene scene;
    scene.scale = 2;
    scene.root->setBounds({50, 50, 100, 100});
    const auto child = scene.addDrawing(scene.root, {60, 60, 20, 20});
    const auto &first = scene.update();
    require(first.rects().front() == PixelBounds{0, 0, 200, 200}, "the frame is the root's bounds at the scale");
    child->setOpacity(0.5);
    const auto &damage = scene.update();
    require(damage.rects().size() == 1 && damage.rects().front() == PixelBounds{19, 19, 42, 42},
        "bounds map from the root's origin at the scale");
}

void meshedLayersDamageTheirFrame() {
    DamageScene scene;
    const auto meshed = scene.addDrawing(scene.root, {20, 20, 40, 40});
    std::vector<MeshVertex> vertices;
    for (const float y : {0.0f, 1.0f}) {
        for (const float x : {0.0f, 1.0f}) {
            vertices.push_back({{x, y}, {-0.25f + 1.5f * x, y, 0}});
        }
    }
    meshed->setMeshTransform(MeshTransform::create(std::move(vertices), {{{0, 1, 3, 2}, {0, 0, 0, 0}}}));
    const auto inside = scene.addDrawing(meshed, {0, 0, 5, 5});
    scene.update();
    // The mesh widens the layer by a quarter on each side: (10, 20, 60, 40), grown by a pixel.
    require(scene.scene.frameBounds(1) == PixelBounds{9, 19, 62, 42}, "a meshed layer's frame bounds are its mesh's frame");
    require(scene.scene.frameBounds(2) == scene.scene.frameBounds(1), "and those of what it draws");
    inside->setOpacity(0.5);
    const auto &damage = scene.update();
    require(damage.rects().size() == 1 && damage.rects().front() == PixelBounds{9, 19, 62, 42},
        "a change inside the mesh damages its frame");
}

void ancestorFiltersSpreadDamage() {
    DamageScene scene;
    auto parent = std::make_shared<Layer>();
    parent->setFrame({0, 0, 100, 100});
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(5);
    parent->setFilters({blur});
    scene.root->addSublayer(parent);
    const auto child = scene.addDrawing(parent, {40, 40, 10, 10});
    scene.update();
    child->setFrame({42, 40, 10, 10});
    const auto &damage = scene.update();
    const int32_t spread = int32_t(std::ceil(chainReach(*parent))) + 1;
    require(spread > 1, "a blur reaches beyond what it blurs");
    require(regionContains(damage, grown({40, 40, 10, 10}, spread)) && regionContains(damage, grown({42, 40, 10, 10}, spread)),
        "a change under a blurred parent damages as far as the blur reaches");
}

void filterSourceDamagesItsConsumer() {
    DamageScene scene;
    auto panel = std::make_shared<Layer>();
    panel->setFrame({50, 50, 40, 40});
    scene.root->addSublayer(panel);
    scene.drawing.push_back(panel);
    auto mask = std::make_shared<Layer>();
    mask->setFrame({0, 0, 10, 10});
    panel->addSublayer(mask);
    scene.drawing.push_back(mask);
    auto displacement = std::make_shared<DisplacementMapFilter>();
    displacement->setMap(mask);
    panel->setFilters({displacement});
    scene.update();
    const PixelBounds panelBounds = scene.scene.frameBounds(1);
    require(!isEmptyPixelBounds(panelBounds), "the panel draws");
    mask->setOpacity(0.25);
    const auto &damage = scene.update();
    require(regionContains(damage, panelBounds), "a changed mask damages the layer whose filter reads it");
}

void hierarchyChangeDamagesChangedSubtreeOnly() {
    DamageScene scene;
    scene.addDrawing(scene.root, {10, 10, 20, 20});
    scene.update();
    const auto added = scene.addDrawing(scene.root, {60, 60, 10, 10});
    const auto &addDamage = scene.update();
    require(!scene.scene.fullDamage(), "adding a sublayer preserves incremental damage");
    require(addDamage.rects().size() == 1 && addDamage.rects().front() == PixelBounds{59, 59, 12, 12},
        "adding a sublayer damages only the added layer's bounds");
    added->removeFromSuperlayer();
    const auto &removeDamage = scene.update();
    require(!scene.scene.fullDamage(), "removing a sublayer preserves incremental damage");
    require(removeDamage.rects().size() == 1 && removeDamage.rects().front() == PixelBounds{59, 59, 12, 12},
        "removing a sublayer damages only the removed layer's previous bounds");
}

void damagePreparedNodeTargetsNodeOnly() {
    DamageScene scene;
    const auto first = scene.addDrawing(scene.root, {10, 10, 20, 20});
    const auto second = scene.addDrawing(scene.root, {60, 60, 15, 15});
    scene.update();
    scene.update();
    require(!scene.scene.fullDamage() && scene.scene.damage().isEmpty(), "idle frame has no damage");
    const NodeID secondNode = scene.scene.nodeID(second);
    require(secondNode != noNode, "second layer has a node");
    scene.scene.damagePreparedNode(secondNode);
    require(!scene.scene.fullDamage(), "targeting a node keeps incremental damage");
    require(
        scene.scene.damage().rects().size() == 1 &&
            scene.scene.damage().rects().front() == PixelBounds{59, 59, 17, 17},
        "only the targeted node's frame bounds are damaged"
    );
    (void)first;
}

void removedOverlayBackdropPreservesEarlierBackdrop() {
    DamageScene scene;
    auto earlierContainer = std::make_shared<Layer>();
    earlierContainer->setFrame({0, 0, 100, 100});
    scene.root->addSublayer(earlierContainer);

    auto earlierBackdrop = std::make_shared<BackdropLayer>();
    earlierBackdrop->setFrame({0, 0, 80, 80});
    earlierBackdrop->setGroupName("earlier");
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(8);
    earlierBackdrop->setFilters({blur});
    earlierContainer->addSublayer(earlierBackdrop);
    scene.drawing.push_back(earlierBackdrop);

    auto earlierSibling = std::make_shared<BackdropLayer>();
    earlierSibling->setFrame({0, 0, 80, 80});
    earlierSibling->setGroupName("earlier");
    earlierSibling->setFilters({blur});
    earlierContainer->addSublayer(earlierSibling);
    scene.drawing.push_back(earlierSibling);

    auto overlayContainer = std::make_shared<Layer>();
    overlayContainer->setFrame({0, 0, 50, 50});
    scene.root->addSublayer(overlayContainer);

    auto overlayCell = std::make_shared<BackdropLayer>();
    overlayCell->setFrame({5, 5, 30, 30});
    overlayCell->setGroupName("overlay");
    overlayContainer->addSublayer(overlayCell);
    scene.drawing.push_back(overlayCell);

    SurfaceRegistry surfaces;
    const auto dummyOutput = surfaces.add({80, 80, 80, 80, PixelFormat::BGRA8Unorm}, std::make_shared<int>(1));
    const int targetTag = 1;
    const PixelBounds bounds{0, 0, 100, 100};

    scene.update();
    scene.scene.updateComposition(-1);
    {
        const auto &update = scene.scene.updateBackdrops(1.0, bounds, 1.0, &targetTag);
        const NodeID earlierNode = scene.scene.nodeID(earlierBackdrop);
        const auto &state = scene.scene.backdropState(earlierNode);
        require(state && state->group, "earlier backdrop group exists");
        auto buffer = std::make_unique<BackdropBuffer>();
        buffer->output = dummyOutput;
        buffer->target = &targetTag;
        buffer->persistent = true;
        buffer->capturingNode = earlierNode;
        buffer->capturingLayerID = state->layerID;
        buffer->captureRegion = state->group->visibleRegion;
        buffer->geometry.bufferTransform = translation(0, 0);
        state->group->buffer = std::move(buffer);
        state->group->recaptureRegion.clear();
        (void)update;
        scene.scene.finishBackdropUpdate();
    }

    // Remove the later overlay backdrop: its damage overlaps the earlier group's screen bounds
    // in X/Y, but lies strictly after all members of the earlier group in draw order.
    overlayCell->removeFromSuperlayer();
    scene.update();
    scene.scene.updateComposition(-1);
    require(!scene.scene.fullDamage(), "removing an overlay backdrop preserves incremental damage");
    {
        const auto &update = scene.scene.updateBackdrops(2.0, bounds, 1.0, &targetTag);
        const NodeID earlierNode = scene.scene.nodeID(earlierBackdrop);
        const auto &state = scene.scene.backdropState(earlierNode);
        require(state && state->group, "earlier backdrop group persists");
        require(
            state->group->recaptureRegion.empty() && state->group->keepsCaptureInDrawOrder,
            "earlier multi-member blurred backdrop group retains its buffer when a later overlay backdrop is removed"
        );
        scene.scene.finishBackdropUpdate();
    }
}

/// Animating a portal-hidden source placed at index 0 before an earlier blurred backdrop must not
/// invalidate that earlier backdrop when its only live replay draws after the backdrop.
void hiddenPortalSourceAtTreeStartPreservesEarlierBackdrop() {
    DamageScene scene;
    scene.root->setBounds({0, 0, 600, 400});

    // Hidden morph container inserted at index 0 (before the earlier navbar backdrop).
    auto hiddenContainer = std::make_shared<Layer>();
    hiddenContainer->setFrame({0, 0, 600, 400});
    auto morphItem = std::make_shared<Layer>();
    morphItem->setFrame({360, 20, 120, 160});
    hiddenContainer->addSublayer(morphItem);
    scene.root->addSublayer(hiddenContainer);
    scene.drawing.push_back(morphItem);

    auto earlierBackdrop = std::make_shared<BackdropLayer>();
    earlierBackdrop->setFrame({0, 0, 500, 80});
    earlierBackdrop->setGroupName("navbar");
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(8);
    earlierBackdrop->setFilters({blur});
    scene.root->addSublayer(earlierBackdrop);
    scene.drawing.push_back(earlierBackdrop);

    auto overlay = std::make_shared<Layer>();
    overlay->setFrame({360, 20, 200, 200});
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame(overlay->bounds());
    portal->setSourceLayer(hiddenContainer);
    portal->setHidesSourceLayer(true);
    portal->setMatchesPosition(true);
    portal->setMatchesTransform(true);
    overlay->addSublayer(portal);
    scene.root->addSublayer(overlay);

    SurfaceRegistry surfaces;
    const auto dummyOutput = surfaces.add({500, 80, 500, 80, PixelFormat::BGRA8Unorm}, std::make_shared<int>(1));
    const int targetTag = 1;
    const PixelBounds bounds{0, 0, 600, 400};

    // Frame 1: initial build and capture.
    scene.update();
    scene.scene.updateComposition(0);
    {
        const auto &update = scene.scene.updateBackdrops(1.0, bounds, 1.0, &targetTag);
        const NodeID earlierNode = scene.scene.nodeID(earlierBackdrop);
        const auto &state = scene.scene.backdropState(earlierNode);
        require(state && state->group, "earlier backdrop group exists on frame 1");
        auto buffer = std::make_unique<BackdropBuffer>();
        buffer->output = dummyOutput;
        buffer->target = &targetTag;
        buffer->persistent = true;
        buffer->capturingNode = earlierNode;
        buffer->capturingLayerID = state->layerID;
        buffer->captureRegion = state->group->visibleRegion;
        buffer->geometry.bufferTransform = translation(0, 0);
        state->group->buffer = std::move(buffer);
        state->group->recaptureRegion.clear();
        (void)update;
        scene.scene.finishBackdropUpdate();
    }

    // Frame 2: animate morphItem (which overlaps earlierBackdrop in screen space, but draws only
    // in the later portal replay while hiddenContainer at index 0 stays culled).
    morphItem->setFrame({370, 25, 130, 170});
    scene.update();
    scene.scene.updateComposition(0);
    require(!scene.scene.fullDamage(), "animating morph item keeps incremental damage");
    {
        const auto &update = scene.scene.updateBackdrops(2.0, bounds, 1.0, &targetTag);
        const NodeID earlierNode = scene.scene.nodeID(earlierBackdrop);
        const auto &state = scene.scene.backdropState(earlierNode);
        require(state && state->group, "earlier backdrop group persists on frame 2");
        require(
            state->group->recaptureRegion.empty() && state->group->keepsCaptureInDrawOrder,
            "earlier backdrop retains its buffer when a culled index-0 portal source animates behind a later replay"
        );
        (void)update;
        scene.scene.finishBackdropUpdate();
    }
}

} // namespace

int main() {
    return iprtest::runTests({
        {"regionHoldsRectangles", regionHoldsRectangles},
        {"regionCollapsesAtSixtyFiveRectangles", regionCollapsesAtSixtyFiveRectangles},
        {"firstAndUnchangedFrames", firstAndUnchangedFrames},
        {"movedLayerDamagesOldAndNewBounds", movedLayerDamagesOldAndNewBounds},
        {"damageIsInFramePixels", damageIsInFramePixels},
        {"ancestorFiltersSpreadDamage", ancestorFiltersSpreadDamage},
        {"meshedLayersDamageTheirFrame", meshedLayersDamageTheirFrame},
        {"filterSourceDamagesItsConsumer", filterSourceDamagesItsConsumer},
        {"hierarchyChangeDamagesChangedSubtreeOnly", hierarchyChangeDamagesChangedSubtreeOnly},
        {"damagePreparedNodeTargetsNodeOnly", damagePreparedNodeTargetsNodeOnly},
        {"removedOverlayBackdropPreservesEarlierBackdrop", removedOverlayBackdropPreservesEarlierBackdrop},
        {"hiddenPortalSourceAtTreeStartPreservesEarlierBackdrop", hiddenPortalSourceAtTreeStartPreservesEarlierBackdrop},
    });
}
