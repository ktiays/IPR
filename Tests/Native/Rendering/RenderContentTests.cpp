//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/RenderContent.h"
#include "Support/TestSupport.h"

using namespace ipr::rendering;

namespace {

SurfaceRef makeSurface(SurfaceRegistry &registry, std::shared_ptr<void> native) {
    SurfaceDescription description;
    description.requestedWidth = 64;
    description.requestedHeight = 64;
    description.allocatedWidth = 64;
    description.allocatedHeight = 64;
    return registry.add(description, std::move(native));
}

// An entry's opaque surface vouches only for the surface it was recorded with.
void opaqueSurfaceFollowsTheSurface() {
    SurfaceRegistry registry;
    RenderContent content;
    content.surface = makeSurface(registry, std::make_shared<int>(1));
    CHECK(!content.samplesOpaqueSurface());
    content.opaqueSurface = content.surface->id();
    CHECK(content.samplesOpaqueSurface());
    RenderContent filtered = content;
    filtered.surface = makeSurface(registry, std::make_shared<int>(2));
    CHECK(!filtered.samplesOpaqueSurface());
}

// A capture reads its own surface's pixel space unless it is a view of another destination; a group
// surface's texel origin is its rect's minimum corner.
void captureIdentityAndTexelOrigin() {
    SurfaceRegistry registry;
    auto native = std::make_shared<int>(3);
    CaptureTarget capture;
    capture.surface = makeSurface(registry, native);
    CHECK(capture.destination() == native.get());
    CHECK(capture.texelOrigin() == (ipr::Point{0, 0}));
    int destination = 0;
    capture.destinationObject = &destination;
    capture.groupSurface = true;
    capture.surfaceRect = {12, 34, 100, 200};
    CHECK(capture.destination() == &destination);
    CHECK(capture.texelOrigin() == (ipr::Point{12, 34}));
}

// A group's margin in target points takes the larger mapping scale.
void groupTargetMarginTakesTheLargerScale() {
    DeferredGroup group;
    group.margin = 10;
    group.context.mapping.scaleX = 2;
    group.context.mapping.scaleY = 3;
    CHECK(group.targetMargin() == 30);
    CHECK(group.clipRect.kind == ProjectionBoundsKind::Finite);
    CHECK(group.captureLimit.kind == ProjectionBoundsKind::Empty);
}

} // namespace

int main() {
    return iprtest::runTests({
        {"opaqueSurfaceFollowsTheSurface", opaqueSurfaceFollowsTheSurface},
        {"captureIdentityAndTexelOrigin", captureIdentityAndTexelOrigin},
        {"groupTargetMarginTakesTheLargerScale", groupTargetMarginTakesTheLargerScale},
    });
}
