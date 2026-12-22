//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/SDFDraw.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ipr::webgl {

/// One effect operation's draw: its effect's index (glass displacement, key-fill highlight, diffuse key-fill
/// highlight, visualization) and its uniforms in `std140`, the field read first.
struct SDFEffectOperationData {
    uint32_t kind = 0;
    std::vector<uint8_t> uniforms;
};

/// Core's effect draws in the effect programs' layout (Metal's `encodeSDFEffectDraws`).
std::vector<SDFEffectOperationData> sdfEffectOperations(const rendering::SDFEffectDraws &draws);

/// The SDF field draws and the full-screen effects (`Shaders/SDFField.glsl`; `webgpu::SDFFieldPipelines`).
class SDFFieldPrograms {
public:
    explicit SDFFieldPrograms(Device &device);
    ~SDFFieldPrograms();
    SDFFieldPrograms(const SDFFieldPrograms &) = delete;
    SDFFieldPrograms &operator=(const SDFFieldPrograms &) = delete;

    /// `RasterExecution::drawSDFField` (Metal's `drawSDFField`): the target cleared, then each element in drawing
    /// order within the field's scissor, its corner cells then its box cells. A union or a subtraction reads the
    /// field drawn before it from a copy, made after ending the pass and before reopening it, loading: Metal's
    /// route without programmable blending. False, with `failure` set, when a resource is missing.
    bool drawField(BlurContext &context, const rendering::SDFFieldDraw &draw, const rendering::SurfaceRef &target, std::string &failure);

    /// `RasterExecution::drawSDFEffect` (Metal's `drawSDFEffect`): every operation drawn full-screen over a cleared
    /// surface of `width` × `height` in `draws.format`, within `scissor`, blending source-over when `draws.blends`.
    /// `placeholder` is bound for an inlined field, which has no surface. Null, with `failure` set, when a resource
    /// is missing.
    rendering::SurfaceRef drawEffect(
        BlurContext &context,
        const rendering::SDFEffectDraws &draws,
        const rendering::RenderContent &field,
        const std::array<uint32_t, 4> &scissor,
        size_t width,
        size_t height,
        GLuint placeholder,
        std::string &failure
    );

    void prepareAsync(ProgramPreparation &preparation);

private:
    enum class ElementFragment : uint32_t {
        write,
        unionTexture,
        subtractionTexture,
    };

    Program *elementProgram(ElementFragment fragment);
    Program *effectProgram(uint32_t kind);

    Device &device_;
    ProgramCache programs_;
    GLuint vertexArray_ = 0;
};

} // namespace ipr::webgl
