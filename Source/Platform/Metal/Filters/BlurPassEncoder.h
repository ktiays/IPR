//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Metal/Shaders/ShaderTypes.h"
#include "Rendering/BlurPassSequence.h"
#include "Rendering/FrameBuilder.h"
#include "Rendering/GaussianBlurRender.h"
#include <optional>
#include <string>

NS_ASSUME_NONNULL_BEGIN

namespace ipr::metal {

class RenderContext;
class ShaderResources;

ipr::rendering::BlurCapabilities blurCapabilities(ShaderResources &resources);

struct BlurSurfaceTexture {
    id<MTLTexture> _Nullable texture = nil;
    ipr::rendering::PixelBounds bounds;
};

struct BlurSourceInput {
    id<MTLTexture> texture = nil;
    shader::InputRegion region;
    bool mipmapped = false;
    simd_int2 anchor = simd_make_int2(0, 0);
    MTLPixelFormat pixelFormat = MTLPixelFormatInvalid;
};

std::optional<BlurSurfaceTexture> prepareBlurSource(
    const BlurSourceInput &input,
    const ipr::rendering::PixelBounds &bounds,
    RenderContext &context
);

bool encodeBlurPassSequence(
    const ipr::rendering::BlurPassSequence &sequence,
    const BlurSurfaceTexture &source,
    const BlurSurfaceTexture &destination,
    MTLPixelFormat levelPixelFormat,
    RenderContext &context,
    std::string *_Nullable failure = nullptr,
    std::array<float, 4> color = {1, 1, 1, 1}
);

ipr::rendering::SurfaceRef prepareBlurSourceSurface(
    const ipr::rendering::RenderContent &input,
    const ipr::rendering::PixelBounds &bounds,
    RenderContext &context
);

ipr::rendering::SurfaceRef drawBlurSurface(
    const ipr::rendering::BlurDraw &blur,
    RenderContext &context,
    std::string &failure
);

} // namespace ipr::metal

NS_ASSUME_NONNULL_END
