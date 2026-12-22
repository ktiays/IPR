//
//  Created by ktiays on 2026/11/14.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/LayerMask.h"
#include "Rendering/RenderContent.h"
#include "Rendering/SceneComposition.h"
#include "Rendering/SceneSnapshot.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <memory>

using namespace ipr;
using namespace ipr::rendering;
using iprtest::require;

namespace {

bool near(double a, double b) {
    return std::fabs(a - b) < 1e-9;
}

// The mask's texture coordinates follow the entry's through any crop: a point of the frame reads the mask at the
// point's place in the mask's frame.
void maskCoordinatesFollowTheEntry() {
    const Rect frame{10, 20, 40, 30};
    const Rect atlas{0.25, 0.5, 0.5, 0.25};
    const Rect maskFrame{0, 0, 80, 60};
    const Rect maskAtlas{0, 0, 0.5, 0.75};
    const auto transform = layerMaskTransform(frame, atlas, maskFrame, maskAtlas);
    // The frame's corners: (10, 20) at u 0.25 reads the mask at 10 / 80 of its atlas width.
    require(near(0.25 * transform[0] + transform[2], 10.0 / 80 * 0.5), "the left edge maps through");
    require(near(0.75 * transform[0] + transform[2], 50.0 / 80 * 0.5), "the right edge maps through");
    require(near(0.5 * transform[1] + transform[3], 20.0 / 60 * 0.75), "the top edge maps through");
    require(near(0.75 * transform[1] + transform[3], 50.0 / 60 * 0.75), "the bottom edge maps through");
    // A crop of the entry moves its frame and coordinates together: the map is unchanged.
    Rect cropped = frame;
    Rect croppedAtlas = atlas;
    require(cropRenderContent(cropped, croppedAtlas, Rect{20, 25, 10, 10}), "the crop keeps a part");
    const auto again = layerMaskTransform(cropped, croppedAtlas, maskFrame, maskAtlas);
    for (size_t index = 0; index < 4; ++index) {
        require(near(transform[index], again[index]), "a cropped entry keeps its mask map");
    }
}

// The mask surface covers the mask's extent within the entry's coverage, rounded outward; an inverted mask covers
// the coverage; a mask outside it needs none.
void maskSurfacesCoverTheMasksExtent() {
    const Rect coverage{0, 0, 40, 40};
    const auto bounds = layerMaskPixelBounds(Rect{10.2, 5.5, 20, 50}, coverage, 2, false);
    require(bounds && (*bounds)[0] == 20 && (*bounds)[1] == 11 && (*bounds)[2] == 61 && (*bounds)[3] == 80, "the extent within the coverage, rounded outward");
    const auto inverted = layerMaskPixelBounds(Rect{10, 5, 20, 50}, coverage, 2, true);
    require(inverted && (*inverted)[0] == 0 && (*inverted)[2] == 80, "an inverted mask covers the coverage");
    require(!layerMaskPixelBounds(Rect{50, 50, 10, 10}, coverage, 1, false), "a mask outside the coverage draws nothing");
    require(!layerMaskPixelBounds(std::nullopt, coverage, 1, false), "a mask that draws nothing needs no surface");
}

// Non-inverted masking drops entries when the mask is absent and crops to the mask; inverted masking keeps the whole entry.
void applyingAMaskCropsOrInverts() {
    RenderContent entry;
    entry.frame = {0, 0, 40, 40};
    entry.atlasRect = {0, 0, 1, 1};
    require(!applyLayerMask(entry, nullptr, false) && !entry.maskDraw, "no mask draws nothing");
    require(applyLayerMask(entry, nullptr, true) && !entry.maskDraw, "no inverted mask leaves the entry");
    RenderContent mask;
    mask.surface = nullptr;
    mask.frame = {10, 10, 20, 20};
    mask.atlasRect = {0, 0, 0.5, 0.5};
    require(applyLayerMask(entry, &mask, true) && !entry.maskDraw, "a mask without a surface is no mask");
}

std::shared_ptr<Layer> frameLayer(Rect frame) {
    auto layer = std::make_shared<Layer>();
    layer->setFrame(frame);
    return layer;
}

/// The snapshot of `root` whose every layer draws its bounds.
struct Snapshot {
    SceneSnapshot scene;
    std::shared_ptr<Layer> root;

