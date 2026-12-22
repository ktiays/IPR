//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGPU/SurfaceTable.h"
#include "WebGPU/Texture.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::webgpu {

/// Host pixels on their way into textures the frame's commands write (atlas slots), as Metal's staging
/// textures are. `upload` writes the pixels into a staging page at once (`wgpuQueueWriteTexture`), and
/// the frame copies them from there with a blit, so the write lands in the frame's order: after the
/// slot clears and moves recorded before it. A write into the destination itself would run before the
/// frame's commands, under them.
///
/// Pages belong to the renderer, never to the texture pool, and serve one frame each: the pool may
/// hand a texture to two uses in one frame, and a queue write would run before both. A page is reused
/// in a later frame, whose writes the queue orders after the earlier frame's reads.
class StagingUploads {
public:
    struct Placement {
        rendering::SurfaceRef page;
        uint32_t x = 0;
        uint32_t y = 0;
    };

    StagingUploads(WGPUDevice device, WGPUQueue queue, SurfaceTable &surfaces, uint32_t pageSize = 2048);
    StagingUploads(const StagingUploads &) = delete;
    StagingUploads &operator=(const StagingUploads &) = delete;

    /// Writes `width` × `height` top-down BGRA8 `pixels` into a page and returns where; empty
    /// (reported) when no page can be created.
    std::optional<Placement> upload(const uint8_t *pixels, uint32_t width, uint32_t height);
    /// Ends a frame: its pages serve the next one.
    void endFrame();
    uint64_t residentBytes() const;

private:
    struct Page {
        std::shared_ptr<Texture> texture;
        rendering::SurfaceRef surface;
    };
    std::shared_ptr<Texture> createPage(uint32_t width, uint32_t height);

    WGPUDevice device_;
    WGPUQueue queue_;
    SurfaceTable &surfaces_;
    uint32_t pageSize_;
    /// Shared pages; those before `current_` are full this frame.
    std::vector<Page> pages_;
    size_t current_ = 0;
    /// The shelf being filled in the current page: its top, height and next free column.
    uint32_t shelfY_ = 0;
    uint32_t shelfHeight_ = 0;
    uint32_t shelfX_ = 0;
    /// Pages made for one upload larger than a shared page; dropped at the frame's end.
    std::vector<Page> dedicated_;
};

} // namespace ipr::webgpu
