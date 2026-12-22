//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/BackdropLayer.h"
#include <limits>

namespace ipr {

BackdropLayer::~BackdropLayer() {
    if (!isRenderCopy_ && lumaObserver_) {
        std::lock_guard<std::mutex> lock(lumaObserver_->mutex);
        lumaObserver_->handler = nullptr;
    }
}

void BackdropLayer::copyRenderState(const Layer &source) {
    Layer::copyRenderState(source);
    const auto &backdrop = static_cast<const BackdropLayer &>(source);
    setEnabled(backdrop.enabled_);
    // The render copy names no group when the layer filters in place.
    setGroupName(backdrop.allowsInPlaceFiltering() ? std::nullopt : backdrop.groupName_);
    setGroupNamespace(backdrop.groupNamespace_);
    setScale(backdrop.scale_);
    // A negative size is flipped.
    Rect rect = backdrop.backdropRect_;
    if (rect.size.width < 0) {
        rect.origin.x += rect.size.width;
        rect.size.width = -rect.size.width;
    }
    if (rect.size.height < 0) {
        rect.origin.y += rect.size.height;
        rect.size.height = -rect.size.height;
    }
    setBackdropRect(rect);
    setMarginWidth(backdrop.marginWidth_);
    setZoom(backdrop.zoom_);
    setUpdateRate(backdrop.updateRate_);
    setLumaUpdateRate(backdrop.lumaUpdateRate_);
    Rect lumaRect = backdrop.lumaSubrect_;
    if (lumaRect.size.width < 0) {
        lumaRect.origin.x += lumaRect.size.width;
        lumaRect.size.width = -lumaRect.size.width;
    }
    if (lumaRect.size.height < 0) {
        lumaRect.origin.y += lumaRect.size.height;
        lumaRect.size.height = -lumaRect.size.height;
    }
    setLumaSubrect(lumaRect);
    if (lumaObserver_ != backdrop.lumaObserver_) {
        lumaObserver_ = backdrop.lumaObserver_;
        ++backdropRevision_;
        setNeedsRedraw();
    }
    assignProperty(flags_, backdrop.flags_);
}

void BackdropLayer::setLumaChangedHandler(LumaChangedHandler handler) {
    if (!lumaObserver_) {
        if (!handler) {
            return;
        }
        lumaObserver_ = std::make_shared<LumaObserver>();
    }
    {
        std::lock_guard<std::mutex> lock(lumaObserver_->mutex);
        lumaObserver_->handler = std::move(handler);
    }
    ++backdropRevision_;
    setNeedsRedraw();
}

bool BackdropLayer::hasLumaChangedHandler() const {
    if (!lumaObserver_) {
        return false;
    }
    std::lock_guard<std::mutex> lock(lumaObserver_->mutex);
    return static_cast<bool>(lumaObserver_->handler);
}

void BackdropLayer::notifyLumaChanged(double luma) const {
    if (!lumaObserver_) {
        return;
    }
    LumaChangedHandler handler;
    {
        std::lock_guard<std::mutex> lock(lumaObserver_->mutex);
        handler = lumaObserver_->handler;
    }
    if (handler) {
        handler(luma);
    }
}

Rect BackdropLayer::getBackdropBounds() const {
    Rect rect = std::min(backdropRect_.size.width, backdropRect_.size.height) > 0 ? backdropRect_ : bounds();
    const double larger = std::max(rect.size.width, rect.size.height);
    const double smaller = std::min(rect.size.width, rect.size.height);
    if (larger < std::numeric_limits<double>::max() && smaller > 0) {
        const double outset = marginWidth_;
        rect.origin.x -= outset;
        rect.origin.y -= outset;
        rect.size.width += 2 * outset;
        rect.size.height += 2 * outset;
        if (rect.size.width <= 0 || rect.size.height <= 0) {
            rect.size = {};
        }
    }
    return rect;
}

std::optional<Rect> BackdropLayer::getBounds() const {
    if ((flags() & (backdropLayerEnabled | backdropLayerTracksLuma)) == 0) {
        return std::nullopt;
    }
    return getBackdropBounds();
}

bool BackdropLayer::hasBackground() const {
    return (flags() & (backdropLayerEnabled | backdropLayerCaptureOnly)) == backdropLayerEnabled;
}

bool BackdropLayer::boundsAreVisible() const {
    return (flags() & (backdropLayerEnabled | backdropLayerTracksLuma)) != 0 && !captureOnly();
}

} // namespace ipr
