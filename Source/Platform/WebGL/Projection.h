//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "WebGL/Composite.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/UploadArena.h"
#include <array>
#include <cstdint>

namespace ipr::webgl {

/// The parameters of `Shaders/Projection.glsl` (Metal's `shader::ProjectionUniforms`) in `std140`, the layout of
/// `webgpu::ProjectionParameters` with the source's first clip in the frame's clip table in its padding.
struct ProjectionParameters {
    uint32_t roundedClipCount = 0;
    uint32_t clipOffset = 0;
    std::array<uint32_t, 2> padding{};
    std::array<float, 4> inverseX{};
    std::array<float, 4> inverseY{};
    std::array<float, 4> inverseW{};
    std::array<float, 4> sourceFrame{};
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    std::array<float, 4> clipRect{};
    std::array<float, 2> drawableSize{};
    std::array<float, 2> trailing{};
};
static_assert(sizeof(ProjectionParameters) == 144, "std140's layout of ProjectionParameters");

/// Perspective layers (`rendering::ProjectionDraw`, Metal's `encodeProjection`): one pass that clears the target
/// and draws the source through the inverse homography, its rounded clips applied.
class ProjectionPrograms {
public:
    explicit ProjectionPrograms(Device &device) : device_(device) {}
    ProjectionPrograms(const ProjectionPrograms &) = delete;
    ProjectionPrograms &operator=(const ProjectionPrograms &) = delete;

    /// The program; null when it does not link.
    Program *program();
    /// Whether the projection can draw into `format`.
    bool canDraw(TextureFormat format) { return isRenderable(format, device_.capabilities()) && program(); }
    void prepareAsync(ProgramPreparation &preparation);
    /// Records `draw` into `target`. False (nothing recorded) without a program, a source surface or upload
    /// memory.
    bool record(
        FrameEncoder &encoder,
        UploadArena &uploads,
        ClipTable &clips,
        CompositePrograms &samplers,
        const rendering::SurfaceRef &target,
        const rendering::ProjectionDraw &draw
    );

private:
    Device &device_;
    ProgramCache programs_;
};

} // namespace ipr::webgl
