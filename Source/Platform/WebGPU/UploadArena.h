//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/Handle.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::webgpu {

/// A piece of a frame's upload: where it lives on the GPU, and the host bytes to fill now.
struct UploadAllocation {
    WGPUBuffer buffer = nullptr;
    uint64_t bufferId = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint8_t *bytes = nullptr;

    explicit operator bool() const { return buffer != nullptr; }
};

/// The data a frame's draws read from buffers (composite instances, rounded clips, uniforms),
/// gathered while the frame is recorded and written to the GPU once before it is submitted
///. WebGPU has no inline vertex bytes, so this
/// replaces Metal's `setVertexBytes`.
///
/// Data lives in chunks: GPU buffers with a host copy of their size, so allocations never move and
/// draws can bind a chunk while later allocations land in it. `flush` writes each chunk's used range
/// with `wgpuQueueWriteBuffer`, which the queue orders after every earlier submission, so a chunk the
/// previous frame read is safely overwritten by the next one without a ring of buffers per frame in
/// flight.
class UploadArena {
public:
    /// `usage` is what the draws bind the data as; copy-destination is added. Without `hostWritten`
    /// the chunks are GPU-only scratch (a kernel's output): allocations have no host bytes and `flush`
    /// writes nothing.
    UploadArena(WGPUDevice device, WGPUBufferUsage usage, uint64_t chunkSize = 256 * 1024, bool hostWritten = true);
    UploadArena(const UploadArena &) = delete;
    UploadArena &operator=(const UploadArena &) = delete;

    /// `size` bytes at an offset that is a multiple of `alignment` (a power of two); empty (reported)
    /// when the buffer cannot be created.
    UploadAllocation allocate(uint64_t size, uint64_t alignment);
    /// Writes everything allocated since the last flush to the GPU. Call before submitting the
    /// commands that read it.
    void flush(WGPUQueue queue);
    /// Starts a frame: every chunk is free again.
    void reset();
    /// The GPU bytes the chunks hold.
    uint64_t residentBytes() const;

private:
    struct Chunk {
        BufferHandle buffer;
        uint64_t id = 0;
        std::unique_ptr<uint8_t[]> staging;
        uint64_t capacity = 0;
        uint64_t used = 0;
        uint64_t flushed = 0;
    };

    WGPUDevice device_;
    WGPUBufferUsage usage_;
    uint64_t chunkSize_;
    bool hostWritten_;
    std::vector<Chunk> chunks_;
    /// The chunk allocations come from; earlier ones are full.
    size_t current_ = 0;
};

} // namespace ipr::webgpu
