//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Layer.h"
#include <algorithm>
#include "Rendering/ContentEncoding.h"

namespace ipr {

class Filter {
public:
    Filter() : renderID_(nextRenderID()) {}
    virtual ~Filter() = default;
    /// A process-unique identity; a copy keeps its filter's.
    uint64_t renderID() const { return renderID_; }
    /// A copy of the filter's parameters with its render ID, attached to no layer: the render
    /// copy of the filter or the frozen copy of its state. Null, the default, when the filter
    /// cannot be copied; such a filter never reaches a render thread.
    virtual std::shared_ptr<Filter> makeCopy() const { return nullptr; }
    /// Copies the parameters of `source`, a copy of this type, without reporting a change.
    virtual void copyParameters(const Filter &source) {}
    /// Snapshots any owning-thread-only inputs so the filter copy can render off the owning thread.
    virtual bool resolveOwningThreadInputs() { return true; }
    /// The layers the filter reads, one slot each whether or not it is set, in a fixed order.
    /// Commits freeze them by render ID.
    virtual std::vector<std::shared_ptr<Layer>> referencedLayers() const { return {}; }
    virtual void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) {}
    virtual std::vector<std::shared_ptr<Layer>> sourceLayers() const { return {}; }
    /// Whether the output at a pixel depends only on the input and the sources at that pixel, with
    /// no distance or extent in layer points: the filter is then exact on any pixel grid, so a
    /// backdrop running it keeps the target's grid under an axis-aligned scale.
    virtual bool evaluatesPerPixel() const { return false; }
    /// Whether the filter is exact on a raster in the target's pixel grid under an axis-aligned
    /// scale, converting its distances in layer points to pixels along each axis by the context
    /// mapping's scale: every per-pixel filter, and the filters
    /// that implement the conversion.
    virtual bool carriesAxisScale() const { return evaluatesPerPixel();
    }

    /// Whether the output depends on where the filter's drawable lies on the target's pixel grid,
    /// beyond its subpixel phase (for example, `VariableBlurFilter` aligns its mip chain to the target
    /// grid). A cached raster holding such a filter is reused only at the placement it was rendered at.
    virtual bool readsTargetPixelGrid() const {
        return false;
    }
    virtual double inputMargin() const { return 0; }
    virtual Rect outputBounds(Rect bounds) const { return bounds; }
    virtual double regionOfInterestOutset() const {
        const Rect probe{0, 0, 1, 1};
        const Rect grown = outputBounds(probe);
        const double minimumX = std::min(grown.origin.x, grown.origin.x + grown.size.width);
        const double minimumY = std::min(grown.origin.y, grown.origin.y + grown.size.height);
        const double maximumX = std::max(grown.origin.x, grown.origin.x + grown.size.width);
        const double maximumY = std::max(grown.origin.y, grown.origin.y + grown.size.height);
        const double growth = std::max({0.0, -minimumX, -minimumY, maximumX - 1, maximumY - 1});
        return std::max(0.0, inputMargin()) + growth;
    }
    virtual bool generatesPixelsWithoutInput() const { return true; }
    /// The reuse contract. Opting in states that the filter's output is a function of its input
    /// pixels, the results of its declared `sourceLayers()` exactly as they are handed to the
    /// pass (pixels, placement, opacity, compositing mode, state) and model state whose every
    /// change calls `didChange()`; it reads nothing else: no time, no undeclared texture, no
    /// uninitialized memory. The raster cache keeps the result of an opted-in filter keyed on
    /// its layer's revision, and the backdrop result cache replays a backdrop group whose filters,
    /// and every filter it depends on, opt in. The default keeps a filter out of both.
    virtual bool allowsRasterCaching() const { return false; }
    /// Opt in only when execution has no side effects beyond the declared input/output.
    /// External filters retain declaration order unless their model explicitly opts in.
    virtual bool allowsDeferredReordering() const { return false; }
    /// Whether the filter currently returns every color input unchanged. Renderers skip it, and a
    /// layer whose filters are all identities needs no offscreen group for them. Only pointwise
    /// filters that read no source and produce color opt in, while their parameters make them
    /// exact identities.
    virtual bool isIdentity() const { return false; }
    void setChangeHandler(std::function<void()> handler) { changeObservers_.set(this, std::move(handler)); }
    void addChangeObserver(const void *owner, std::function<void()> handler) { changeObservers_.set(owner, std::move(handler)); }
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
    /// Advances on every `didChange()`: two equal revisions of one filter have equal parameters.
    uint64_t revision() const { return revision_; }
    void didChange() {
        revision_ += 1;
        const auto layers = layers_;
        for (const auto &value : layers) {
            if (auto layer = value.lock()) {
                layer->setNeedsRedraw();
            }
        }
        changeObservers_.notify();
    }
protected:
    /// Copies only the identity: a copy is attached to no layer and has no observers.
    Filter(const Filter &other) : renderID_(other.renderID_) {}
    Filter &operator=(const Filter &) { return *this; }
    /// Stores `value` in `slot` and reports the change; returns whether the value changed.
    template <typename T, typename U>
    bool assign(T &slot, U &&value) {
        if (slot == value) {
            return false;
        }
        slot = std::forward<U>(value);
        didChange();
        return true;
    }
    /// The layer in slot `index` of `layers`, as `Model`; null when the slot is absent.
    template <typename Model>
    static std::shared_ptr<Model> referencedLayer(const std::vector<std::shared_ptr<Layer>> &layers, size_t index) {
        return index < layers.size() ? std::dynamic_pointer_cast<Model>(layers[index]) : nullptr;
    }
private:
    uint64_t renderID_;
    std::vector<std::weak_ptr<Layer>> layers_;
    ChangeObservers<> changeObservers_;
    uint64_t revision_ = 0;
};

} // namespace ipr
