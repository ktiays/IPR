//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/SceneCommit.h"
#include "Path/Path.h"
#include "Scene/BlurFilter.h"
#include "Scene/ImageContent.h"
#include "Scene/LayerOutput.h"
#include "Scene/PortalLayer.h"
#include "Scene/GlassForegroundFilter.h"
#include "Scene/SDFLayer.h"
#include "Scene/ShapeLayer.h"
#include <memory>
#include <string>
#include <thread>
#include <typeinfo>
#include <vector>

using namespace ipr;
using namespace ipr::rendering;

#include "Support/TestSupport.h"
using iprtest::require;

namespace {

class SolidImage : public ImageSource {
public:
    Size pixelSize() const override { return {4, 4}; }
    bool rasterize(size_t width, size_t height, Size, std::vector<uint8_t> &pixels) const override {
        pixels.assign(width * height * 4, 255);
        return true;
    }
};

std::shared_ptr<Layer> makeLayer(Rect bounds, Point position, const char *name = nullptr) {
    auto layer = std::make_shared<Layer>();
    layer->setBounds(bounds);
    layer->setPosition(position);
    if (name) {
        layer->setName(std::string(name));
    }
    return layer;
}

std::vector<uint64_t> ids(const std::vector<std::shared_ptr<Layer>> &layers) {
    std::vector<uint64_t> result;
    for (const auto &layer : layers) {
        result.push_back(layer ? layer->renderID() : 0);
    }
    return result;
}

/// Requires `copy` to mirror `model`: identity, type, state, filters, content and references,
/// and the same for every sublayer.
void requireMirrors(const Layer &model, const Layer &copy) {
    require(&model != &copy, "a render copy is a separate object");
    require(model.renderID() == copy.renderID(), "a render copy keeps its model's render ID");
    require(typeid(model) == typeid(copy), "a render copy has its model's type");
    require(model.name() == copy.name(), "the name is copied");
    require(model.bounds() == copy.bounds(), "the bounds are copied");
    require(model.position() == copy.position(), "the position is copied");
    require(model.transform() == copy.transform(), "the transform is copied");
    require(model.opacity() == copy.opacity(), "the opacity is copied");
    require(model.backgroundColor() == copy.backgroundColor(), "the background color is copied");
    require(static_cast<bool>(model.backgroundLayer()) == static_cast<bool>(copy.backgroundLayer()), "the background layer is copied");
    if (model.backgroundLayer()) {
        const auto &background = static_cast<const ShapeLayer &>(*model.backgroundLayer());
        const auto &copied = static_cast<const ShapeLayer &>(*copy.backgroundLayer());
        require(background.fillColor() == copied.fillColor(), "the background layer's fill is copied");
    }
    require(model.clipToBounds() == copy.clipToBounds(), "clipping is copied");
    if (const auto *shape = dynamic_cast<const ShapeLayer *>(&model)) {
        const auto &copied = static_cast<const ShapeLayer &>(copy);
        require(shape->fillColor() == copied.fillColor(), "a shape's fill color is copied");
        require(static_cast<bool>(shape->pathData()) == static_cast<bool>(copied.pathData()), "a shape's path is copied");
        if (shape->pathData()) {
            require(*shape->pathData() == *copied.pathData(), "a shape's path is copied");
        }
    }
    require(model.filters().size() == copy.filters().size(), "the filter list is copied");
    for (size_t index = 0; index < model.filters().size(); ++index) {
        const auto &filter = *model.filters()[index];
        const auto &copied = *copy.filters()[index];
        require(&filter != &copied, "a filter's render copy is a separate object");
        require(filter.renderID() == copied.renderID(), "a filter's render copy keeps its render ID");
        require(typeid(filter) == typeid(copied), "a filter's render copy has its type");
        require(ids(filter.referencedLayers()) == ids(copied.referencedLayers()), "a filter's references are the render copies");
        for (const auto &reference : copied.referencedLayers()) {
            for (const auto &original : filter.referencedLayers()) {
                require(!reference || reference != original, "a filter's render copy refers to no model layer");
            }
        }
    }
    if (!model.hasIntrinsicContent()) {
        require(static_cast<bool>(model.content()) == static_cast<bool>(copy.content()), "the content is copied");
        if (model.content()) {
            require(model.content() != copy.content(), "the content's render copy is a separate object");
            require(model.content()->renderID() == copy.content()->renderID(), "the content's render copy keeps its render ID");
        }
    }
    require(ids(model.referencedLayers()) == ids(copy.referencedLayers()), "the references are the render copies");
    require(static_cast<bool>(model.mask()) == static_cast<bool>(copy.mask()), "the mask is copied");
    if (model.mask()) {
        require(copy.mask()->superlayer() == &copy && copy.mask()->maskedLayer() == &copy, "a copied mask masks the render copy");
        requireMirrors(*model.mask(), *copy.mask());
    }
    require(model.invertsMask() == copy.invertsMask(), "invertsMask is copied");
    require(model.sublayers().size() == copy.sublayers().size(), "the sublayer list is copied");
    for (size_t index = 0; index < model.sublayers().size(); ++index) {
        require(copy.sublayers()[index]->superlayer() == &copy, "a copied sublayer's superlayer is the render copy");
        requireMirrors(*model.sublayers()[index], *copy.sublayers()[index]);
    }
}

struct Scene {
    std::shared_ptr<Layer> root = makeLayer({0, 0, 200, 200}, {100, 100}, "root");
    SceneCommitBuilder builder;
    RenderTree tree;

