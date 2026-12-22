//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once
#include "Scene/Layer.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace ipr {

enum class BackdropGroupNamespace : uint8_t {
    owningContext = 0,
    hostingNamespacedContext = 1,
    global = 2,
};

enum BackdropLayerFlag : uint32_t {
    backdropLayerEnabled = 1u << 0,
    backdropLayerAllowsInPlaceFiltering = 1u << 1,
    backdropLayerTracksLuma = 1u << 2,
    backdropLayerCaptureOnly = 1u << 3,
    backdropLayerReducesCaptureBitDepth = 1u << 4,
    backdropLayerInverseMeshed = 1u << 5,
    backdropLayerIgnoresScreenClip = 1u << 6,
    backdropLayerPreallocatesScreenArea = 1u << 7,
    backdropLayerDisableFilterCache = 1u << 8,
    backdropLayerSourceSublayerDefinesBounds = 1u << 9,
};

class BackdropLayer : public Layer {
public:
    using LumaChangedHandler = std::function<void(double)>;

    BackdropLayer() = default;
    ~BackdropLayer() override;
    bool hasIntrinsicContent() const override { return true; }
    std::shared_ptr<Layer> makeRenderCopy() const override {
        return std::shared_ptr<Layer>(new BackdropLayer(RenderCopy{renderID()}));
    }
    void copyRenderState(const Layer &source) override;
    bool capturesBackdrop() const override { return true; }

    /// Whether the layer captures and draws its backdrop. Default: YES.
    bool enabled() const { return enabled_; }
    bool setEnabled(bool value) { return assignProperty(enabled_, value); }

    /// Backdrop layers with the same group name, namespace and scale share one capture: the backdrop
    /// as it is at the group's first member in drawing order. Later members see nothing drawn after
    /// that point, including the earlier members' results. A replay joins the group only through
    /// portals that allow backdrop groups (`PortalLayer::allowsBackdropGroups`). Nothing (the default)
    /// is a group of its own.
    const std::optional<std::string> &groupName() const { return groupName_; }
    bool setGroupName(std::optional<std::string> name) { return assignProperty(groupName_, std::move(name)); }

    /// The namespace the group name is compared in. Default: `owningContext`.
    BackdropGroupNamespace groupNamespace() const { return groupNamespace_; }
    bool setGroupNamespace(BackdropGroupNamespace value) { return assignProperty(groupNamespace_, value); }

    double scale() const { return scale_; }
    bool setScale(double value) {
        return std::isfinite(value) && assignProperty(scale_, (double)(float)value);
    }

    double captureScale() const { return std::clamp(scale_, 0.01, 1.0); }

    /// The rect, in the layer's coordinates, that the backdrop covers instead of the bounds when its
    /// smaller side is positive. Default: the zero rect, which leaves the bounds.
    const Rect &backdropRect() const { return backdropRect_; }
    bool setBackdropRect(Rect value) { return assignProperty(backdropRect_, value); }

    double marginWidth() const { return marginWidth_; }
    bool setMarginWidth(double value) {
        return std::isfinite(value) && assignProperty(marginWidth_, (double)(float)value);
    }

    double zoom() const { return zoom_; }
    bool setZoom(double value) { return std::isfinite(value) && assignProperty(zoom_, (double)(float)value); }

    /// The interval, in seconds, a group waits between recaptures (`updateRate`, a float); zero
    /// recaptures whenever the backdrop changes. Default: zero.
    double updateRate() const { return updateRate_; }
    bool setUpdateRate(double value) {
        return std::isfinite(value) && assignProperty(updateRate_, (double)(float)value);
    }

    /// Whether the layer measures the average luminance of its captured backdrop. Default: NO.
    bool tracksLuma() const { return flag(backdropLayerTracksLuma); }
    bool setTracksLuma(bool value) { return setFlag(backdropLayerTracksLuma, value); }

    double lumaUpdateRate() const { return lumaUpdateRate_; }
    bool setLumaUpdateRate(double value) {
        return std::isfinite(value) && assignProperty(lumaUpdateRate_, (double)(float)value);
    }