    explicit Snapshot(std::shared_ptr<Layer> layer) : root(std::move(layer)) {
        root->addRenderingObserver(&scene, [this](Layer &changed, LayerChange change) {
            scene.noteChange(changed, change);
        });
        update();
    }

    ~Snapshot() {
        root->removeRenderingObserver(&scene);
    }

    void update() {
        scene.releaseFrame();
        scene.beginIncrementalFrame();
        scene.prepareLayersIncrementally(root, [](const std::shared_ptr<Layer> &layer, NodeID) {
            return ProjectionBounds{ProjectionBoundsKind::Finite, layer->bounds()};
        }, [](const auto &, const auto &) {}, 1);
        scene.updateComposition();
    }
};

// The mask's node follows the masked layer's sublayers in the node table; the composition keeps it out of the
// layer's children and draws it before the layer, and the masked layer routes offscreen under the mask's reason.
void masksAreNodesAfterTheSublayers() {
    auto root = frameLayer({0, 0, 100, 100});
    auto a = frameLayer({10, 10, 50, 50});
    auto sublayer = frameLayer({0, 0, 10, 10});
    a->addSublayer(sublayer);
    auto mask = frameLayer({5, 5, 20, 20});
    mask->addSublayer(frameLayer({0, 0, 4, 4}));
    a->setMask(mask);
    root->addSublayer(a);
    root->addSublayer(frameLayer({70, 70, 10, 10}));
    Snapshot snapshot(root);
    const auto &scene = snapshot.scene;
    const NodeID masked = scene.nodeID(a);
    const NodeID maskNode = scene.nodeID(mask);
    require(maskNode == scene.nodeID(sublayer) + 1, "the mask follows the sublayers");
    require(scene.subtreeEnd(masked) == maskNode + 2, "the masked layer's subtree holds the mask's");
    require(scene.nodes()[maskNode].isMask && !scene.nodes()[maskNode + 1].isMask, "only the mask's root is a mask");
    const auto &composition = scene.composition();
    require(composition.nodes[masked].mask == maskNode, "the masked node names its mask");
    require(composition.nodes[masked].children.size() == 1, "the mask is not a child");
    require(composition.nodes[masked].route == RenderRoute::Offscreen, "a masked layer draws into a surface");
    require(scene.passReason(masked) == RenderPassReason::mask, "under the mask's reason");
    size_t maskPosition = 0;
    size_t maskedPosition = 0;
    for (size_t index = 0; index < composition.executionOrder.size(); ++index) {
        if (composition.executionOrder[index] == maskNode) {
            maskPosition = index;
        }
        if (composition.executionOrder[index] == masked) {
            maskedPosition = index;
        }
    }
    require(maskPosition < maskedPosition, "the mask is drawn before its layer");

    // A change of the mask is prepared incrementally and damages the mask's place; a new mask rebuilds the table.
    mask->setPosition({30, 30});
    snapshot.update();
    require(!snapshot.scene.fullDamage(), "a moved mask is an incremental change");
    require(!snapshot.scene.damage().isEmpty(), "a moved mask damages its places");
    a->setMask(nullptr);
    snapshot.update();
    require(!snapshot.scene.damage().isEmpty() && snapshot.scene.nodeID(mask) == noNode, "a removed mask leaves the table");
    require(snapshot.scene.composition().nodes[snapshot.scene.nodeID(a)].route == RenderRoute::Direct, "an unmasked layer draws directly");
}

// A portal's replay root that is a mask elsewhere is placed as a sublayer, not drawn as a mask.
void buildSceneCompositionIgnoresStrayMasks() {
    std::vector<SceneNode> nodes(3);
    nodes[1].parent = 0;
    nodes[1].isMask = true;
    nodes[2].parent = 0;
    const auto composition = buildSceneComposition(nodes, {});
    require(composition.nodes[0].mask == noNode && composition.nodes[0].children.size() == 2, "a parent without a mask has none");
}

} // namespace

int main() {
    return iprtest::runTests({
        {"maskCoordinatesFollowTheEntry", maskCoordinatesFollowTheEntry},
        {"maskSurfacesCoverTheMasksExtent", maskSurfacesCoverTheMasksExtent},
        {"applyingAMaskCropsOrInverts", applyingAMaskCropsOrInverts},
        {"masksAreNodesAfterTheSublayers", masksAreNodesAfterTheSublayers},
        {"buildSceneCompositionIgnoresStrayMasks", buildSceneCompositionIgnoresStrayMasks},
    });
}