    std::shared_ptr<const SceneCommit> commit() {
        auto result = builder.build(root);
        tree.apply(*result);
        return result;
    }

    void requireMirrored() const {
        require(tree.root() != nullptr, "the render tree has a root");
        requireMirrors(*root, *tree.root());
    }
};

void shadowPropertiesAreCopiedAndInvalidated() {
    Scene scene;
    auto layer = scene.root;
    require(layer->shadowOpacity() == 0 && layer->shadowRadius() == 3 &&
                layer->shadowOffset() == Point{0, -3} && layer->shadowColor() == Color{0, 0, 0, 1} &&
                !layer->shadowPath() && !layer->shadowPathIsBounds() && !layer->invertsShadow() &&
                !layer->punchoutShadow() && layer->contentsScale() == 1,
            "shadow model defaults match Layer defaults");
    auto path = Path::rectangle({1, 2, 30, 40}).data();
    layer->setShadowPath(path);
    layer->setShadowOpacity(0.375f);
    layer->setShadowColor(Color{0.2, 0.3, 0.4, 0.5});
    layer->setShadowOffset({2.5, -4.25});
    layer->setShadowRadius(7.125);
    layer->setShadowPathIsBounds(true);
    layer->setInvertsShadow(true);
    layer->setPunchoutShadow(true);
    layer->setContentsScale(1.5);
    scene.commit();
    auto copy = scene.tree.root();
    require(copy->shadowOpacity() == 0.375f && copy->shadowRadius() == 7.125 &&
                copy->shadowOffset() == Point{2.5, -4.25} && copy->shadowColor() == layer->shadowColor() &&
                copy->shadowPathIsBounds() && copy->invertsShadow() && copy->punchoutShadow() &&
                copy->contentsScale() == 1.5,
            "commits carry every shadow property and contents scale");
    const auto originalPoint = copy->shadowPath()->points.front();
    path.points.front().x += 100;
    require(copy->shadowPath()->points.front() == originalPoint &&
                layer->shadowPath()->points.front() == originalPoint,
            "setting the shadow path copies its points");
    const auto revision = layer->commitRevision();
    require(!layer->setShadowPath(layer->shadowPath()) && layer->commitRevision() == revision,
            "an unchanged path does not produce another commit");
    layer->setShadowPath(path);
    require(copy->shadowPath()->points.front() == originalPoint,
            "the published render path remains immutable before the next commit");
    scene.commit();
    require(copy->shadowPath()->points.front() == path.points.front(), "the changed path is committed");
    layer->setShadowColor(std::nullopt);
    layer->setShadowPath(path::Data{});
    scene.commit();
    require(!copy->shadowColor() && copy->shadowPath() && copy->shadowPath()->empty(),
            "nil color and an explicit empty path remain distinct model values");
    layer->setShadowPath(std::nullopt);
    scene.commit();
    require(!copy->shadowPath(), "clearing the path is committed");
}

void firstCommitCopiesTheModel() {
    Scene scene;
    auto card = makeLayer({0, 0, 80, 40}, {50, 30}, "card");
    card->setBackgroundColor({1, 0, 0, 1});
    card->setCornerRadius(8);
    card->setOpacity(0.5);
    auto blur = std::make_shared<BlurFilter>();
    blur->setRadius(4);
    card->setFilters({blur});
    auto shape = std::make_shared<ShapeLayer>();
    shape->setFrame({10, 10, 20, 20});
    shape->setPath(Path::rectangle({0, 0, 20, 20}).data());
    shape->setFillColor({0, 1, 0, 1});
    auto image = makeLayer({0, 0, 4, 4}, {2, 2}, "image");
    image->setContent(std::make_shared<ImageContent>(std::make_shared<SolidImage>()));
    card->addSublayer(shape);
    card->addSublayer(image);
    scene.root->addSublayer(card);
    const auto commit = scene.commit();
    require(commit->layers.size() == 4, "the first commit carries every layer");
    require(commit->filters.size() == 1 && commit->contents.size() == 1, "the first commit carries every filter and content");
    require(!commit->sharesModelObjects, "every built-in object is copied");
    require(commit->layers.back().id == scene.root->renderID(), "layers are recorded after their sublayers");
    scene.requireMirrored();
    const auto &copiedBlur = static_cast<const BlurFilter &>(*scene.tree.filter(blur->renderID()));
    require(copiedBlur.radius() == 4, "filter parameters are copied");
    require(scene.tree.layer(card->renderID())->backgroundLayer() != nullptr, "the render copy draws its own background");
}

void unchangedModelCommitsNothing() {
    Scene scene;
    scene.root->addSublayer(makeLayer({0, 0, 10, 10}, {5, 5}));
    scene.commit();
    const auto commit = scene.commit();
    require(commit->empty(), "an unchanged model commits nothing");
    scene.requireMirrored();
}

void changeCommitsOnlyThatLayer() {
    Scene scene;
    auto parent = makeLayer({0, 0, 50, 50}, {25, 25});
    auto child = makeLayer({0, 0, 10, 10}, {5, 5});
    parent->addSublayer(child);
    scene.root->addSublayer(parent);
    scene.commit();
    const auto copy = scene.tree.layer(child->renderID());
    child->setPosition({40, 40});
    const auto commit = scene.commit();
    require(commit->layers.size() == 1 && commit->layers.front().id == child->renderID(),
        "a moved layer is the only one committed, although its ancestors' rasters changed");
    require(scene.tree.layer(child->renderID()) == copy, "an existing render copy is updated in place");
    scene.requireMirrored();
    child->setName(std::string("moved"));
    require(scene.commit()->layers.size() == 1, "a new name is committed");
    scene.requireMirrored();
}

// A mask is committed with its layer: a new mask, a mask moved to another layer, a sublayer that becomes a mask
// and a mask that becomes a sublayer reach the render tree; a removed mask's copy is dropped.
void masksAreCommitted() {
    Scene scene;
    auto a = makeLayer({0, 0, 50, 50}, {25, 25}, "a");
    auto b = makeLayer({0, 0, 50, 50}, {75, 25}, "b");
    auto mask = makeLayer({0, 0, 20, 20}, {10, 10}, "mask");
    mask->addSublayer(makeLayer({0, 0, 5, 5}, {2.5, 2.5}, "inside"));
    scene.root->addSublayer(a);
    scene.root->addSublayer(b);
    a->setMask(mask);
    a->setInvertsMask(true);
    scene.commit();
    scene.requireMirrored();
    require(scene.tree.layer(a->renderID())->mask() == scene.tree.layer(mask->renderID()), "the mask's copy masks the layer's copy");
    b->setMask(mask);
    scene.commit();
    scene.requireMirrored();
    require(!scene.tree.layer(a->renderID())->mask(), "a mask moved away leaves its old layer's copy");
    a->addSublayer(mask);
    scene.commit();
    scene.requireMirrored();
    b->setMask(mask);
    scene.commit();
    scene.requireMirrored();
    b->setMask(nullptr);
    scene.commit();
    scene.requireMirrored();
    require(!scene.tree.layer(mask->renderID()), "a mask no longer reached is removed from the render tree");
}

void backgroundColorChangesAreCommitted() {
    Scene scene;
    auto fill = makeLayer({0, 0, 14, 14}, {7, 7});
    fill->setBackgroundColor({1, 0, 0, 1});
    scene.root->addSublayer(fill);
    scene.commit();
    // Only the background layer, which is not a sublayer, reports the new color.
    fill->setBackgroundColor({0, 0, 1, 1});
    const auto commit = scene.commit();
    require(commit->layers.size() == 1 && commit->layers.front().id == fill->renderID(),
        "a new background color commits its layer");
    scene.requireMirrored();
    fill->setBackgroundColor({0, 0, 0, 0});
    require(scene.commit()->layers.size() == 1, "a clear background color is committed");
    scene.requireMirrored();
}

void copiesReportChangesToTheirObservers() {
    Scene scene;
    auto child = makeLayer({0, 0, 10, 10}, {5, 5});
    scene.root->addSublayer(child);
    scene.commit();
    int changes = 0;
    scene.tree.root()->addRenderingObserver(&changes, [&](Layer &changed, LayerChange) {
        if (changed.renderID() == child->renderID()) {
            ++changes;
        }
    });
    child->setOpacity(0.25);
    scene.commit();
    require(changes > 0, "applying a commit reports the change on the render copy's tree");
    const int before = changes;
    scene.commit();
    require(changes == before, "an empty commit reports nothing");
}

void valuelessChangesAreReplayed() {
    Scene scene;
    auto child = makeLayer({0, 0, 10, 10}, {5, 5});
    scene.root->addSublayer(child);
    scene.commit();
    int contentChanges = 0;
    scene.tree.root()->addRenderingObserver(&contentChanges, [&](Layer &changed, LayerChange change) {
        if (changed.renderID() == child->renderID() && change == LayerChange::Content) {
            ++contentChanges;
        }
    });
    child->setNeedsContentUpdate();
    scene.commit();
    require(contentChanges == 1, "a change reported without a new value is reported once on the render copy");
    scene.commit();
    require(contentChanges == 1, "a replayed change is not reported again");

    child->setNeedsContentUpdate();
    const auto older = scene.builder.build(scene.root);
    child->setOpacity(0.5);
    const auto newer = scene.builder.build(scene.root);
    scene.tree.apply(mergedCommit(*older, *newer));
    require(contentChanges == 2, "a merged commit replays a change the older commit carried");
    require(scene.tree.layer(child->renderID())->opacity() == 0.5, "the merged commit carries the newer state");
}

void refusedOutputsAreRefusedByTheRenderCopy() {
    Scene scene;
    auto source = makeLayer({0, 0, 20, 20}, {10, 10}, "source");
    auto output = std::make_shared<LayerOutput>(source, LayerOutputUpdateMode::Live);
    auto display = makeLayer({0, 0, 20, 20}, {50, 50}, "display");
    display->setContent(std::make_shared<LayerOutputContent>(output));
    scene.root->addSublayer(source);
    scene.root->addSublayer(display);
    const auto other = std::make_shared<int>(0);
    require(output->bindRenderer(other), "another renderer draws the output first");
    auto commit = scene.builder.build(scene.root);
    commit->refusedOutputs.push_back(output->renderID());
    scene.tree.apply(*commit);
    const auto copiedOutput = scene.tree.output(output->renderID());
    require(copiedOutput != nullptr, "the output has a render copy");
    const auto renderer = std::make_shared<int>(0);
    require(!copiedOutput->bindRenderer(renderer), "the render copy of a refused output refuses the renderer");

    auto second = std::make_shared<LayerOutput>(source, LayerOutputUpdateMode::Live);
    display->setContent(std::make_shared<LayerOutputContent>(second));
    const auto older = scene.builder.build(scene.root);
    auto newer = scene.builder.build(scene.root);
    auto refused = std::make_shared<SceneCommit>(*older);
    refused->refusedOutputs.push_back(second->renderID());
    scene.tree.apply(mergedCommit(*refused, *newer));
    require(!scene.tree.output(second->renderID())->bindRenderer(renderer), "a merged commit keeps the older commit's refusals");
}

// Only a manual output's content takes its size from the captured size, so only a manual output
// reports a new one: a live output whose captured size moves under a scale asks for no frame.
void onlyManualOutputsReportTheirCapturedSize() {
    auto source = makeLayer({0, 0, 20, 20}, {10, 10}, "source");
    for (const auto mode : {LayerOutputUpdateMode::Live, LayerOutputUpdateMode::Manual}) {
        auto output = std::make_shared<LayerOutput>(source, mode);
        int notifications = 0;
        int owner = 0;
        output->addObserver(&owner, [&] { ++notifications; });
        output->setCapturedSize({20.000001, 19.999999});
        output->setCapturedSize({20.000002, 19.999998});
        output->setCapturedSize({20.000002, 19.999998});
        if (mode == LayerOutputUpdateMode::Live) {
            require(notifications == 0, "a live output reports no captured size");
        } else {
            require(notifications == 2, "a manual output reports each new captured size once");
        }
        require(output->capturedSize() && output->capturedSize()->width == 20.000002, "the captured size is kept");
        output->removeObserver(&owner);
    }
}

void removalAndReparenting() {
    Scene scene;
    auto a = makeLayer({0, 0, 50, 50}, {25, 25}, "a");
    auto b = makeLayer({0, 0, 40, 40}, {20, 20}, "b");
    auto c = makeLayer({0, 0, 30, 30}, {15, 15}, "c");
    auto d = makeLayer({0, 0, 20, 20}, {10, 10}, "d");
    a->addSublayer(b);
    b->addSublayer(c);
    scene.root->addSublayer(a);
    scene.root->addSublayer(d);
    scene.commit();
    // Swap a parent and its child, move a subtree across, and reorder the root's sublayers.
    scene.root->addSublayer(b);
    b->addSublayer(a);
    a->addSublayer(c);
    scene.root->addSublayer(d);
    scene.commit();
    scene.requireMirrored();
    const std::weak_ptr<Layer> removedCopy = scene.tree.layer(c->renderID());
    c->removeFromSuperlayer();
    const auto commit = scene.commit();
    require(commit->removedLayers.size() == 1 && commit->removedLayers.front() == c->renderID(), "a removed layer's ID is committed");
    require(scene.tree.layer(c->renderID()) == nullptr && removedCopy.expired(), "the render copy of a removed layer is released");
    scene.requireMirrored();
    // Removing a subtree removes every layer in it.
    b->removeFromSuperlayer();
    require(scene.commit()->removedLayers.size() == 2, "a removed subtree's IDs are committed");
    require(scene.tree.layerCount() == 2, "only the root and the remaining sublayer are left");
    scene.requireMirrored();
    // A layer added back is committed as new.
    scene.root->addSublayer(c);
    scene.commit();
    scene.requireMirrored();
}

void filterReferencesResolveToRenderCopies() {
    Scene scene;
    auto field = std::make_shared<SDFLayer>();
    field->setFrame({0, 0, 40, 40});
    auto refracted = makeLayer({0, 0, 40, 40}, {60, 60});
    auto foreground = std::make_shared<GlassForegroundFilter>();
    foreground->setShape(field);
    foreground->setAberrationAmount(6);
    refracted->setFilters({foreground});
    scene.root->addSublayer(field);
    scene.root->addSublayer(refracted);
    scene.commit();
    scene.requireMirrored();
    const auto copy = std::static_pointer_cast<GlassForegroundFilter>(scene.tree.filter(foreground->renderID()));
    require(copy->shape() == scene.tree.layer(field->renderID()), "a filter's shape is the shape's render copy");
    const uint64_t revision = copy->revision();
    foreground->setAberrationAmount(9);
    const auto commit = scene.commit();
    require(commit->filters.size() == 1 && commit->contents.empty(), "a filter parameter change commits the filter");
    require(copy->aberrationAmount() == 9 && copy->revision() != revision,
        "the filter's render copy takes the parameter and reports it");
    require(copy->shape() == scene.tree.layer(field->renderID()), "the shape reference survives a parameter change");
    foreground->setShape(nullptr);
    scene.commit();
    require(copy->shape() == nullptr, "a cleared reference is cleared in the render copy");
    scene.requireMirrored();
}

void portalSourceOutsideTheTree() {
    Scene scene;
    auto external = makeLayer({0, 0, 30, 30}, {15, 15}, "external");
    auto source = makeLayer({0, 0, 10, 10}, {5, 5}, "source");
    external->addSublayer(source);
    auto portal = std::make_shared<PortalLayer>();
    portal->setFrame({0, 0, 30, 30});
    portal->setSourceLayer(source);
    scene.root->addSublayer(portal);
    scene.commit();
    scene.requireMirrored();
    const auto copiedSource = scene.tree.layer(source->renderID());
    require(copiedSource && copiedSource != source, "a portal's source outside the tree is committed");
    require(copiedSource->superlayer() == scene.tree.layer(external->renderID()).get(), "the source's tree is committed with it");
    source->setOpacity(0.5);
    require(scene.commit()->layers.size() == 1, "a change in the source's tree is committed");
    require(copiedSource->opacity() == 0.5, "the source's render copy takes it");
    portal->removeFromSuperlayer();
    const auto commit = scene.commit();
    require(commit->removedLayers.size() == 3, "the portal and the tree only it reached are removed");
    require(scene.tree.layerCount() == 1, "only the root is left");
}

void outputsFollowTheirSource() {
    Scene scene;
    auto source = makeLayer({0, 0, 20, 20}, {10, 10}, "source");
    auto output = std::make_shared<LayerOutput>(source, LayerOutputUpdateMode::Manual);
    auto display = makeLayer({0, 0, 20, 20}, {50, 50}, "display");
    display->setContent(std::make_shared<LayerOutputContent>(output));
    scene.root->addSublayer(source);
    scene.root->addSublayer(display);
    scene.commit();
    scene.requireMirrored();
    const auto copiedOutput = scene.tree.output(output->renderID());
    require(copiedOutput && copiedOutput != output, "the output has a render copy");
    require(copiedOutput->sourceLayer() == scene.tree.layer(source->renderID()), "the output reads the source's render copy");
    const auto content = std::dynamic_pointer_cast<LayerOutputContent>(scene.tree.layer(display->renderID())->content());
    require(content && content->output() == copiedOutput, "the output's content shows the output's render copy");
    const uint64_t revision = copiedOutput->updateRevision();
    output->requestUpdate();
    const auto commit = scene.commit();
    require(commit->outputs.size() == 1, "a requested update is committed");
    require(copiedOutput->updateRevision() != revision, "the output's render copy is asked to update");
    copiedOutput->setCapturedSize({20, 20});
    require(!output->capturedSize(), "a captured size stays with the render copy");
}

void preparationReportsReachTheModel() {
    Scene scene;
    auto image = makeLayer({0, 0, 4, 4}, {2, 2});
    const auto content = std::make_shared<ImageContent>(std::make_shared<SolidImage>());
    image->setContent(content);
    auto shape = std::make_shared<ShapeLayer>();
    shape->setFrame({0, 0, 10, 10});
    scene.root->addSublayer(image);
    scene.root->addSublayer(shape);
    scene.commit();
    require(scene.tree.takePreparationReports().empty(), "nothing is reported before a preparation fails");
    scene.tree.layer(image->renderID())->content()->setPreparationState(RenderState::Failed);
    contentForLayer(scene.tree.layer(shape->renderID()))->setPreparationState(RenderState::Empty);
    const auto reports = scene.tree.takePreparationReports();
    require(reports.size() == 2, "each changed preparation state is reported once");
    require(scene.tree.takePreparationReports().empty(), "a reported state is not reported again");
    scene.builder.applyPreparationReports(reports);
    require(content->preparationState() == RenderState::Failed, "the model content takes the render copy's state");
    require(shape->content() && shape->content()->preparationState() == RenderState::Empty,
        "a model's intrinsic content takes its render copy's state");
}

/// A tree that applied two commits one by one equals one that applied them merged.
void mergedCommitsEqualSequentialCommits() {
    auto root = makeLayer({0, 0, 200, 200}, {100, 100}, "root");
    auto a = makeLayer({0, 0, 50, 50}, {25, 25}, "a");
    auto b = makeLayer({0, 0, 40, 40}, {20, 20}, "b");
    root->addSublayer(a);
    root->addSublayer(b);
    SceneCommitBuilder builder;
    RenderTree sequential;
    RenderTree merged;
    const auto first = builder.build(root);
    sequential.apply(*first);
    merged.apply(*first);
    // The second commit adds and changes; the third removes what the second added, moves a
    // layer and re-adds one the second removed.
    auto added = makeLayer({0, 0, 5, 5}, {1, 1}, "added");
    a->addSublayer(added);
    b->setOpacity(0.5);
    b->removeFromSuperlayer();
    const auto second = builder.build(root);
    added->removeFromSuperlayer();
    root->addSublayer(b);
    b->addSublayer(a);
    a->setPosition({30, 30});
    const auto third = builder.build(root);
    sequential.apply(*second);
    sequential.apply(*third);
    merged.apply(mergedCommit(*second, *third));
    requireMirrors(*root, *sequential.root());
    requireMirrors(*root, *merged.root());
    require(sequential.layerCount() == merged.layerCount(), "both trees hold the same layers");
}

void resetCommitsEverything() {
    Scene scene;
    scene.root->addSublayer(makeLayer({0, 0, 10, 10}, {5, 5}));
    scene.commit();
    scene.builder.reset();
    scene.tree.clear();
    const auto commit = scene.commit();
    require(commit->layers.size() == 2, "after a reset the whole model is committed");
    scene.requireMirrored();
}

/// A source whose pixels can be drawn only on the thread that created it.
class ThreadAffineImage : public ImageSource {
public:
    explicit ThreadAffineImage(bool fails = false) : fails_(fails) {}