    /// The sub-rectangle, in the layer's coordinates, over which luma is measured while its smaller
    /// side is positive. A
    /// negative size is flipped on commit.
    /// Default: the zero rect, which measures the whole captured region.
    const Rect &lumaSubrect() const { return lumaSubrect_; }
    bool setLumaSubrect(Rect value) { return assignProperty(lumaSubrect_, value); }

    void setLumaChangedHandler(LumaChangedHandler handler);
    bool hasLumaChangedHandler() const;
    void notifyLumaChanged(double luma) const;

    /// Captures for other members of the group without drawing. Default: NO.
    bool captureOnly() const { return flag(backdropLayerCaptureOnly); }
    bool setCaptureOnly(bool value) { return setFlag(backdropLayerCaptureOnly, value); }
    /// Filters the destination in place where the filters allow it. Default: NO.
    bool allowsInPlaceFiltering() const { return flag(backdropLayerAllowsInPlaceFiltering); }
    bool setAllowsInPlaceFiltering(bool value) { return setFlag(backdropLayerAllowsInPlaceFiltering, value); }
    bool reducesCaptureBitDepth() const { return flag(backdropLayerReducesCaptureBitDepth); }
    bool setReducesCaptureBitDepth(bool value) { return setFlag(backdropLayerReducesCaptureBitDepth, value); }
    bool ignoresScreenClip() const { return flag(backdropLayerIgnoresScreenClip); }
    bool setIgnoresScreenClip(bool value) { return setFlag(backdropLayerIgnoresScreenClip, value); }
    bool preallocatesScreenArea() const { return flag(backdropLayerPreallocatesScreenArea); }
    bool setPreallocatesScreenArea(bool value) { return setFlag(backdropLayerPreallocatesScreenArea, value); }
    bool disableFilterCache() const { return flag(backdropLayerDisableFilterCache); }
    bool setDisableFilterCache(bool value) { return setFlag(backdropLayerDisableFilterCache, value); }
    bool inverseMeshed() const { return flag(backdropLayerInverseMeshed); }
    bool setInverseMeshed(bool value) { return setFlag(backdropLayerInverseMeshed, value); }
    bool sourceSublayerDefinesBounds() const { return flag(backdropLayerSourceSublayerDefinesBounds); }
    bool setSourceSublayerDefinesBounds(bool value) {
        return setFlag(backdropLayerSourceSublayerDefinesBounds, value);
    }

    /// The render layer's flag word (`BackdropLayerFlag`): `enabled` and the boolean properties.
    uint32_t flags() const { return (enabled_ ? backdropLayerEnabled : 0) | flags_; }

    Rect getBackdropBounds() const;
    std::optional<Rect> getBounds() const;
    bool hasBackground() const;
    /// Whether the backdrop is visible: enabled or tracking luma, and not capture-only.
    bool boundsAreVisible() const;

    uint64_t backdropRevision() const { return backdropRevision_; }

protected:
    explicit BackdropLayer(RenderCopy copy) : Layer(copy), isRenderCopy_(true) {}

private:
    struct LumaObserver {
        std::mutex mutex;
        LumaChangedHandler handler;
    };
    template <typename T> bool assignProperty(T &field, T value) {
        if (field == value) {
            return false;
        }
        field = std::move(value);
        ++backdropRevision_;
        setNeedsRedraw();
        return true;
    }

    bool flag(uint32_t mask) const { return (flags_ & mask) != 0; }

    bool setFlag(uint32_t mask, bool value) {
        return assignProperty(flags_, value ? flags_ | mask : flags_ & ~mask);
    }

    bool enabled_ = true;
    std::optional<std::string> groupName_;
    BackdropGroupNamespace groupNamespace_ = BackdropGroupNamespace::owningContext;
    double scale_ = 1;
    Rect backdropRect_;
    double marginWidth_ = 0;
    double zoom_ = 0;
    double updateRate_ = 0;
    double lumaUpdateRate_ = 0.25;
    Rect lumaSubrect_;
    std::shared_ptr<LumaObserver> lumaObserver_;
    bool isRenderCopy_ = false;
    /// The boolean properties other than `enabled`, as `BackdropLayerFlag` bits.
    uint32_t flags_ = 0;
    uint64_t backdropRevision_ = 0;
};
} // namespace ipr
