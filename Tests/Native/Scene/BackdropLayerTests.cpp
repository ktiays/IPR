//
//  Created by ktiays on 2026/10/10.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Scene/BackdropLayer.h"
#include "Support/TestSupport.h"
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>

int main() {
    try {
        using iprtest::require;
        ipr::BackdropLayer layer;
        layer.setBounds({0, 0, 100, 60});
        require(
            layer.enabled() && !layer.groupName() && layer.scale() == 1 && layer.marginWidth() == 0 &&
                layer.zoom() == 0 && layer.updateRate() == 0 && layer.backdropRect() == ipr::Rect() &&
                !layer.tracksLuma() && layer.lumaUpdateRate() == 0.25 && layer.lumaSubrect() == ipr::Rect() &&
                !layer.hasLumaChangedHandler() &&
                layer.groupNamespace() == ipr::BackdropGroupNamespace::owningContext,
            "backdrop layer defaults match expected initial values"
        );
        require(layer.flags() == ipr::backdropLayerEnabled, "an enabled layer's flag word is enabled alone");
        require(
            layer.getBackdropBounds() == ipr::Rect(0, 0, 100, 60) &&
                layer.getBounds() == ipr::Rect(0, 0, 100, 60),
            "a zero backdrop rect leaves the bounds"
        );
        require(
            layer.hasBackground() && layer.boundsAreVisible(),
            "an enabled layer has a background and visible bounds"
        );

        layer.setMarginWidth(10);
        require(layer.getBackdropBounds() == ipr::Rect(-10, -10, 120, 80), "the margin outsets the bounds");
        layer.setBackdropRect({20, 10, 30, 20});
        require(
            layer.getBackdropBounds() == ipr::Rect(10, 0, 50, 40),
            "a backdrop rect with area replaces the bounds"
        );
        layer.setBackdropRect({20, 10, 30, 0});
        require(
            layer.getBackdropBounds() == ipr::Rect(-10, -10, 120, 80),
            "a backdrop rect without area leaves the bounds"
        );
        layer.setBackdropRect({});
        layer.setMarginWidth(-40);
        require(
            layer.getBackdropBounds() == ipr::Rect(40, 40, 0, 0),
            "a negative margin that empties a side collapses the size to zero"
        );
        layer.setMarginWidth(0.1);
        require(
            layer.marginWidth() == (double)0.1f && layer.getBackdropBounds().origin.x == -(double)0.1f,
            "the margin is a float"
        );
        layer.setMarginWidth(NAN);
        require(layer.marginWidth() == (double)0.1f, "a non-finite margin is ignored");
        layer.setMarginWidth(0);

        layer.setCaptureOnly(true);
        require(
            !layer.hasBackground() && !layer.boundsAreVisible() && layer.getBounds(),
            "a capture-only layer has bounds but neither background nor visible bounds"
        );
        layer.setCaptureOnly(false);
        layer.setEnabled(false);
        require(
            !layer.getBounds() && !layer.hasBackground() && !layer.boundsAreVisible() && layer.flags() == 0,
            "a disabled layer has no bounds"
        );
        layer.setEnabled(true);

        layer.setGroupName(std::string("glass"));
        layer.setScale(0.25);
        layer.setUpdateRate(0.5);
        layer.setBackdropRect({30, 20, -10, -8});
        layer.setDisableFilterCache(true);
        layer.setReducesCaptureBitDepth(true);
        auto copy = std::static_pointer_cast<ipr::BackdropLayer>(layer.makeRenderCopy());
        copy->copyRenderState(layer);
        require(
            copy->groupName() == std::optional<std::string>("glass") && copy->scale() == 0.25 &&
                copy->updateRate() == 0.5,
            "the render copy carries the group, scale and rate"
        );
        require(
            copy->backdropRect() == ipr::Rect(20, 12, 10, 8),
            "the render copy's backdrop rect is standardized"
        );
        require(
            copy->flags() == (ipr::backdropLayerEnabled | ipr::backdropLayerDisableFilterCache |
                              ipr::backdropLayerReducesCaptureBitDepth),
            "the render copy carries the flag word"
        );
        layer.setAllowsInPlaceFiltering(true);
        copy->copyRenderState(layer);
        require(
            !copy->groupName() && copy->allowsInPlaceFiltering(), "a layer filtering in place names no group"
        );

        double observedLuma = -1.0;
        int callbackCount = 0;
        {
            auto tracked = std::make_shared<ipr::BackdropLayer>();
            tracked->setTracksLuma(true);
            tracked->setLumaUpdateRate(0.125);
            tracked->setLumaSubrect({40, 30, -12, -6});
            tracked->setLumaChangedHandler([&](double luma) {
                observedLuma = luma;
                ++callbackCount;
            });
            require(tracked->tracksLuma() && tracked->hasLumaChangedHandler(), "luma tracking and handler are active");

            std::shared_ptr<ipr::BackdropLayer> survivingRenderCopy;
            {
                auto transientCopy = std::static_pointer_cast<ipr::BackdropLayer>(tracked->makeRenderCopy());
                transientCopy->copyRenderState(*tracked);
                require(
                    transientCopy->tracksLuma() && transientCopy->lumaUpdateRate() == 0.125 &&
                        transientCopy->lumaSubrect() == ipr::Rect(28, 24, 12, 6) &&
                        transientCopy->hasLumaChangedHandler(),
                    "the render copy carries tracksLuma, rate, standardized lumaSubrect and observer"
                );
                transientCopy->notifyLumaChanged(0.75);
                require(callbackCount == 1 && observedLuma == 0.75, "render copy delivers luma to model handler");

                survivingRenderCopy = std::static_pointer_cast<ipr::BackdropLayer>(tracked->makeRenderCopy());
                survivingRenderCopy->copyRenderState(*tracked);
            }
            // Destroying a render copy must not clear the model's handler.
            require(tracked->hasLumaChangedHandler(), "render copy destruction preserves model handler");
            survivingRenderCopy->notifyLumaChanged(0.25);
            require(callbackCount == 2 && observedLuma == 0.25, "surviving render copy still delivers luma");

            // Destroying the model layer clears the shared observer so in-flight GPU callbacks are dropped.
            tracked.reset();
            require(!survivingRenderCopy->hasLumaChangedHandler(), "model destruction clears shared observer");
            survivingRenderCopy->notifyLumaChanged(0.5);
            require(callbackCount == 2 && observedLuma == 0.25, "destroyed model receives no stale luma callback");
        }
        std::cout << "Backdrop layer tests passed\n";
        return 0;
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