    Size pixelSize() const override { return {3, 2}; }

    bool rasterize(size_t width, size_t height, Size, std::vector<uint8_t> &pixels) const override {
        ++rasterizations;
        if (fails_ || std::this_thread::get_id() != owner_) {
            return false;
        }
        pixels.assign(width * height * 4, 0);
        for (size_t y = 0; y < 2; ++y) {
            for (size_t x = 0; x < 3; ++x) {
                pixels[(y * width + x) * 4] = static_cast<uint8_t>(y * 3 + x + 1);
            }
        }
        return true;
    }

    bool rasterizesOnOwningThread() const override { return true; }

    mutable size_t rasterizations = 0;

private:
    bool fails_;
    std::thread::id owner_ = std::this_thread::get_id();
};

void owningThreadSourcesAreRasterizedIntoTheCommit() {
    Scene scene;
    scene.builder.setSharesModelObjects(false);
    auto source = std::make_shared<ThreadAffineImage>();
    auto layer = makeLayer({0, 0, 3, 2}, {1.5, 1});
    layer->setContent(std::make_shared<ImageContent>(source));
    scene.root->addSublayer(layer);
    scene.commit();
    require(source->rasterizations == 1, "the owning thread rasterizes the source once, while committing");
    const auto copy = std::dynamic_pointer_cast<ImageContent>(scene.tree.root()->sublayers()[0]->content());
    require(copy && copy->source() != source, "the render copy carries the pixels, not the source");
    std::vector<uint8_t> whole;
    std::vector<uint8_t> region;
    std::thread renderer([&] {
        copy->copyPixels(4, 3, whole);
        copy->copyRegionPixels({1, 1, 2, 1}, region);
    });
    renderer.join();
    require(whole.size() == 4 * 3 * 4 && whole[0] == 1 && whole[(1 * 4 + 2) * 4] == 6, "the captured pixels rasterize anywhere");
    require(region.size() == 2 * 4 && region[0] == 5 && region[4] == 6, "a region of the captured pixels rasterizes anywhere");
    scene.commit();
    require(source->rasterizations == 1, "an unchanged content is not rasterized again");

    auto failing = std::make_shared<ThreadAffineImage>(true);
    layer->setContent(std::make_shared<ImageContent>(failing));
    scene.commit();
    const auto unavailable = scene.tree.root()->sublayers()[0]->content();
    require(unavailable && !unavailable->isImageContent(), "content whose capture fails is committed as a placeholder");

    Scene shared;
    auto kept = std::make_shared<ThreadAffineImage>();
    auto sharedLayer = makeLayer({0, 0, 3, 2}, {1.5, 1});
    sharedLayer->setContent(std::make_shared<ImageContent>(kept));
    shared.root->addSublayer(sharedLayer);
    shared.commit();
    const auto sharedCopy = std::dynamic_pointer_cast<ImageContent>(shared.tree.root()->sublayers()[0]->content());
    require(kept->rasterizations == 0 && sharedCopy && sharedCopy->source() == kept, "a synchronous commit keeps the source");
}

} // namespace

