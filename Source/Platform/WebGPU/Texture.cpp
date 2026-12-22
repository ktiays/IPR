//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Texture.h"
#include "WebGPU/PixelFormat.h"
#include <algorithm>
#include <atomic>

namespace ipr::webgpu {

namespace {

uint64_t nextBaseTextureId() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed) << 8;
}

} // namespace

Texture::Texture() : id_(nextBaseTextureId()) {}

Texture::Texture(uint64_t id) : id_(id) {}

uint32_t mipLevelCount(uint32_t width, uint32_t height) {
    uint32_t size = std::max(width, height);
    uint32_t levels = 1;
    while (size > 1) {
        size /= 2;
        ++levels;
    }
    return levels;
}

std::shared_ptr<Texture> Texture::create(WGPUDevice device, const Descriptor &descriptor) {
    if (descriptor.width == 0 || descriptor.height == 0 || descriptor.format == WGPUTextureFormat_Undefined) {
        return nullptr;
    }
    WGPUTextureDescriptor native = WGPU_TEXTURE_DESCRIPTOR_INIT;
    native.label = descriptor.label ? stringView(descriptor.label) : WGPUStringView{nullptr, WGPU_STRLEN};
    native.usage = descriptor.usage;
    native.dimension = WGPUTextureDimension_2D;
    native.size = {descriptor.width, descriptor.height, 1};
    native.format = descriptor.format;
    native.mipLevelCount = descriptor.mipLevelCount;
    native.sampleCount = 1;
    WGPUTexture created = wgpuDeviceCreateTexture(device, &native);
    if (!created) {
        return nullptr;
    }
    std::shared_ptr<Texture> result(new Texture());
    result->texture_ = TextureHandle(created);
    result->width_ = descriptor.width;
    result->height_ = descriptor.height;
    result->format_ = descriptor.format;
    result->usage_ = descriptor.usage;
    result->mipLevelCount_ = descriptor.mipLevelCount;
    return result;
}

std::shared_ptr<Texture> Texture::wrap(WGPUTexture texture) {
    if (!texture) {
        return nullptr;
    }
    std::shared_ptr<Texture> result(new Texture());
    result->texture_ = TextureHandle::retain(texture);
    result->width_ = wgpuTextureGetWidth(texture);
    result->height_ = wgpuTextureGetHeight(texture);
    result->format_ = wgpuTextureGetFormat(texture);
    result->usage_ = wgpuTextureGetUsage(texture);
    result->mipLevelCount_ = wgpuTextureGetMipLevelCount(texture);
    return result;
}

std::shared_ptr<Texture> Texture::leadingLevels(const std::shared_ptr<Texture> &source, uint32_t levelCount) {
    if (!source || levelCount == 0 || levelCount > source->mipLevelCount_) {
        return nullptr;
    }
    if (levelCount == source->mipLevelCount_) {
        return source;
    }
    const std::shared_ptr<Texture> root = source->source_ ? source->source_ : source;
    const uint64_t id = (root->id_ & ~uint64_t{0xff}) | static_cast<uint64_t>(levelCount & 0xff);
    std::shared_ptr<Texture> result(new Texture(id));
    result->source_ = root;
    result->texture_ = TextureHandle::retain(root->texture_.get());
    result->width_ = root->width_;
    result->height_ = root->height_;
    result->format_ = root->format_;
    result->usage_ = root->usage_;
    result->mipLevelCount_ = levelCount;
    return result;
}

uint64_t Texture::allocatedBytes() const {
    const uint64_t texel = bytesPerTexel(format_);
    uint64_t bytes = 0;
    uint32_t width = width_;
    uint32_t height = height_;
    for (uint32_t level = 0; level < mipLevelCount_; ++level) {
        bytes += static_cast<uint64_t>(width) * height * texel;
        width = std::max(1u, width / 2);
        height = std::max(1u, height / 2);
    }
    return bytes;
}

WGPUTextureView Texture::leadingLevelsView(uint32_t levelCount) {
    if (levelCount == 0 || levelCount > mipLevelCount_) {
        return nullptr;
    }
    std::lock_guard<std::mutex> lock(viewsMutex_);
    if (leadingViews_.empty()) {
        leadingViews_.resize(mipLevelCount_);
    }
    TextureViewHandle &cached = leadingViews_[levelCount - 1];
    if (!cached) {
        WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        descriptor.format = format_;
        descriptor.dimension = WGPUTextureViewDimension_2D;
        descriptor.baseMipLevel = 0;
        descriptor.mipLevelCount = levelCount;
        descriptor.baseArrayLayer = 0;
        descriptor.arrayLayerCount = 1;
        descriptor.aspect = WGPUTextureAspect_All;
        cached = TextureViewHandle(wgpuTextureCreateView(texture_.get(), &descriptor));
    }
    return cached.get();
}

WGPUTextureView Texture::view() {
    if (source_) {
        return source_->leadingLevelsView(mipLevelCount_);
    }
    std::lock_guard<std::mutex> lock(viewsMutex_);
    if (!view_) {
        WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        descriptor.format = format_;
        descriptor.dimension = WGPUTextureViewDimension_2D;
        descriptor.baseMipLevel = 0;
        descriptor.mipLevelCount = mipLevelCount_;
        descriptor.baseArrayLayer = 0;
        descriptor.arrayLayerCount = 1;
        descriptor.aspect = WGPUTextureAspect_All;
        view_ = TextureViewHandle(wgpuTextureCreateView(texture_.get(), &descriptor));
    }
    return view_.get();
}

WGPUTextureView Texture::levelView(uint32_t level) {
    if (level >= mipLevelCount_) {
        return nullptr;
    }
    if (mipLevelCount_ == 1 && level == 0) {
        return view();
    }
    std::lock_guard<std::mutex> lock(viewsMutex_);
    if (levelViews_.empty()) {
        levelViews_.resize(mipLevelCount_);
    }
    TextureViewHandle &view = levelViews_[level];
    if (!view) {
        WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        descriptor.format = format_;
        descriptor.dimension = WGPUTextureViewDimension_2D;
        descriptor.baseMipLevel = level;
        descriptor.mipLevelCount = 1;
        descriptor.baseArrayLayer = 0;
        descriptor.arrayLayerCount = 1;
        descriptor.aspect = WGPUTextureAspect_All;
        view = TextureViewHandle(wgpuTextureCreateView(texture_.get(), &descriptor));
    }
    return view.get();
}

} // namespace ipr::webgpu
