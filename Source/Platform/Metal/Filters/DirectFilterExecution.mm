//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Filters/DirectFilterExecution.h"
#include "Metal/Filters/BlurPassEncoder.h"
#include "Metal/Filters/GlassBackgroundFilter.h"
#include "Metal/Filters/GlassForegroundFilter.h"
#include "Metal/Filters/PointwiseFilter.h"
#include "Metal/Filters/VariableBlurFilter.h"
#include "Metal/Gradient/GradientTextures.h"
#include "Metal/PixelFormat.h"
#include "Metal/ShaderResources.h"
#include "Scene/ImageContent.h"
#include <cmath>
#include <limits>
#include <vector>

namespace ipr::metal {

ipr::DestinationPrecision DirectFilterExecution::destinationPrecision() const {
    return ipr::metal::destinationPrecision(context_.destinationPixelFormat);
}

ipr::rendering::BlurCapabilities DirectFilterExecution::blurCapabilities() const {
    ShaderResources *resources = context_.shaderResources.get();
    return resources ? ipr::metal::blurCapabilities(*resources) : ipr::rendering::BlurCapabilities{};
}

ipr::rendering::SurfaceRef DirectFilterExecution::prepareBlurSource(
    const RenderContent &input,
    const ipr::rendering::PixelBounds &bounds
) {
    return prepareBlurSourceSurface(input, bounds, context_);
}

ipr::rendering::SurfaceRef DirectFilterExecution::drawBlur(const ipr::rendering::BlurDraw &blur) {
    return drawBlurSurface(blur, context_, failure);
}

ipr::rendering::SurfaceRef DirectFilterExecution::drawVariableBlur(const ipr::rendering::VariableBlurDraw &draw) {
    return drawVariableBlurSurface(draw, context_, failure);
}

ipr::rendering::SurfaceRef DirectFilterExecution::drawPointwiseFilter(const ipr::rendering::PointwiseFilterDraw &draw) {
    return drawPointwiseFilterSurface(draw, context_);
}

ipr::rendering::SurfaceRef DirectFilterExecution::colorMapSurface(const std::shared_ptr<const ipr::ImageSource> &source) {
    if (!source || !context_.device) {
        return nullptr;
    }
    const Size size = source->pixelSize();
    if (!(size.width > 0) || !(size.height > 0) || !std::isfinite(size.width) || !std::isfinite(size.height)) {
        return nullptr;
    }
    const size_t width = static_cast<size_t>(std::ceil(size.width));
    const size_t height = static_cast<size_t>(std::ceil(size.height));
    if (width == 0 || height == 0 ||
        width > std::numeric_limits<uint32_t>::max() || height > std::numeric_limits<uint32_t>::max() ||
        width > std::numeric_limits<size_t>::max() / 4 || height > std::numeric_limits<size_t>::max() / (width * 4)) {
        return nullptr;
    }
    std::vector<uint8_t> pixels;
    if (!source->rasterize(width, height, size, pixels) || pixels.size() < width * height * 4) {
        return nullptr;
    }
    id<MTLTexture> texture = createColorMapTexture(context_.device, static_cast<uint32_t>(width), static_cast<uint32_t>(height), pixels);
    return texture ? context_.surface(texture) : nullptr;
}

const ipr::rendering::BackdropChain *DirectFilterExecution::backdropChainFor(const ipr::rendering::SurfaceRef &surface) const {
    return context_.backdropChainFor(surface);
}

ipr::rendering::SurfaceRef DirectFilterExecution::drawGlassBackground(const ipr::rendering::GlassBackgroundFilterDraw &draw) {
    return drawGlassBackgroundSurface(draw, context_, failure);
}

ipr::rendering::SurfaceRef DirectFilterExecution::drawGlassForeground(const ipr::rendering::GlassForegroundFilterDraw &draw) {
    return drawGlassForegroundSurface(draw, context_, failure);
}

} // namespace ipr::metal