int main() {
    return iprtest::runTests({
        {"firstCommitCopiesTheModel", firstCommitCopiesTheModel},
        {"shadowPropertiesAreCopiedAndInvalidated", shadowPropertiesAreCopiedAndInvalidated},
        {"unchangedModelCommitsNothing", unchangedModelCommitsNothing},
        {"changeCommitsOnlyThatLayer", changeCommitsOnlyThatLayer},
        {"backgroundColorChangesAreCommitted", backgroundColorChangesAreCommitted},
        {"masksAreCommitted", masksAreCommitted},
        {"copiesReportChangesToTheirObservers", copiesReportChangesToTheirObservers},
        {"valuelessChangesAreReplayed", valuelessChangesAreReplayed},
        {"refusedOutputsAreRefusedByTheRenderCopy", refusedOutputsAreRefusedByTheRenderCopy},
        {"onlyManualOutputsReportTheirCapturedSize", onlyManualOutputsReportTheirCapturedSize},
        {"removalAndReparenting", removalAndReparenting},
        {"filterReferencesResolveToRenderCopies", filterReferencesResolveToRenderCopies},
        {"portalSourceOutsideTheTree", portalSourceOutsideTheTree},
        {"outputsFollowTheirSource", outputsFollowTheirSource},
        {"preparationReportsReachTheModel", preparationReportsReachTheModel},
        {"mergedCommitsEqualSequentialCommits", mergedCommitsEqualSequentialCommits},
        {"resetCommitsEverything", resetCommitsEverything},
        {"owningThreadSourcesAreRasterizedIntoTheCommit", owningThreadSourcesAreRasterizedIntoTheCommit},
    });
}
