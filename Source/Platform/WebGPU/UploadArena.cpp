//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/UploadArena.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>
#include <atomic>

namespace ipr::webgpu {

namespace {

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

uint64_t nextUploadBufferId() {
    static std::atomic<uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

} // namespace

UploadArena::UploadArena(WGPUDevice device, WGPUBufferUsage usage, uint64_t chunkSize, bool hostWritten)
    : device_(device), usage_(hostWritten ? usage | WGPUBufferUsage_CopyDst : usage), chunkSize_(chunkSize), hostWritten_(hostWritten) {}

UploadAllocation UploadArena::allocate(uint64_t size, uint64_t alignment) {
    if (size == 0) {
        return {};
    }
    for (; current_ < chunks_.size(); ++current_) {
        Chunk &chunk = chunks_[current_];
        const uint64_t offset = alignUp(chunk.used, alignment);
        if (offset + size <= chunk.capacity) {
            chunk.used = offset + size;
            return {chunk.buffer.get(), chunk.id, offset, size, chunk.staging ? chunk.staging.get() + offset : nullptr};
        }
    }
    // A new chunk, large enough for an allocation bigger than the usual chunk. `writeBuffer` copies
    // multiples of four bytes.
    Chunk chunk;
    chunk.capacity = alignUp(std::max(chunkSize_, size), 4);
    WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR frame uploads");
    descriptor.usage = usage_;
    descriptor.size = chunk.capacity;
    chunk.buffer = BufferHandle(wgpuDeviceCreateBuffer(device_, &descriptor));
    if (!chunk.buffer) {
        IPR_REPORT_ERROR("WebGPU", "could not create a ", chunk.capacity, "-byte upload buffer");
        return {};
    }
    chunk.id = nextUploadBufferId();
    if (hostWritten_) {
        chunk.staging = std::make_unique<uint8_t[]>(chunk.capacity);
    }
    chunk.used = size;
    chunks_.push_back(std::move(chunk));
    current_ = chunks_.size() - 1;
    Chunk &added = chunks_.back();
    return {added.buffer.get(), added.id, 0, size, added.staging ? added.staging.get() : nullptr};
}

void UploadArena::flush(WGPUQueue queue) {
    for (Chunk &chunk : chunks_) {
        if (chunk.staging && chunk.used > chunk.flushed) {
            const uint64_t begin = chunk.flushed & ~uint64_t{3};
            const uint64_t end = alignUp(chunk.used, 4);
            wgpuQueueWriteBuffer(queue, chunk.buffer.get(), begin, chunk.staging.get() + begin, end - begin);
            chunk.flushed = chunk.used;
        }
    }
}

void UploadArena::reset() {
    for (Chunk &chunk : chunks_) {
        chunk.used = 0;
        chunk.flushed = 0;
    }
    current_ = 0;
}

uint64_t UploadArena::residentBytes() const {
    uint64_t bytes = 0;
    for (const Chunk &chunk : chunks_) {
        bytes += chunk.capacity;
    }
    return bytes;
}

} // namespace ipr::webgpu
