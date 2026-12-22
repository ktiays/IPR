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

/// The parameters of `Shaders/MeshDraw.glsl` (Metal's `shader::MeshUniforms`) in `std140`.
struct MeshParameters {
    std::array<std::array<float, 4>, 4> matrix{};
    std::array<float, 4> textureClamp{};
    std::array<std::array<float, 4>, 4> clipPlanes{};
    uint32_t clipPlaneCount = 0;
    std::array<uint32_t, 3> padding{};
};
static_assert(sizeof(MeshParameters) == 160, "std140's layout of MeshParameters");

/// A vertex of `Shaders/MeshDraw.glsl` (Metal's `shader::MeshVertex`): a homogeneous position and a texture
/// coordinate, read from vertex attributes.
struct MeshVertexData {
    std::array<float, 4> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 2> padding{};
};
static_assert(sizeof(MeshVertexData) == 32, "the layout of the mesh's vertex attributes");

/// Meshed layers (`rendering::MeshDraw`, Metal's `encodeMesh`): one pass that clears the target and draws the
/// mesh's triangles over the group, blended premultiplied source over, within the draw's scissor.
class MeshPrograms {
public:
    explicit MeshPrograms(Device &device);
    ~MeshPrograms();
    MeshPrograms(const MeshPrograms &) = delete;
    MeshPrograms &operator=(const MeshPrograms &) = delete;

    Program *program();
    /// Whether the mesh can draw into `format`, which it blends onto.
    bool canDraw(TextureFormat format) { return supportsBlending(format, device_.capabilities()) && program(); }
    void prepareAsync(ProgramPreparation &preparation);
    bool record(
        FrameEncoder &encoder,
        UploadArena &uploads,
        CompositePrograms &samplers,
        const rendering::SurfaceRef &target,
        const rendering::MeshDraw &draw
    );

private:
    Device &device_;
    ProgramCache programs_;
    GLuint vertexArray_ = 0;
};

} // namespace ipr::webgl
