//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGL/GL.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace ipr::webgl {

/// A piece of a frame's upload: where it lives on the GPU, and the host bytes to fill now.
struct UploadAllocation {
    GLuint buffer = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    uint8_t *bytes = nullptr;

    explicit operator bool() const { return buffer != 0; }
};

/// The data a frame's draws read from buffers (composite instances, uniform blocks, mesh vertices),
/// gathered while the frame is recorded and written to the GPU once before its commands run, as in
/// `webgpu::UploadArena`.
///
/// Data lives in chunks: GL buffers with a host copy of their size, so allocations never move. `flush`
/// writes each used chunk's used range with one `glBufferSubData`, which the context orders after the
/// previous frame's draws that read the chunk. Index data lives in an arena of its own: WebGL forbids
/// binding an element array buffer to any other target.
class UploadArena {
public:
    enum class Kind {
        /// Uniform blocks and vertex attributes.
        data,
        /// Element indices.
        index,
    };

    explicit UploadArena(Kind kind, uint64_t chunkSize = 256 * 1024);
    ~UploadArena();
    UploadArena(const UploadArena &) = delete;
    UploadArena &operator=(const UploadArena &) = delete;

    /// `size` bytes at an offset that is a multiple of `alignment` (a power of two); empty (reported)
    /// when the buffer cannot be created.
    UploadAllocation allocate(uint64_t size, uint64_t alignment);
    /// Writes everything allocated since the last reset to the GPU. Call before the commands that read it.
    void flush();
    /// Starts a frame: every chunk is free again.
    void reset();
    uint64_t residentBytes() const;

private:
    struct Chunk {
        GLuint buffer = 0;
        std::unique_ptr<uint8_t[]> staging;
        uint64_t capacity = 0;
        uint64_t used = 0;
        bool flushed = false;
    };

    Kind kind_;
    uint64_t chunkSize_;
    std::vector<Chunk> chunks_;
    size_t current_ = 0;
};

} // namespace ipr::webgl
