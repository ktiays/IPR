//
//  Created by ktiays on 2026/9/18.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Layer.h"

namespace ipr {

class PortalLayer : public Layer {
public:
    PortalLayer() = default;
    std::shared_ptr<Layer> makeRenderCopy() const override {
        return std::shared_ptr<Layer>(new PortalLayer(RenderCopy{renderID()}));
    }
    void copyRenderState(const Layer &source) override {
        Layer::copyRenderState(source);
        const auto &portal = static_cast<const PortalLayer &>(source);
        setHidesSourceLayer(portal.hidesSourceLayer_);
        setHidesSourceLayerInOtherPortals(portal.hidesSourceLayerInOtherPortals_);
        setAllowsBackdropGroups(portal.allowsBackdropGroups_);
        setMatchesOpacity(portal.matchesOpacity_);
        setMatchesPosition(portal.matchesPosition_);
        setMatchesTransform(portal.matchesTransform_);
    }
    std::vector<std::shared_ptr<Layer>> referencedLayers() const override { return {source_.lock()}; }
    void setReferencedLayers(const std::vector<std::shared_ptr<Layer>> &layers) override {
        setSourceLayer(layers.empty() ? nullptr : layers.front());
    }
    ~PortalLayer() override {
        if (auto source = source_.lock()) {
            source->removeRenderingObserver(this);
        }
    }
    std::shared_ptr<Layer> sourceLayer() const { return source_.lock(); }
    bool setSourceLayer(const std::shared_ptr<Layer> &source) {
        if (source_.lock() == source) {
            return false;
        }
        if (auto previous = source_.lock()) {
            previous->removeRenderingObserver(this);
        }
        source_ = source;
        if (source) {
            source->addRenderingObserver(this, [this](Layer &changed, LayerChange change) {
                // Model reference cycles are diagnosed at traversal, not followed by observers.
                if (notifying_) {
                    return;
                }
                notifying_ = true;
                try {
                    // Consumer side: this replay and every ancestor raster are stale.
                    invalidateRaster();
                    // Precise side, in one walk: renderers learn which source layer changed and
                    // how, so a content change re-rasterizes only that content even when the
                    // source is outside the renderer's tree, and the nearest change observer
                    // (the host bridge) hears a layout change. A source being destroyed forwards
                    // `Hierarchy`; observers must not take ownership of it.
                    forwardChange(changed, change, true);
                } catch (...) {
                    notifying_ = false;
                    throw;
                }
                notifying_ = false;
            });
        }
        setNeedsRedraw();
        // A replaced source is treated like a newly attached subtree: renderers invalidate every
        // content the replay now reaches instead of trusting rasters produced for another scene.
        notifyChange(LayerChange::Attachment);
        return true;
    }

    /// Suppresses the ordinary source placement resolved in this replay scope or enclosing scopes.
    /// Never changes source model state.
    bool hidesSourceLayer() const {
        return hidesSourceLayer_;
    }

    bool setHidesSourceLayer(bool hides) {
        if (hidesSourceLayer_ == hides) {
            return false;
        }
        hidesSourceLayer_ = hides;
        setNeedsRedraw();
        return true;
    }

    /// Extends an enabled hiding request to ordinary placements inside other replays.
    /// Explicit source roots remain available to every direct portal consumer.
    bool hidesSourceLayerInOtherPortals() const {
        return hidesSourceLayerInOtherPortals_;
    }

    bool setHidesSourceLayerInOtherPortals(bool hides) {
        if (hidesSourceLayerInOtherPortals_ == hides) {
            return false;
        }
        hidesSourceLayerInOtherPortals_ = hides;
        setNeedsRedraw();
        return true;
    }

    bool allowsBackdropGroups() const {
        return allowsBackdropGroups_;
    }

    bool setAllowsBackdropGroups(bool allows) {
        if (allowsBackdropGroups_ == allows) {
            return false;
        }
        allowsBackdropGroups_ = allows;
        setNeedsRedraw();
        return true;
    }

    bool matchesOpacity() const {
        return matchesOpacity_;
    }

    bool setMatchesOpacity(bool matches) {
        return assignFlag(matchesOpacity_, matches);
    }

    bool matchesPosition() const {
        return matchesPosition_;
    }

    bool setMatchesPosition(bool matches) {
        return assignFlag(matchesPosition_, matches);
    }

    bool matchesTransform() const {
        return matchesTransform_;
    }

    bool setMatchesTransform(bool matches) {
        return assignFlag(matchesTransform_, matches);
    }

protected:
    explicit PortalLayer(RenderCopy copy) : Layer(copy) {}

private:
    bool assignFlag(bool &flag, bool value) {
        if (flag == value) {
            return false;
        }
        flag = value;
        setNeedsRedraw();
        return true;
    }

    bool hidesSourceLayer_ = false;
    bool hidesSourceLayerInOtherPortals_ = false;
    bool allowsBackdropGroups_ = false;
    bool matchesOpacity_ = false;
    bool matchesPosition_ = false;
    bool matchesTransform_ = false;
    std::weak_ptr<Layer> source_;
    bool notifying_ = false;
};

} // namespace ipr
