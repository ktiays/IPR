//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/StagingUploads.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>

namespace ipr::webgpu {

StagingUploads::StagingUploads(WGPUDevice device, WGPUQueue queue, SurfaceTable &surfaces, uint32_t pageSize)
    : device_(device), queue_(queue), surfaces_(surfaces), pageSize_(pageSize) {}

std::shared_ptr<Texture> StagingUploads::createPage(uint32_t width, uint32_t height) {
    Texture::Descriptor descriptor;
    descriptor.width = width;
    descriptor.height = height;
    descriptor.format = WGPUTextureFormat_BGRA8Unorm;
    descriptor.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_CopySrc;
    descriptor.label = "IPR staging";
    auto texture = Texture::create(device_, descriptor);
    if (!texture) {
        IPR_REPORT_ERROR("WebGPU", "could not create a ", width, " x ", height, " staging texture");
    }
    return texture;
}

std::optional<StagingUploads::Placement> StagingUploads::upload(const uint8_t *pixels, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        return std::nullopt;
    }
    Placement placement;
    if (width > pageSize_ || height > pageSize_) {
        auto texture = createPage(width, height);
        if (!texture) {
            return std::nullopt;
        }
        dedicated_.push_back({texture, surfaces_.surface(texture)});
        placement.page = dedicated_.back().surface;
    } else {
        // Shelf packing: next to the last upload on the shelf, else on a new shelf below, else on the
        // next page.
        if (current_ < pages_.size() && shelfX_ + width > pageSize_) {
            shelfY_ += shelfHeight_;
            shelfX_ = 0;
            shelfHeight_ = 0;
        }
        if (current_ < pages_.size() && shelfY_ + height > pageSize_) {
            ++current_;
            shelfX_ = shelfY_ = shelfHeight_ = 0;
        }
        if (current_ == pages_.size()) {
            auto texture = createPage(pageSize_, pageSize_);
            if (!texture) {
                return std::nullopt;
            }
            pages_.push_back({texture, surfaces_.surface(texture)});
            shelfX_ = shelfY_ = shelfHeight_ = 0;
        }
        placement.page = pages_[current_].surface;
        placement.x = shelfX_;
        placement.y = shelfY_;
        shelfX_ += width;
        shelfHeight_ = std::max(shelfHeight_, height);
    }
    WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    destination.texture = texture(placement.page)->texture();
    destination.origin = {placement.x, placement.y, 0};
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = width * 4;
    layout.rowsPerImage = height;
    const WGPUExtent3D extent = {width, height, 1};
    wgpuQueueWriteTexture(queue_, &destination, pixels, static_cast<size_t>(width) * height * 4, &layout, &extent);
    return placement;
}

void StagingUploads::endFrame() {
    current_ = 0;
    shelfX_ = shelfY_ = shelfHeight_ = 0;
    dedicated_.clear();
}

uint64_t StagingUploads::residentBytes() const {
    uint64_t bytes = 0;
    for (const Page &page : pages_) {
        bytes += page.texture->allocatedBytes();
    }
    return bytes;
}

} // namespace ipr::webgpu
