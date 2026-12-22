//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/Readback.h"
#include "WebGPU/PixelFormat.h"
#include <algorithm>
#include <cstring>
#include <memory>

namespace ipr::webgpu {

namespace {

/// `copyTextureToBuffer` rows are a multiple of 256 bytes.
constexpr uint32_t kRowAlignment = 256;

} // namespace

void readTexture(Device &device, const Texture &texture, uint32_t level, ReadbackCompletion completion) {
    const uint32_t texelBytes = bytesPerTexel(texture.format());
    if (level >= texture.mipLevelCount() || texelBytes == 0 || (texture.usage() & WGPUTextureUsage_CopySrc) == 0) {
        IPR_REPORT_ERROR("WebGPU", "a texture of format ", static_cast<int>(texture.format()), " cannot be read back at level ", level);
        completion(std::nullopt);
        return;
    }
    // The map's state, owned by its callback.
    struct Pending {
        BufferHandle buffer;
        TextureContents contents;
        uint32_t paddedRow = 0;
        uint64_t size = 0;
        ReadbackCompletion completion;
    };
    auto pending = std::make_unique<Pending>();
    TextureContents &contents = pending->contents;
    contents.width = std::max(1u, texture.width() >> level);
    contents.height = std::max(1u, texture.height() >> level);
    contents.bytesPerTexel = texelBytes;
    const uint32_t packedRow = contents.width * texelBytes;
    pending->paddedRow = (packedRow + kRowAlignment - 1) / kRowAlignment * kRowAlignment;
    pending->size = static_cast<uint64_t>(pending->paddedRow) * contents.height;
    pending->completion = std::move(completion);

    WGPUBufferDescriptor bufferDescriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
    bufferDescriptor.label = stringView("IPR readback");
    bufferDescriptor.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    bufferDescriptor.size = pending->size;
    pending->buffer = BufferHandle(wgpuDeviceCreateBuffer(device.device(), &bufferDescriptor));
    if (!pending->buffer) {
        pending->completion(std::nullopt);
        return;
    }

    CommandEncoderHandle encoder(wgpuDeviceCreateCommandEncoder(device.device(), nullptr));
    WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    source.texture = texture.texture();
    source.mipLevel = level;
    WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    destination.buffer = pending->buffer.get();
    destination.layout.bytesPerRow = pending->paddedRow;
    destination.layout.rowsPerImage = contents.height;
    const WGPUExtent3D extent = {contents.width, contents.height, 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder.get(), &source, &destination, &extent);
    CommandBufferHandle commands(wgpuCommandEncoderFinish(encoder.get(), nullptr));
    WGPUCommandBuffer submitted = commands.get();
    wgpuQueueSubmit(device.queue(), 1, &submitted);

    WGPUBuffer buffer = pending->buffer.get();
    const uint64_t size = pending->size;
    WGPUBufferMapCallbackInfo callback = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    callback.mode = WGPUCallbackMode_AllowProcessEvents;
    callback.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void *userdata, void *) {
        std::unique_ptr<Pending> pending(static_cast<Pending *>(userdata));
        if (status != WGPUMapAsyncStatus_Success) {
            IPR_REPORT_ERROR("WebGPU", "mapping a readback buffer failed: ", string(message));
            pending->completion(std::nullopt);
            return;
        }
        const auto *bytes = static_cast<const uint8_t *>(wgpuBufferGetConstMappedRange(pending->buffer.get(), 0, pending->size));
        if (!bytes) {
            wgpuBufferUnmap(pending->buffer.get());
            pending->completion(std::nullopt);
            return;
        }
        TextureContents &contents = pending->contents;
        const size_t packedRow = static_cast<size_t>(contents.width) * contents.bytesPerTexel;
        contents.bytes.resize(packedRow * contents.height);
        for (uint32_t row = 0; row < contents.height; ++row) {
            std::memcpy(contents.bytes.data() + row * packedRow, bytes + static_cast<size_t>(row) * pending->paddedRow, packedRow);
        }
        wgpuBufferUnmap(pending->buffer.get());
        pending->completion(std::move(contents));
    };
    callback.userdata1 = pending.release();
    wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, size, callback);
}

} // namespace ipr::webgpu
