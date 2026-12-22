//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/Layer.h"
#include "Scene/Filter.h"
#include "Scene/LayerContent.h"
#include "Scene/MeshTransform.h"
#include "Scene/ShapeContent.h"
#include "Scene/ShapeLayer.h"
#include "Path/Path.h"
#include "Diagnostics/Diagnostics.h"
#include <atomic>
#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <cstring>

namespace ipr {

namespace {

std::atomic<uint64_t> renderIDCounter{1};

} // namespace

uint64_t nextRenderID() {
    return renderIDCounter.fetch_add(1, std::memory_order_relaxed);
}

Layer::Layer() : renderID_(nextRenderID()) {}

Layer::Layer(RenderCopy copy) : renderID_(copy.renderID) {}

void Layer::setName(std::optional<std::string> name) {
    if (name_ == name) {
        return;
    }
    name_ = std::move(name);
    ++commitRevision_;
}

std::shared_ptr<Layer> Layer::makeRenderCopy() const {
    return std::shared_ptr<Layer>(new Layer(RenderCopy{renderID_}));
}

void Layer::copyRenderState(const Layer &source) {
    setName(source.name_);
    setBounds(source.bounds_);
    setPosition(source.position_);
    setAnchorPoint(source.anchorPoint_);
    setTransform(source.transform_);
    setFlipsHorizontalAxis(source.flipsHorizontalAxis_);
    setCompositesInParent(source.compositesInParent_);
    setCompositingMode(source.compositingMode_);
    setIsolatesCompositing(source.isolatesCompositing_);
    setAllowsGroupBlending(source.allowsGroupBlending_);
    setOpacity(source.opacity_);
    setShadowOpacity(source.shadowOpacity_);
    setShadowColor(source.shadowColor_);
    setShadowOffset(source.shadowOffset_);
    setShadowRadius(source.shadowRadius_);
    setShadowPath(source.shadowPath_);
    setShadowPathIsBounds(source.shadowPathIsBounds_);
    setInvertsShadow(source.invertsShadow_);
    setPunchoutShadow(source.punchoutShadow_);
    setContentsScale(source.contentsScale_);
    if (source.hasExplicitCornerRadii_) {
        setCornerRadii(source.cornerRadii_);
    } else {
        setCornerRadius(source.cornerRadius());
    }
    setCornerCurve(source.cornerCurve_);
    setClipToBounds(source.clipToBounds_);
    setContentGravity(source.contentGravity_);
    if (contentTransform_ != source.contentTransform_) {
        setContentTransform(source.contentTransform_);
    }
    setMinificationFilter(source.minificationFilter_);
    setAllowsEdgeAntialiasing(source.allowsEdgeAntialiasing_);
    setEdgeAntialiasingMask(source.edgeAntialiasingMask_);
    setMagnificationFilter(source.magnificationFilter_);
    setMeshTransform(source.meshTransform_);
    setInvertsMask(source.invertsMask_);
    setBackgroundColor(source.backgroundColor_);
}

Layer::~Layer() {
    propertyMatches_.clear();
    renderingObservers_.notify(*this, LayerChange::Hierarchy);
    for (const auto &child : sublayers_) {
        child->superlayer_ = nullptr;
    }
    if (backgroundLayer_) {
        backgroundLayer_->superlayer_ = nullptr;
    }
    if (mask_) {
        mask_->superlayer_ = nullptr;
    }
}

bool Layer::setBackgroundColor(Color color) {
    if (backgroundColor_ == color) {
        return false;
    }
    backgroundColor_ = color;
    // The background layer reports the change, and it is not a sublayer a commit walks.
    ++commitRevision_;
    if (backgroundLayer_) {
        static_cast<ShapeLayer &>(*backgroundLayer_).setFillColor(color);
        return true;
    }
    if (color.alpha <= 0) {
        return true;
    }
    // A clear background draws nothing, so the shape is made for the first visible color and
    // kept: a later clear color leaves it without content, which costs no raster or draw.
    auto shape = std::make_shared<ShapeLayer>();
    shape->initializeIntrinsicContent(std::make_shared<ShapeContent>(shape));
    shape->setName("background");
    shape->setFillColor(color);
    // Round the background color with the layer's corners regardless of clipToBounds.
    shape->setClipToBounds(true);
    shape->setPropertyMatch(shared_from_this(), LayerProperty::CornerRadii | LayerProperty::CornerCurve);
    shape->superlayer_ = this;
    backgroundLayer_ = shape;
    updateBackgroundLayerGeometry();
    didChange(LayerChange::Hierarchy);
    shape->notifyChange(LayerChange::Attachment);
    return true;
}

void Layer::updateBackgroundLayerGeometry() {
    auto &shape = static_cast<ShapeLayer &>(*backgroundLayer_);
    // The background covers the bounds wherever their origin is; a new origin moves it without
    // changing its shape, so only a new size replaces the path (which invalidates the content).
    const bool resized = !shape.pathData() || shape.bounds().size != bounds_.size;
    shape.setFrame(bounds_);
    if (resized) {
        shape.setPath(Path::rectangle({0, 0, bounds_.size.width, bounds_.size.height}).data());
    }
}

void Layer::setContent(std::shared_ptr<LayerContent> content) {
    if (hasIntrinsicContent()) {
        if (content && content != content_) {
            throw std::invalid_argument("this layer provides its own content");
        }
        return;
    }
    if (content_ == content) {
        return;
    }
    if (content_) {
        content_->removeLayer(this);
    }
    content_ = std::move(content);
    if (content_) {
        content_->addLayer(shared_from_this());
    }
    setNeedsContentUpdate();
    setNeedsRedraw();
}

void Layer::initializeIntrinsicContent(std::shared_ptr<LayerContent> content) {
    if (!hasIntrinsicContent() || content_) {
        throw std::logic_error("intrinsic content may only be initialized once");
    }
    content_ = std::move(content);
    if (content_) {
        content_->addLayer(shared_from_this());
    }
}

void Layer::setFilters(std::vector<std::shared_ptr<Filter>> filters) {
    for (const auto &filter : filters_) {
        filter->removeLayer(this);
    }
    filters_ = std::move(filters);
    for (const auto &filter : filters_) {
        filter->addLayer(shared_from_this());
    }
    didChange(LayerChange::Filters);
}

void Layer::invalidateRaster() {
    ++localRevision_;
    for (Layer *layer = this; layer; layer = layer->superlayer_) {
        ++layer->rasterRevision_;
    }
}

void Layer::didChange(LayerChange change, LayerProperty property) {
    const auto lifetime = weak_from_this().lock();
    // A layer's raster is drawn in its own bounds: moving it changes where the parent draws it,
    // not its pixels. The parent's raster contains it at the new place.
    const bool moves = property == LayerProperty::Position || property == LayerProperty::AnchorPoint;
    if (change == LayerChange::Composition || moves) {
        // The parent's raster contains this layer; the parent's own content does not.
        for (Layer *layer = superlayer_; layer; layer = layer->superlayer_) {
            ++layer->rasterRevision_;
        }
    } else {
        invalidateRaster();
    }
    if (property != LayerProperty::None) {
        propertyObservers_.notify(property);
    }
    notifyChange(change);
}

void Layer::retainAncestors(RetainedAncestors &ancestors) const {
    for (Layer *ancestor = superlayer_; ancestor; ancestor = ancestor->superlayer_) {
        Ancestor entry{ancestor, ancestor->weak_from_this().lock()};
        if (ancestors.inlineCount < RetainedAncestors::kInline) {
            ancestors.inlineStorage[ancestors.inlineCount++] = std::move(entry);
        } else {
            ancestors.overflow.push_back(std::move(entry));
        }
    }
}

void Layer::notifyRenderingObservers(Layer &changed, LayerChange change, const RetainedAncestors &ancestors) {
    if (!renderingObservers_.empty()) {
        renderingObservers_.notify(changed, change);
    }
    ancestors.forEach([&](const Ancestor &ancestor) {
        if (!ancestor.layer->renderingObservers_.empty()) {
            ancestor.layer->renderingObservers_.notify(changed, change);
        }
    });
}

void Layer::forwardChange(Layer &changed, LayerChange change, bool notifiesChangeObservers) {
    const auto lifetime = weak_from_this().lock();
    RetainedAncestors ancestors;
    retainAncestors(ancestors);
    notifyRenderingObservers(changed, change, ancestors);
    if (!notifiesChangeObservers) {
        return;
    }
    if (!changeObservers_.empty()) {
        changeObservers_.notify(LayerChange::Layout);
    } else {
        bool delivered = false;
        ancestors.forEach([&](const Ancestor &ancestor) {
            if (!delivered && !ancestor.layer->changeObservers_.empty()) {
                ancestor.layer->changeObservers_.notify(LayerChange::Layout);
                delivered = true;
            }
        });
    }
}

void Layer::notifyChange(LayerChange change) {
    const auto lifetime = weak_from_this().lock();
    ++commitRevision_;
    ++changeCounts_[static_cast<size_t>(change)];
    RetainedAncestors ancestors;
    retainAncestors(ancestors);
    notifyRenderingObservers(*this, change, ancestors);
    if (!changeObservers_.empty()) {
        changeObservers_.notify(change);
    } else {
        bool delivered = false;
        ancestors.forEach([&](const Ancestor &ancestor) {
            if (!delivered && !ancestor.layer->changeObservers_.empty()) {
                ancestor.layer->changeObservers_.notify(LayerChange::Layout);
                delivered = true;
            }
        });
    }
}

void Layer::setNeedsContentUpdate() {
    didChange(LayerChange::Content);
}

void Layer::setNeedsRedraw() {
    didChange(LayerChange::Layout);
}

void Layer::repeatChange(LayerChange change) {
    // An attachment changes nothing the layer draws; it is only reported.
    if (change == LayerChange::Attachment) {
        notifyChange(change);
    } else {
        didChange(change);
    }
}

bool Layer::isDescendantOfLayer(const Layer *layer) const {
    for (const Layer *current = this; current; current = current->superlayer_) {
        if (current == layer) {
            return true;
        }
    }
    return false;
}

void Layer::addSublayer(std::shared_ptr<Layer> sublayer) {
    insertSublayer(std::move(sublayer), SIZE_MAX);
}

void Layer::insertSublayer(std::shared_ptr<Layer> sublayer, size_t index) {
    if (!sublayer || isDescendantOfLayer(sublayer.get())) {
        throw std::invalid_argument("cannot add a layer to its own subtree");
    }
    if (sublayer->superlayer_ && sublayer->superlayer_->backgroundLayer_ == sublayer) {
        throw std::invalid_argument("a background layer belongs to its layer");
    }
    // Reserve before detaching so allocation failure cannot leave a partially moved subtree.
    sublayers_.reserve(sublayers_.size() + 1);
    Layer *previousParent = sublayer->superlayer_;
    const auto retainedParent = previousParent ? previousParent->weak_from_this().lock() : nullptr;
    if (previousParent) {
        previousParent->detachChild(*sublayer);
    }
    sublayer->superlayer_ = this;
    sublayers_.insert(
        sublayers_.begin() + static_cast<std::ptrdiff_t>(std::min(index, sublayers_.size())), sublayer
    );
    // The new bridge retains child wrappers before the old bridge releases them.
    didChange(LayerChange::Hierarchy);
    if (previousParent && previousParent != this) {
        previousParent->didChange(LayerChange::Hierarchy);
    }
    sublayer->notifyChange(LayerChange::Attachment);
}

void Layer::removeFromSuperlayer() {
    if (!superlayer_) {
        return;
    }
    Layer *parent = superlayer_;
    if (parent->backgroundLayer_.get() == this) {
        // The background layer stays with its layer.
        return;
    }
    // Keep this object alive when its parent held the last reference.
    const auto retained = weak_from_this().lock();
    // A mask leaves its layer's mask.
    parent->detachChild(*this);
    superlayer_ = nullptr;
    parent->didChange(LayerChange::Hierarchy);
}

void Layer::detachChild(Layer &child) {
    if (mask_.get() == &child) {
        mask_.reset();
        return;
    }
    const auto iterator = std::find_if(sublayers_.begin(), sublayers_.end(), [&child](const auto &sublayer) {
        return sublayer.get() == &child;
    });
    if (iterator != sublayers_.end()) {
        sublayers_.erase(iterator);
    }
}

bool Layer::setMask(std::shared_ptr<Layer> mask) {
    if (mask == mask_) {
        return false;
    }
    if (mask && isDescendantOfLayer(mask.get())) {
        throw std::invalid_argument("a layer cannot be masked by itself or by one of its ancestors");
    }
    if (mask && mask->superlayer_ && mask->superlayer_->backgroundLayer_ == mask) {
        throw std::invalid_argument("a background layer belongs to its layer");
    }
    Layer *previousParent = mask ? mask->superlayer_ : nullptr;
    const auto retainedParent = previousParent ? previousParent->weak_from_this().lock() : nullptr;
    if (previousParent) {
        previousParent->detachChild(*mask);
        mask->superlayer_ = nullptr;
    }
    const auto previous = std::move(mask_);
    if (previous) {
        previous->superlayer_ = nullptr;
    }
    mask_ = mask;
    if (mask_) {
        mask_->superlayer_ = this;
    }
    didChange(LayerChange::Hierarchy);
    if (previousParent && previousParent != this) {
        previousParent->didChange(LayerChange::Hierarchy);
    }
    if (mask_) {
        mask_->notifyChange(LayerChange::Attachment);
    }
    return true;
}

Layer *Layer::maskedLayer() const {
    return superlayer_ && superlayer_->mask_.get() == this ? superlayer_ : nullptr;
}

bool Layer::setInvertsMask(bool inverts) {
    // The combine changes, not the layer's own raster: a composition change.
    return assign(invertsMask_, inverts, LayerChange::Composition);
}

void Layer::setFrame(Rect frame) {
    if (transform_ != Transform3D()) {
        throw std::invalid_argument("frame can only be set with an identity transform");
    }
    setBounds({0, 0, frame.size.width, frame.size.height});
    setPosition(
        {frame.origin.x + frame.size.width * anchorPoint_.x,
         frame.origin.y + frame.size.height * anchorPoint_.y}
    );
}

bool Layer::setBounds(Rect bounds) {
    if (!assign(bounds_, bounds, LayerChange::Layout, LayerProperty::Bounds)) {
        return false;
    }
    if (backgroundLayer_) {
        updateBackgroundLayerGeometry();
    }
    return true;
}

bool Layer::setPosition(Point position) {
    return assign(position_, position, LayerChange::Layout, LayerProperty::Position);
}

bool Layer::setAnchorPoint(Point anchorPoint) {
    if (!std::isfinite(anchorPoint.x) || !std::isfinite(anchorPoint.y)) {
        throw std::invalid_argument("anchorPoint must be finite");
    }
    return assign(anchorPoint_, anchorPoint, LayerChange::Layout, LayerProperty::AnchorPoint);
}

bool Layer::setTransform(Transform3D transform) {
    if (!transform.isFinite()) {
        throw std::invalid_argument("transform must be finite");
    }
    return assign(transform_, transform, LayerChange::Composition, LayerProperty::Transform);
}

bool Layer::setFlipsHorizontalAxis(bool flips) {
    // Horizontal axis flip changes the frame transform, just as transform does.
    return assign(flipsHorizontalAxis_, flips, LayerChange::Composition, LayerProperty::Transform);
}

Transform3D Layer::geometryTransform() const {
    if (!flipsHorizontalAxis_) {
        return transform_;
    }
    return horizontallyFlippedTransform(transform_, bounds_.size.width, anchorPoint_.x);
}

Transform3D
Layer::horizontallyFlippedTransform(const Transform3D &transform, double boundsWidth, double anchorPointX) {
    const double shift = 2 * boundsWidth * (0.5 - anchorPointX);
    return {
        -transform.m11,
        -transform.m12,
        -transform.m13,
        -transform.m14,
        transform.m21,
        transform.m22,
        transform.m23,
        transform.m24,
        transform.m31,
        transform.m32,
        transform.m33,
        transform.m34,
        shift * transform.m11 + transform.m41,
        shift * transform.m12 + transform.m42,
        shift * transform.m13 + transform.m43,
        shift * transform.m14 + transform.m44
    };
}

bool Layer::setCompositingMode(CompositingMode mode) {
    if (mode != CompositingMode::SourceOver && mode != CompositingMode::DestinationOut &&
        mode != CompositingMode::DestinationIn && mode != CompositingMode::Multiply) {
        throw std::invalid_argument("invalid compositing mode");
    }
    return assign(compositingMode_, mode, LayerChange::Composition, LayerProperty::CompositingMode);
}

bool Layer::setIsolatesCompositing(bool isolates) {
    return assign(isolatesCompositing_, isolates, LayerChange::Layout, LayerProperty::IsolatesCompositing);
}

bool Layer::setAllowsGroupBlending(bool allows) {
    // Whether a sublayer's blend stays inside the layer changes the layer's own pixels, as isolation does.
    return assign(allowsGroupBlending_, allows, LayerChange::Layout);
}

bool Layer::setOpacity(double opacity) {
    return assign(opacity_, opacity, LayerChange::Composition, LayerProperty::Opacity);
}

bool Layer::setShadowOpacity(float opacity) {
    return assign(shadowOpacity_, opacity, LayerChange::Layout);
}

bool Layer::setShadowColor(std::optional<Color> color) {
    return assign(shadowColor_, std::move(color), LayerChange::Layout);
}

bool Layer::setShadowOffset(Point offset) {
    return assign(shadowOffset_, offset, LayerChange::Layout);
}

bool Layer::setShadowRadius(double radius) {
    return assign(shadowRadius_, radius, LayerChange::Layout);
}

bool Layer::setShadowPath(std::optional<path::Data> path) {
    if (shadowPath_.has_value() == path.has_value() &&
        (!path ||
         (shadowPath_->verbs == path->verbs && shadowPath_->points.size() == path->points.size() &&
          (path->points.empty() ||
           std::memcmp(
               shadowPath_->points.data(), path->points.data(), path->points.size() * sizeof(path::Vec2)
           ) == 0)))) {
        return false;
    }
    shadowPath_ = std::move(path);
    didChange(LayerChange::Layout);
    return true;
}

bool Layer::setShadowPathIsBounds(bool value) {
    return assign(shadowPathIsBounds_, value, LayerChange::Layout);
}

bool Layer::setInvertsShadow(bool value) {
    return assign(invertsShadow_, value, LayerChange::Layout);
}

bool Layer::setPunchoutShadow(bool value) {
    return assign(punchoutShadow_, value, LayerChange::Layout);
}

bool Layer::setContentsScale(double scale) {
    return assign(contentsScale_, scale, LayerChange::Layout);
}

bool Layer::setCornerRadii(CornerRadii radii) {
    if (!radii.isValid()) {
        throw std::invalid_argument("corner radii must be finite and nonnegative");
    }
    if (hasExplicitCornerRadii_ && cornerRadii_ == radii) {
        return false;
    }
    cornerRadii_ = radii;
    hasExplicitCornerRadii_ = true;
    didChange(LayerChange::Layout, LayerProperty::CornerRadii);
    return true;
}

bool Layer::setCornerRadius(double radius) {
    const CornerRadii radii{radius, radius, radius, radius};
    if (!radii.isValid()) {
        throw std::invalid_argument("corner radius must be finite and nonnegative");
    }
    if (!hasExplicitCornerRadii_ && cornerRadii_ == radii) {
        return false;
    }
    cornerRadii_ = radii;
    hasExplicitCornerRadii_ = false;
    didChange(LayerChange::Layout, LayerProperty::CornerRadii);
    return true;
}

bool Layer::setCornerCurve(CornerCurve curve) {
    if (curve != CornerCurve::Circular && curve != CornerCurve::Continuous) {
        throw std::invalid_argument("invalid corner curve");
    }
    return assign(cornerCurve_, curve, LayerChange::Layout, LayerProperty::CornerCurve);
}

bool Layer::setClipToBounds(bool clipToBounds) {
    return assign(clipToBounds_, clipToBounds, LayerChange::Layout, LayerProperty::ClipToBounds);
}

bool Layer::setContentGravity(ContentGravity contentGravity) {
    return assign(contentGravity_, contentGravity, LayerChange::Layout, LayerProperty::ContentGravity);
}

bool Layer::setContentTransform(AffineTransform transform) {
    const bool finite = std::isfinite(transform.a) && std::isfinite(transform.d) &&
                        std::isfinite(transform.tx) && std::isfinite(transform.ty);
    if (!finite || transform.b != 0 || transform.c != 0 || !(transform.a > 0) || !(transform.d > 0)) {
        IPR_REPORT_MISUSE(
            "Layer",
            static_cast<const void *>(this),
            " content transform must scale by positive factors and translate"
        );
        return false;
    }
    return assign(contentTransform_, transform, LayerChange::Layout);
}

bool Layer::setMinificationFilter(ContentFilter filter) {
    return assign(minificationFilter_, filter, LayerChange::Composition, LayerProperty::MinificationFilter);
}

bool Layer::setAllowsEdgeAntialiasing(bool allows) {
    return assign(allowsEdgeAntialiasing_, allows, LayerChange::Composition);
}

bool Layer::setEdgeAntialiasingMask(uint8_t mask) {
    return assign(
        edgeAntialiasingMask_, static_cast<uint8_t>(mask & EdgeAntialiasingAllEdges), LayerChange::Composition
    );
}

bool Layer::setMagnificationFilter(ContentFilter filter) {
    return assign(magnificationFilter_, filter, LayerChange::Composition, LayerProperty::MagnificationFilter);
}

bool Layer::setMeshTransform(std::shared_ptr<const MeshTransform> meshTransform) {
    // The mesh deforms the layer where its superlayer draws it, as a transform places it, so the
    // change is a composition change.
    return assign(meshTransform_, std::move(meshTransform), LayerChange::Composition, LayerProperty::MeshTransform);
}

Point Layer::anchor() const {
    return {
        bounds_.origin.x + bounds_.size.width * anchorPoint_.x,
        bounds_.origin.y + bounds_.size.height * anchorPoint_.y
    };
}

Point Layer::layoutOrigin() const {
    return {
        position_.x - bounds_.size.width * anchorPoint_.x - bounds_.origin.x,
        position_.y - bounds_.size.height * anchorPoint_.y - bounds_.origin.y
    };
}

static Rect gravityRect(Size containerSize, Size contentSize, ContentGravity gravity) {
    const double cw = containerSize.width;
    const double ch = containerSize.height;
    const double w = contentSize.width;
    const double h = contentSize.height;

    switch (gravity) {
        case ContentGravity::Resize:
            return Rect(0, 0, cw, ch);

        case ContentGravity::ResizeAspect: {
            if (w <= 0 || h <= 0 || cw <= 0 || ch <= 0) {
                return Rect(0, 0, cw, ch);
            }
            const double aspectRatio = w / h;
            const double containerAspectRatio = cw / ch;
            if (aspectRatio > containerAspectRatio) {
                // Content is wider than the container: fit to width, letterbox vertically.
                const double height = cw / aspectRatio;
                return Rect(0, (ch - height) / 2, cw, height);
            }
            // Content is taller than the container: fit to height, pillarbox horizontally.
            const double width = ch * aspectRatio;
            return Rect((cw - width) / 2, 0, width, ch);
        }

        case ContentGravity::ResizeAspectFill: {
            if (w <= 0 || h <= 0 || cw <= 0 || ch <= 0) {
                return Rect(0, 0, cw, ch);
            }
            const double aspectRatio = w / h;
            const double containerAspectRatio = cw / ch;
            if (aspectRatio > containerAspectRatio) {
                // Content is wider than the container: fill height, overflow horizontally.
                const double width = ch * aspectRatio;
                return Rect((cw - width) / 2, 0, width, ch);
            }
            // Content is taller than the container: fill width, overflow vertically.
            const double height = cw / aspectRatio;
            return Rect(0, (ch - height) / 2, cw, height);
        }

        case ContentGravity::Center:
            return Rect((cw - w) / 2, (ch - h) / 2, w, h);
        case ContentGravity::Top:
            return Rect((cw - w) / 2, 0, w, h);
        case ContentGravity::Bottom:
            return Rect((cw - w) / 2, ch - h, w, h);
        case ContentGravity::Left:
            return Rect(0, (ch - h) / 2, w, h);
        case ContentGravity::Right:
            return Rect(cw - w, (ch - h) / 2, w, h);
        case ContentGravity::TopLeft:
            return Rect(0, 0, w, h);
        case ContentGravity::TopRight:
            return Rect(cw - w, 0, w, h);
        case ContentGravity::BottomLeft:
            return Rect(0, ch - h, w, h);
        case ContentGravity::BottomRight:
            return Rect(cw - w, ch - h, w, h);
    }
    return Rect(0, 0, cw, ch);
}

Rect Layer::contentBounds(Size contentPixelSize, double renderScale) const {
    const Size logicalSize = {contentPixelSize.width / renderScale, contentPixelSize.height / renderScale};
    Rect rect = gravityRect(bounds_.size, logicalSize, contentGravity_);
    rect.origin.x += bounds_.origin.x;
    rect.origin.y += bounds_.origin.y;
    const auto &t = contentTransform_;
    return Rect(
        t.a * rect.origin.x + t.tx, t.d * rect.origin.y + t.ty, t.a * rect.size.width, t.d * rect.size.height
    );
}

} // namespace ipr
