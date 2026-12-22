//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Layer.h"
#include "Scene/LayerContent.h"
#include "Scene/ShapeContent.h"
#include "Path/Path.h"
#include "Scene/ShapeLayer.h"
#include "Scene/PortalLayer.h"
#include "Scene/SDFElementLayer.h"
#include "Scene/SDFLayer.h"
#include <vector>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>

#include "Support/TestSupport.h"
using iprtest::require;

int main() {
    try {
        {
            // Layer mask ownership: the mask's superlayer
            // is the masked layer, but it is not a sublayer; a layer that is a sublayer or another layer's mask is
            // taken from there; removing it from its superlayer clears the mask.
            auto layer = std::make_shared<ipr::Layer>();
            auto other = std::make_shared<ipr::Layer>();
            auto mask = std::make_shared<ipr::Layer>();
            std::vector<ipr::LayerChange> changes;
            layer->setChangeHandler([&](ipr::LayerChange change) {
                changes.push_back(change);
            });
            const auto revision = layer->rasterRevision();
            require(layer->setMask(mask), "setting a mask changes it");
            require(layer->mask() == mask && mask->superlayer() == layer.get(), "the mask's superlayer is the masked layer");
            require(mask->maskedLayer() == layer.get() && layer->sublayers().empty(), "the mask is not a sublayer");
            require(!layer->setMask(mask), "the same mask changes nothing");
            require(!changes.empty() && changes.front() == ipr::LayerChange::Hierarchy, "a new mask is a hierarchy change");
            require(layer->rasterRevision() > revision, "a new mask invalidates the layer's raster");
            const auto maskRevision = layer->rasterRevision();
            mask->setOpacity(0.5);
            require(layer->rasterRevision() > maskRevision, "a change of the mask reaches the masked layer");
            require(other->setMask(mask), "another layer takes the mask");
            require(!layer->mask() && other->mask() == mask && mask->superlayer() == other.get(), "a mask moves to its new layer");
            other->addSublayer(mask);
            require(!other->mask() && other->sublayers().size() == 1 && !mask->maskedLayer(), "adding a mask as a sublayer clears the mask");
            require(layer->setMask(mask), "a sublayer becomes a mask");
            require(other->sublayers().empty() && mask->superlayer() == layer.get(), "a mask is taken from its superlayer");
            mask->removeFromSuperlayer();
            require(!layer->mask() && !mask->superlayer(), "removing a mask from its superlayer clears the mask");
            layer->setMask(mask);
            auto replacement = std::make_shared<ipr::Layer>();
            layer->setMask(replacement);
            require(!mask->superlayer() && layer->mask() == replacement, "a replaced mask is detached");
            layer->setMask(nullptr);
            require(!layer->mask() && !replacement->superlayer(), "clearing the mask detaches it");
            bool threw = false;
            try {
                layer->setMask(layer);
            } catch (const std::invalid_argument &) {
                threw = true;
            }
            require(threw, "a layer cannot mask itself");
            auto child = std::make_shared<ipr::Layer>();
            layer->addSublayer(child);
            threw = false;
            try {
                child->setMask(layer);
            } catch (const std::invalid_argument &) {
                threw = true;
            }
            require(threw && !child->mask(), "an ancestor cannot be a mask");
            layer->setBackgroundColor({1, 0, 0, 1});
            threw = false;
            try {
                other->setMask(layer->backgroundLayer());
            } catch (const std::invalid_argument &) {
                threw = true;
            }
            require(threw, "a background layer belongs to its layer");
            require(!layer->invertsMask() && layer->setInvertsMask(true) && layer->invertsMask(), "invertsMask defaults to false");
            {
                auto owner = std::make_shared<ipr::Layer>();
                owner->setMask(mask);
            }
            require(!mask->superlayer(), "a destroyed layer leaves its mask without a superlayer");
            auto copy = layer->makeRenderCopy();
            copy->copyRenderState(*layer);
            require(copy->invertsMask() && !copy->mask(), "a render copy takes invertsMask, not the mask");
        }
        {
            // Layer background color: a layer-owned shape over the bounds, matching the corner
            // radii and curve, made for the first visible color and never a sublayer.
            auto layer = std::make_shared<ipr::Layer>();
            layer->setBounds({10, 20, 40, 30});
            layer->setCornerRadius(6);
            layer->setBackgroundColor({0, 0, 0, 0});
            require(!layer->backgroundLayer(), "a clear background makes no shape");
            const auto revision = layer->rasterRevision();
            layer->setBackgroundColor({1, 0, 0, 1});
            const auto background = std::dynamic_pointer_cast<ipr::ShapeLayer>(layer->backgroundLayer());
            require(background && layer->sublayers().empty(), "the background is a shape, not a sublayer");
            require(background->superlayer() == layer.get(), "the background reports its layer");
            require(layer->rasterRevision() > revision, "a background invalidates the layer's raster");
            require(background->fillColor() == ipr::Color{1, 0, 0, 1}, "background fill");
            require(background->uniformFillColor().has_value(), "the background is a uniform fill");
            require(
                background->bounds() == ipr::Rect(0, 0, 40, 30) &&
                    background->position() == ipr::Point{30, 35},
                "the background covers the bounds at their origin"
            );
            require(
                background->cornerRadius() == 6 && background->clipToBounds(),
                "the background takes the corners"
            );
            layer->setCornerCurve(ipr::CornerCurve::Circular);
            layer->setBounds({0, 0, 50, 10});
            require(
                background->cornerCurve() == ipr::CornerCurve::Circular, "the background follows the curve"
            );
            require(background->bounds() == ipr::Rect(0, 0, 50, 10), "the background follows the bounds");
            size_t visited = 0;
            bool backgroundFirst = false;
            auto sublayer = std::make_shared<ipr::Layer>();
            layer->addSublayer(sublayer);
            layer->forEachRenderedSublayer([&](const std::shared_ptr<ipr::Layer> &child) {
                backgroundFirst |= visited == 0 && child == background;
                ++visited;
            });
            require(backgroundFirst && visited == 2, "renderers visit the background first");
            background->removeFromSuperlayer();
            require(background->superlayer() == layer.get(), "the background stays with its layer");
            bool rejected = false;
            try {
                sublayer->addSublayer(background);
            } catch (const std::invalid_argument &) {
                rejected = true;
            }
            require(rejected, "a background cannot move to another layer");
            layer->setBackgroundColor({0, 0, 0, 0});
            require(
                layer->backgroundLayer() == background && background->fillColor().alpha == 0,
                "a clear color keeps the shape without a visible fill"
            );
            std::weak_ptr<ipr::Layer> weakLayer = layer;
            layer.reset();
            require(
                weakLayer.expired() && background->superlayer() == nullptr,
                "a destroyed layer releases its background"
            );
        }
        {
            // A shape that fills its bounds with one color has a small solid raster; anything
            // else keeps a raster at the layer's pixel size.
            auto shape = std::make_shared<ipr::ShapeLayer>();
            shape->initializeIntrinsicContent(std::make_shared<ipr::ShapeContent>(shape));
            ipr::ShapeContent &content = static_cast<ipr::ShapeContent &>(*ipr::contentForLayer(shape));
            shape->setBounds({0, 0, 400, 3000});
            shape->setFillColor({0.2, 0.4, 0.6, 1});
            shape->setPath(ipr::Path::rectangle({0, 0, 400, 3000}).data());
            require(shape->uniformFillColor().has_value(), "a rectangle over the bounds is a uniform fill");
            const auto solid = content.contentSize(3);
            require(
                solid.width == ipr::uniformFillRasterSize && solid.height == ipr::uniformFillRasterSize,
                "a uniform fill takes a small raster"
            );
            shape->setBounds({0, 0, 400, 2000});
            require(shape->uniformFillColor().has_value(), "a rectangle beyond the bounds still covers them");
            shape->setBounds({0, 0, 400, 3000});
            shape->setPath(ipr::Path::rectangle({0, 0, 400, 2999}).data());
            require(!shape->uniformFillColor(), "a rectangle short of the bounds leaves part uncovered");
            require(content.contentSize(3).width == 1200, "a partial fill rasterizes at the layer size");
            shape->setPath(ipr::Path::ellipse({0, 0, 400, 3000}).data());
            require(!shape->uniformFillColor(), "an ellipse is not uniform");
            shape->setPath(ipr::Path::rectangle({0, 0, 400, 3000}).data());
            shape->setStroke(ipr::path::StrokeStyle{});
            require(!shape->uniformFillColor(), "a stroked rectangle is not uniform");
            shape->setStroke(std::nullopt);
            shape->setFillColor({0, 0, 0, 0});
            require(!shape->uniformFillColor(), "a clear fill has no content");
            require(content.contentSize(3).width < 0, "a clear fill takes no raster");
        }
        {
            ipr::Layer rounded;
            require(rounded.cornerCurve() == ipr::CornerCurve::Continuous, "continuous corners by default");
            require(rounded.cornerRadius() == 0, "zero radius by default");
            require(rounded.setCornerRadius(24), "radius invalidates composition");
            const auto revision = rounded.rasterRevision();
            require(!rounded.setCornerRadius(24), "unchanged radius does not invalidate");
            require(rounded.setCornerCurve(ipr::CornerCurve::Circular), "curve change invalidates");
            require(rounded.rasterRevision() > revision, "curve updates raster revision");
            bool invalid = false;
            try {
                rounded.setCornerRadius(-1);
            } catch (const std::invalid_argument &) {
                invalid = true;
            }
            require(invalid && rounded.cornerRadius() == 24, "invalid radius leaves the model unchanged");
            const ipr::CornerRadii mixed{0, 12, 28, 44};
            require(rounded.setCornerRadii(mixed), "independent radii invalidate composition");
            require(std::isnan(rounded.cornerRadius()), "mixed radii have no scalar radius");
            require(rounded.hasRoundedCorners(), "zero first corner does not hide other corners");
            require(!rounded.setCornerRadii(mixed), "unchanged independent radii do not invalidate");
            const auto mixedRevision = rounded.rasterRevision();
            for (size_t index = 0; index < 4; ++index) {
                for (double value :
                     {-1.0,
                      std::numeric_limits<double>::infinity(),
                      std::numeric_limits<double>::quiet_NaN()}) {
                    auto values = mixed.values();
                    values[index] = value;
                    invalid = false;
                    try {
                        rounded.setCornerRadii({values[0], values[1], values[2], values[3]});
                    } catch (const std::invalid_argument &) {
                        invalid = true;
                    }
                    require(
                        invalid && rounded.cornerRadii() == mixed,
                        "invalid corner rejects the entire assignment"
                    );
                    require(
                        rounded.rasterRevision() == mixedRevision, "rejected assignment does not invalidate"
                    );
                }
            }
            rounded.setCornerRadius(9);
            require(
                rounded.cornerRadii() == ipr::CornerRadii{9, 9, 9, 9}, "scalar setter overwrites every corner"
            );
            require(rounded.cornerRadius() == 9, "uniform radii restore the scalar getter");
            require(!rounded.hasExplicitCornerRadii(), "scalar setter selects uniform radius state");
            const auto scalarRevision = rounded.rasterRevision();
            require(
                rounded.setCornerRadii({9, 9, 9, 9}),
                "equal explicit radii still change native representation"
            );
            require(rounded.hasExplicitCornerRadii(), "equal radii preserve explicit array presence");
            require(rounded.rasterRevision() > scalarRevision, "representation change invalidates rendering");
            auto copy = rounded.makeRenderCopy();
            copy->copyRenderState(rounded);
            require(copy->hasExplicitCornerRadii(), "render copy preserves explicit array presence");
            require(rounded.setCornerRadius(9), "equal scalar radius clears explicit array presence");
            copy->copyRenderState(rounded);
            require(!copy->hasExplicitCornerRadii(), "render copy preserves uniform radius state");
        }
        ipr::Layer layer;
        unsigned changes = 0;
        ipr::LayerChange lastChange = ipr::LayerChange::Layout;
        layer.setChangeHandler([&](ipr::LayerChange change) {
            ++changes;
            lastChange = change;
        });
        require(layer.bounds() == ipr::Rect(), "zero initial bounds");
        require(layer.anchorPoint() == ipr::Point{0.5, 0.5}, "centered initial anchor");
        require(layer.opacity() == 1 && !layer.clipToBounds(), "initial composition properties");
        require(layer.transform() == ipr::Transform3D{}, "identity initial transform");
        layer.setBounds({10, -20, 200, 100});
        layer.setPosition({70, 90});
        layer.setAnchorPoint({0.25, 0.75});
        require(layer.anchor() == ipr::Point{60, 55}, "anchor includes bounds origin");
        require(layer.layoutOrigin() == ipr::Point{10, 35}, "layout subtracts bounds origin");
        require(!layer.setPosition({70, 90}), "unchanged position does not request work");
        layer.setContentGravity(ipr::ContentGravity::ResizeAspect);
        require(
            layer.contentBounds({100, 100}, 2) == ipr::Rect(60, -20, 100, 100),
            "aspect fit and scrolled bounds"
        );
        layer.setContentGravity(ipr::ContentGravity::ResizeAspectFill);
        require(
            layer.contentBounds({100, 100}, 2) == ipr::Rect(10, -70, 200, 200),
            "aspect fill preserves overflow"
        );
        layer.setContentGravity(ipr::ContentGravity::BottomRight);
        require(
            layer.contentBounds({100, 100}, 2) == ipr::Rect(160, 30, 50, 50),
            "intrinsic pixel size is converted to points"
        );
        {
            ipr::Layer image;
            image.setBounds({0, 0, 338, 120});
            require(image.contentTransform() == ipr::AffineTransform{}, "identity initial content transform");
            const ipr::AffineTransform fill{
                0.79585798816568065, 0, 0, 0.83888888888888913, 34.666666666666664, 9.6666666666666661
            };
            require(
                image.setContentTransform(fill) && !image.setContentTransform(fill),
                "content transform change"
            );
            const auto placed = image.contentBounds({807, 302}, 3);
            require(
                std::abs(placed.origin.x - 104.0 / 3) < 1e-9 && std::abs(placed.origin.y - 29.0 / 3) < 1e-9 &&
                    std::abs(placed.size.width - 269) < 1e-9 &&
                    std::abs(placed.size.height - 302.0 / 3) < 1e-9,
                "the contents transform maps the rectangle the gravity placed"
            );
            // The gravity places 100 x 100 points in the middle of the bounds first.
            image.setContentGravity(ipr::ContentGravity::Center);
            require(
                image.contentBounds({300, 300}, 3) ==
                    ipr::Rect(fill.a * 119 + fill.tx, fill.d * 10 + fill.ty, fill.a * 100, fill.d * 100),
                "gravity runs before the content transform"
            );
            require(
                !image.setContentTransform({1, 0.5, 0, 1, 0, 0}) &&
                    !image.setContentTransform({-1, 0, 0, 1, 0, 0}) && image.contentTransform() == fill,
                "rotating, shearing and mirroring transforms are rejected"
            );
        }
        {
            ipr::Layer flipped;
            flipped.setBounds({10, -20, 200, 100});
            flipped.setPosition({70, 90});
            flipped.setAnchorPoint({0.25, 0.75});
            flipped.setTransform({2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 1, 0, 5, 7, 0, 1});
            require(
                !flipped.flipsHorizontalAxis() && flipped.geometryTransform() == flipped.transform(),
                "an unflipped layer's geometry transform is its transform"
            );
            unsigned flips = 0;
            flipped.setChangeHandler([&](ipr::LayerChange change) {
                flips += change == ipr::LayerChange::Composition;
            });
            require(
                flipped.setFlipsHorizontalAxis(true) && !flipped.setFlipsHorizontalAxis(true) && flips == 1,
                "the flip requests composition invalidation once"
            );
            const auto place = [&](const ipr::Transform3D &t, ipr::Point p) {
                const auto a = flipped.anchor();
                const double x = p.x - a.x;
                const double y = p.y - a.y;
                return ipr::Point{
                    x * t.m11 + y * t.m21 + t.m41 + flipped.position().x,
                    x * t.m12 + y * t.m22 + t.m42 + flipped.position().y
                };
            };
            for (const auto p : {ipr::Point{10, -20}, ipr::Point{47, 13}, ipr::Point{210, 80}}) {
                const auto actual = place(flipped.geometryTransform(), p);
                const auto expected = place(flipped.transform(), {2 * 10 + 200 - p.x, p.y});
                require(
                    std::abs(actual.x - expected.x) < 1e-9 && std::abs(actual.y - expected.y) < 1e-9,
                    "the flip mirrors the own space across the middle of the bounds before the transform"
                );
            }
        }
        const auto anchor = layer.anchorPoint();
        bool rejected = false;
        try {
            layer.setAnchorPoint({std::numeric_limits<double>::infinity(), 0});
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        require(rejected && layer.anchorPoint() == anchor, "invalid anchor leaves state unchanged");
        for (size_t index = 0; index < 16; ++index) {
            auto entries = layer.transform().values();
            entries[index] = std::numeric_limits<double>::quiet_NaN();
            const auto transform = ipr::Transform3D::fromValues(entries);
            rejected = false;
            try {
                layer.setTransform(transform);
            } catch (const std::invalid_argument &) {
                rejected = true;
            }
            require(
                rejected && layer.transform() == ipr::Transform3D{},
                "every transform component is validated before mutation"
            );
        }
        const auto previousChanges = changes;
        require(!layer.setOpacity(1) && changes == previousChanges, "unchanged setters do not notify");
        layer.setOpacity(0.5);
        require(
            changes == previousChanges + 1 && lastChange == ipr::LayerChange::Composition,
            "opacity requests composition invalidation"
        );
        layer.setBounds({0, 0, 20, 30});
        require(
            changes == previousChanges + 2 && lastChange == ipr::LayerChange::Layout,
            "bounds request layout invalidation"
        );
        auto root = std::make_shared<ipr::Layer>();
        auto left = std::make_shared<ipr::Layer>();
        auto right = std::make_shared<ipr::Layer>();
        auto child = std::make_shared<ipr::Layer>();
        root->addSublayer(left);
        root->addSublayer(right);
        left->addSublayer(child);
        require(
            child->superlayer() == left.get() && child->isDescendantOfLayer(root.get()), "C++ owns ancestry"
        );
        const auto rootRevision = root->rasterRevision();
        const auto childRevision = child->rasterRevision();
        child->setOpacity(0.5);
        require(
            root->rasterRevision() == rootRevision + 1 && child->rasterRevision() == childRevision,
            "opacity only invalidates ancestors without any bridge"
        );
        child->setPosition({1, 2});
        require(
            root->rasterRevision() == rootRevision + 2 && child->rasterRevision() == childRevision,
            "a move invalidates the ancestors, not the layer's own raster"
        );
        child->setAnchorPoint({0.25, 0.75});
        require(
            root->rasterRevision() == rootRevision + 3 && child->rasterRevision() == childRevision,
            "an anchor change moves the layer too"
        );
        child->setBounds({0, 0, 10, 12});
        require(
            root->rasterRevision() == rootRevision + 4 && child->rasterRevision() == childRevision + 1,
            "a bounds change invalidates the complete C++ ancestry"
        );
        right->addSublayer(child);
        require(
            left->sublayers().empty() && right->sublayers().front() == child, "reparent removes old ownership"
        );
        root->addSublayer(left);
        require(
            root->sublayers().front() == right && root->sublayers().back() == left,
            "adding an existing child moves it to the end"
        );
        rejected = false;
        try {
            child->addSublayer(root);
        } catch (const std::invalid_argument &) {
            rejected = true;
        }
        require(
            rejected && root->superlayer() == nullptr && child->superlayer() == right.get(),
            "cycle rejection leaves hierarchy intact"
        );
        std::weak_ptr<ipr::Layer> released = child;
        child.reset();
        require(!released.expired(), "parent owns child strongly");
        auto detached = released.lock();
        detached->removeFromSuperlayer();
        require(
            detached->superlayer() == nullptr && right->sublayers().empty(),
            "detaching clears both directions"
        );
        detached.reset();
        require(released.expired(), "detached child is released");
        root.reset();
        require(
            left->superlayer() == nullptr && right->superlayer() == nullptr,
            "parent destruction clears surviving children's parent pointers"
        );
        auto fieldParent = std::make_shared<ipr::Layer>();
        auto field = std::make_shared<ipr::SDFLayer>();
        fieldParent->addSublayer(field);
        require(
            field->smoothness() == 0 && field->gaussianRadius() == 0 && field->effectOffset() == 0 &&
                std::holds_alternative<ipr::SDFVisualizationEffect>(field->effect()),
            "field defaults"
        );
        auto fieldRevision = fieldParent->rasterRevision();
        require(!field->setSmoothness(0), "unchanged field parameters do not invalidate");
        require(
            fieldParent->rasterRevision() == fieldRevision, "unchanged field preserves ancestor revision"
        );
        field->setEffect(ipr::SDFOutputEffect{});
        field->setSmoothness(7);
        require(
            fieldParent->rasterRevision() > fieldRevision,
            "field changes invalidate ancestors without a bridge"
        );
        field.reset();
        auto retainedField = std::dynamic_pointer_cast<ipr::SDFLayer>(fieldParent->sublayers().front());
        require(
            retainedField && retainedField->smoothness() == 7 &&
                std::holds_alternative<ipr::SDFOutputEffect>(retainedField->effect()),
            "C++ tree retains field identity and parameters"
        );
        auto element = std::make_shared<ipr::SDFElementLayer>();
        element->setFrame({2, 4, 10, 6});
        retainedField->addSublayer(element);
        require(
            element->operation() == ipr::SDFElementOperation::Union && element->gradientOvalization() == 0,
            "element defaults"
        );
        const auto elementRevision = fieldParent->rasterRevision();
        element->setCornerRadius(3);
        require(
            fieldParent->rasterRevision() > elementRevision,
            "an element's shape change invalidates the C++ tree"
        );
        const auto shapeRevision = fieldParent->rasterRevision();
        require(!element->setCornerRadius(3), "the same corner radius does not invalidate");
        require(
            !element->setOperation(ipr::SDFElementOperation::Union), "the same operation does not invalidate"
        );
        require(
            fieldParent->rasterRevision() == shapeRevision,
            "unchanged elements preserve the ancestor revision"
        );
        element->setOperation(ipr::SDFElementOperation::Subtraction);
        require(
            fieldParent->rasterRevision() > shapeRevision,
            "an element's operation change invalidates the C++ tree"
        );
        {
            // A portal forwards its source's changes with the changed layer and kind preserved, and
            // still invalidates its own raster chain, even when the source is outside the tree.
            struct Received {
                ipr::Layer *layer;
                ipr::LayerChange change;
            };

            std::vector<Received> received;
            auto root = std::make_shared<ipr::Layer>();
            root->addRenderingObserver(&received, [&received](ipr::Layer &changed, ipr::LayerChange change) {
                received.push_back({&changed, change});
            });
            auto group = std::make_shared<ipr::Layer>();
            root->addSublayer(group);
            auto portal = std::make_shared<ipr::PortalLayer>();
            group->addSublayer(portal);
            auto source = std::make_shared<ipr::Layer>();
            auto content = std::make_shared<ipr::LayerContent>();
            source->setContent(content);
            received.clear();
            portal->setSourceLayer(source);
            bool attachment = false;
            for (const auto &entry : received) {
                attachment |= entry.layer == portal.get() && entry.change == ipr::LayerChange::Attachment;
            }
            require(attachment, "replacing a portal source reports an attachment on the portal");
            received.clear();
            const auto rootRevision = root->rasterRevision();
            const auto groupRevision = group->rasterRevision();
            const auto portalRevision = portal->rasterRevision();
            content->didChange();
            bool forwarded = false;
            for (const auto &entry : received) {
                forwarded |= entry.layer == source.get() && entry.change == ipr::LayerChange::Content;
            }
            require(forwarded, "the root observer receives the external source's content change");
            require(received.size() == 1, "a source change reaches the root observer exactly once");
            require(
                portal->rasterRevision() > portalRevision, "a source change invalidates the portal raster"
            );
            require(
                group->rasterRevision() > groupRevision && root->rasterRevision() > rootRevision,
                "a source change invalidates the portal's ancestors"
            );
            received.clear();
            portal->setPosition({3, 4});
            bool spurious = false;
            for (const auto &entry : received) {
                spurious |= entry.layer == source.get() || entry.change == ipr::LayerChange::Attachment;
            }
            require(!spurious, "portal geometry changes neither touch the source nor report an attachment");
            // The source's destructor forwards `Hierarchy`; observers must be able to run without
            // taking ownership of the dying layer.
            received.clear();
            bool ownable = true;
            root->addRenderingObserver(&ownable, [&ownable](ipr::Layer &changed, ipr::LayerChange change) {
                if (change == ipr::LayerChange::Hierarchy) {
                    ownable = changed.weak_from_this().lock() != nullptr;
                }
            });
            std::weak_ptr<ipr::Layer> weakSource = source;
            source.reset();
            require(weakSource.expired(), "the portal does not retain its source");
            bool destruction = false;
            for (const auto &entry : received) {
                destruction |= entry.change == ipr::LayerChange::Hierarchy;
            }
            require(
                destruction && !ownable, "source destruction reaches the root observer without ownership"
            );
            require(portal->sourceLayer() == nullptr, "a destroyed source leaves the portal empty");
            portal->setPosition({5, 6});
        }
        {
            const ipr::Transform3D identity;
            require(
                identity == ipr::Transform3D::identity && identity.isIdentity() && identity.isAffine() && identity.isFinite(),
                "default Transform3D is the finite affine identity"
            );
            const ipr::Transform3D numbered{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
            require(
                numbered.m11 == 1 && numbered.m12 == 2 && numbered.m13 == 3 && numbered.m14 == 4 &&
                    numbered.m21 == 5 && numbered.m22 == 6 && numbered.m23 == 7 && numbered.m24 == 8 &&
                    numbered.m31 == 9 && numbered.m32 == 10 && numbered.m33 == 11 && numbered.m34 == 12 &&
                    numbered.m41 == 13 && numbered.m42 == 14 && numbered.m43 == 15 && numbered.m44 == 16,
                "aggregate initialization populates m11 through m44 in row-major order"
            );
            require(
                ipr::Transform3D::fromValues(numbered.values()) == numbered,
                "values and fromValues round-trip component order"
            );

            const ipr::AffineTransform affine{1.25, -0.5, 0.75, 2.0, 14.0, -9.0};
            const auto lifted = ipr::Transform3D::affine(affine);
            require(
                lifted.isAffine() && lifted.affineTransform() == affine,
                "2D affine transforms round-trip through Transform3D"
            );
            for (size_t index = 0; index < 16; ++index) {
                auto entries = ipr::Transform3D::identity.values();
                entries[index] += 1.0;
                const bool affineEntry = index == 0 || index == 1 || index == 4 || index == 5 || index == 12 || index == 13;
                require(
                    ipr::Transform3D::fromValues(entries).isAffine() == affineEntry,
                    "isAffine accepts only the six 2D affine entries"
                );
            }

            require(
                ipr::Transform3D::rotation(0.8, 0, 0, 0) == ipr::Transform3D::identity,
                "zero-length rotation axis yields identity"
            );
            ipr::Transform3D perspective;
            perspective.m34 = -1.0 / 240.0;
            require(perspective.rotated(0.8, 0, 0, 0) == perspective, "rotating about zero axis preserves receiver");

            const auto combined = perspective.translated(12, -7, 3).scaled(1.5, 0.75, 2.0).rotated(0.6, 1, -2, 3);
            const auto inverse = combined.inverted();
            const auto product = combined.concatenated(inverse).values();
            const auto expectedIdentity = ipr::Transform3D::identity.values();
            for (size_t index = 0; index < 16; ++index) {
                require(
                    std::abs(product[index] - expectedIdentity[index]) < 1e-11,
                    "inverted projective transform multiplies back to identity"
                );
            }

            const auto singular = ipr::Transform3D::scale(1, 0, 1);
            require(singular.inverted() == singular, "singular transform inversion returns original transform");

            #if defined(__APPLE__)
            const simd_double4x4 doubleMatrix = simd_matrix(
                simd_make_double4(1, 2, 3, 4),
                simd_make_double4(5, 6, 7, 8),
                simd_make_double4(9, 10, 11, 12),
                simd_make_double4(13, 14, 15, 16)
            );
            const ipr::Transform3D fromDouble(doubleMatrix);
            require(fromDouble == numbered, "simd_double4x4 columns map to Transform3D rows");
            require(simd_equal(fromDouble.double4x4(), doubleMatrix), "double4x4 round-trips Transform3D");

            const simd_float4x4 floatMatrix = simd_matrix(
                simd_make_float4(1, 2, 3, 4),
                simd_make_float4(5, 6, 7, 8),
                simd_make_float4(9, 10, 11, 12),
                simd_make_float4(13, 14, 15, 16)
            );
            const ipr::Transform3D fromFloat(floatMatrix);
            require(fromFloat == numbered, "simd_float4x4 columns map to Transform3D rows");
            require(simd_equal(fromFloat.float4x4(), floatMatrix), "float4x4 round-trips exact Transform3D components");
            #endif
        }
        std::cout << "Layer tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
