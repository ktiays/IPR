//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/RenderOutput.h"

namespace ipr::webgl {

TextureOutput::TextureOutput(Device &device, uint32_t width, uint32_t height, TextureFormat format) {
    (void)device;
    Texture::Descriptor descriptor;
    descriptor.width = width;
    descriptor.height = height;
    descriptor.format = format;
    descriptor.usage = kTextureUsageAll;
    texture_ = Texture::create(descriptor);
}

SurfaceOutput::SurfaceOutput(Device &device) : device_(device) {}

bool SurfaceOutput::configure(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        drawable_.reset();
        return false;
    }
    if (!drawable_ || drawable_->width() != width || drawable_->height() != height) {
        drawable_ = Texture::defaultFramebuffer(width, height, TextureFormat::RGBA8);
    }
    return drawable_ != nullptr;
}

std::shared_ptr<Texture> SurfaceOutput::acquireTexture() {
    if (!drawable_) {
        return nullptr;
    }
    if (device_.isLost()) {
        gate_.report(DiagnosticLevel::Error, "WebGL", "the WebGL context is lost; frame not drawn");
        return nullptr;
    }
    gate_.reset();
    return drawable_;
}

} // namespace ipr::webgl
