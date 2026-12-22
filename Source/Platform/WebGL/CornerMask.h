//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CornerMask/CornerMaskDraw.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/UploadArena.h"
#include <array>
#include <cstdint>
#include <vector>

namespace ipr::webgl {

/// The parameters of the restore in `Shaders/CornerMask.glsl` (Metal's `shader::CornerMaskParameters` with the
/// projection) in `std140`.
struct CornerMaskParameters {
    std::array<float, 4> projection{};
    std::array<float, 2> blend{};
    uint32_t continuous = 0;
    uint32_t clampsCoordinates = 0;
};
static_assert(sizeof(CornerMaskParameters) == 32, "std140's layout of CornerMaskParameters");

/// A rounded-clip container's corner mask on the packed route, the general form for a backend without
/// programmable blending (`CornerMaskRestore::twoDraw`): the save pass and the two-draw restore of
/// `Shaders/CornerMask.glsl` (Metal's `saveCornerRegions` and `drawCornerMaskRestore`).
class CornerMaskPrograms {
public:
    explicit CornerMaskPrograms(Device &device);
    ~CornerMaskPrograms();
    CornerMaskPrograms(const CornerMaskPrograms &) = delete;
    CornerMaskPrograms &operator=(const CornerMaskPrograms &) = delete;

    /// Whether the save and both restore programs can draw into `format`.
    bool hasPrograms(TextureFormat format);
    void prepareAsync(ProgramPreparation &preparation);
    /// Records the save: `saved` cleared, then each region's part of it taking the `destination` texels it
    /// covers.
    bool recordSave(
        FrameEncoder &encoder,
        UploadArena &uploads,
        const rendering::SurfaceRef &destination,
        const rendering::SurfaceRef &saved,
        const std::vector<rendering::CornerMaskSave> &saves
    );
    /// Records the two-draw restore into the open draw operation `operation` on the destination.
    bool recordRestore(
        FrameEncoder &encoder,
        size_t operation,
        UploadArena &uploads,
        UploadArena &indices,
        const rendering::CornerMaskDraw &draw,
        const rendering::SurfaceRef &saved,
        TextureFormat format
    );

private:
    enum class Kind : uint32_t {
        save,
        multiply,
        add,
    };
    Program *program(Kind kind);

    Device &device_;
    ProgramCache programs_;
    GLuint saveArray_ = 0;
    GLuint restoreArray_ = 0;
};

} // namespace ipr::webgl
