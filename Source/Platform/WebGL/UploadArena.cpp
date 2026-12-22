//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/UploadArena.h"
#include "Diagnostics/Diagnostics.h"
#include "WebGL/StateCache.h"
#include <algorithm>

namespace ipr::webgl {

namespace {

uint64_t alignUp(uint64_t value, uint64_t alignment) {
    return (value + alignment - 1) & ~(alignment - 1);
}

} // namespace

UploadArena::UploadArena(Kind kind, uint64_t chunkSize) : kind_(kind), chunkSize_(chunkSize) {}

UploadArena::~UploadArena() {
    StateCache *state = StateCache::current();
    for (Chunk &chunk : chunks_) {
        if (chunk.buffer) {
            if (state) {
                state->forgetBuffer(chunk.buffer);
            }
            glDeleteBuffers(1, &chunk.buffer);
        }
    }
}

UploadAllocation UploadArena::allocate(uint64_t size, uint64_t alignment) {
    if (size == 0) {
        return {};
    }
    for (; current_ < chunks_.size(); ++current_) {
        Chunk &chunk = chunks_[current_];
        const uint64_t offset = alignUp(chunk.used, alignment);
        if (offset + size <= chunk.capacity) {
            chunk.used = offset + size;
            return {chunk.buffer, offset, size, chunk.staging.get() + offset};
        }
    }
    Chunk chunk;
    chunk.capacity = alignUp(std::max(chunkSize_, size), 16);
    glGenBuffers(1, &chunk.buffer);
    if (!chunk.buffer) {
        IPR_REPORT_ERROR("WebGL", "could not create a ", chunk.capacity, "-byte upload buffer");
        return {};
    }
    // The buffer's first binding fixes its kind in WebGL: an index buffer is bound as one from the start.
    // Element array bindings belong to the vertex array object, so none is bound while it is made.
    if (kind_ == Kind::index) {
        if (StateCache *state = StateCache::current()) {
            state->bindVertexArray(0);
        } else {
            glBindVertexArray(0);
        }
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, chunk.buffer);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(chunk.capacity), nullptr, GL_STREAM_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    } else {
        if (StateCache *state = StateCache::current()) {
            state->bindArrayBuffer(chunk.buffer);
        } else {
            glBindBuffer(GL_ARRAY_BUFFER, chunk.buffer);
        }
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(chunk.capacity), nullptr, GL_STREAM_DRAW);
    }
    chunk.staging = std::make_unique<uint8_t[]>(chunk.capacity);
    chunk.used = size;
    chunks_.push_back(std::move(chunk));
    current_ = chunks_.size() - 1;
    Chunk &added = chunks_.back();
    return {added.buffer, 0, size, added.staging.get()};
}

void UploadArena::flush() {
    for (Chunk &chunk : chunks_) {
        if (chunk.used == 0 || chunk.flushed) {
            continue;
        }
        // COPY_WRITE_BUFFER takes buffers of either kind and is no vertex array state.
        glBindBuffer(GL_COPY_WRITE_BUFFER, chunk.buffer);
        glBufferSubData(GL_COPY_WRITE_BUFFER, 0, static_cast<GLsizeiptr>(alignUp(chunk.used, 4)), chunk.staging.get());
        chunk.flushed = true;
    }
    glBindBuffer(GL_COPY_WRITE_BUFFER, 0);
}

void UploadArena::reset() {
    for (Chunk &chunk : chunks_) {
        chunk.used = 0;
        chunk.flushed = false;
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

} // namespace ipr::webgl
