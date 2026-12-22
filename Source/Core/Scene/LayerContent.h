//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Layer.h"
#include "Rendering/RenderState.h"
#include <algorithm>

namespace ipr {
inline constexpr Size emptyContentSize = {-1, -1};
/// The raster edge, in pixels, of content that is one color over its bounds (ShapeLayer::uniformFillColor).
inline constexpr double uniformFillRasterSize = 4;
class LayerContent {
public:
    LayerContent() : renderID_(nextRenderID()) {}
    virtual ~LayerContent() = default;
    /// A process-unique identity; a copy keeps its content's.
    uint64_t renderID() const { return renderID_; }
    /// Advances on every `didChange()`.
    uint64_t revision() const { return revision_; }
    /// A copy of the content with its render ID, attached to no layer: the render copy of the
    /// content or the frozen copy of its state. Null, the default, when the content cannot be
    /// copied; such content never reaches a render thread.
    virtual std::shared_ptr<LayerContent> makeCopy() const { return nullptr; }
    /// Copies the state of `source`, a copy of this type, without reporting a change.
    virtual void copyParameters(const LayerContent &source) {}
    /// Called on the owning thread for a frozen copy bound for a render thread: replaces every input
    /// that must be read on the owning thread with what it produces. False when that fails; the
    /// content is then not drawn there.
    virtual bool resolveOwningThreadInputs() { return true; }
    virtual Size contentSize(double scale) { return emptyContentSize; }
    virtual Size rasterSize(double scale) { return contentSize(scale); }
    virtual bool isImageContent() const { return false; }
    virtual bool requiresHighPrecisionTexture() const { return false; }
    /// The outcome of the last preparation by a renderer; `Ready` until one fails or finds nothing.
    virtual RenderState preparationState() const { return preparationState_; }
    void setPreparationState(RenderState state) { preparationState_ = state; }
    void setChangeHandler(std::function<void(bool)> handler) { changeObservers_.set(this, std::move(handler)); }
    void addChangeObserver(const void *owner, std::function<void(bool)> handler) { changeObservers_.set(owner, std::move(handler)); }
    void removeChangeObserver(const void *owner) { changeObservers_.remove(owner); }
    void addLayer(const std::shared_ptr<Layer> &layer) {
        removeLayer(layer.get());
        layers_.push_back(layer);
    }
    void removeLayer(const Layer *layer) {
        std::erase_if(layers_, [layer](const auto &value) {
            auto owner = value.lock();
            return !owner || owner.get() == layer;
        });
    }
    void didChange(bool layoutOnly = false) {
        revision_ += 1;
        const auto layers = layers_;
        for (const auto &value : layers) {
            if (auto layer = value.lock()) {
                if (layoutOnly) {
                    layer->setNeedsRedraw();
                } else {
                    layer->setNeedsContentUpdate();
                }
            }
        }
        changeObservers_.notify(layoutOnly);
    }
protected:
    /// A render copy made from a commit rather than copied: it keeps the model's identity.
    explicit LayerContent(uint64_t renderID) : renderID_(renderID) {}
    /// Copies only the identity: a copy is attached to no layer, has no observers, and its
    /// preparation state is the renderer's.
    LayerContent(const LayerContent &other) : renderID_(other.renderID_) {}
    LayerContent &operator=(const LayerContent &) { return *this; }
private:
    uint64_t renderID_;
    uint64_t revision_ = 0;
    std::vector<std::weak_ptr<Layer>> layers_;
    ChangeObservers<bool> changeObservers_;
    RenderState preparationState_ = RenderState::Ready;
};
std::shared_ptr<LayerContent> contentForLayer(const std::shared_ptr<Layer> &layer);
} // namespace ipr
