//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SurfaceRegistry.h"
#include "Vulkan/Device.h"
#include "Vulkan/UploadArena.h"
#include <cstdint>
#include <optional>
#include <vector>

namespace ipr::vulkan {

class FrameEncoder;

/// Stages host pixel rasters into host-coherent `UploadArena` slices and records buffer-to-image
/// copies into target surfaces.
class StagingUploads {
public:
    struct StagedCopy {
        BufferAllocation buffer;
        rendering::SurfaceRef destination;
        uint32_t destinationX = 0;
        uint32_t destinationY = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t mipLevel = 0;
    };

    StagingUploads(Device &device, UploadArena &arena);

    /// Copies `bytes` (`width * height * texelBytes` tightly packed) into `arena_` and returns a
    /// `StagedCopy` ready for `recordCopies`.
    std::optional<StagedCopy> stage(
        const void *bytes,
        uint32_t width,
        uint32_t height,
        uint32_t texelBytes,
        const rendering::SurfaceRef &destination,
        uint32_t destinationX = 0,
        uint32_t destinationY = 0,
        uint32_t mipLevel = 0
    );

    /// Records one native blit operation on `encoder` copying `copies` into their destinations.
    static bool recordCopies(FrameEncoder &encoder, std::vector<StagedCopy> copies);

private:
    Device &device_;
    UploadArena &arena_;
};

} // namespace ipr::vulkan
