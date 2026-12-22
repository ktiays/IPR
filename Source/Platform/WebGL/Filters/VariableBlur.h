//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/BackdropGroup.h"
#include "Rendering/VariableBlurRender.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/Filters/FilterPrograms.h"
#include "WebGL/Program.h"
#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace ipr::webgl {

/// How a chain's first level reads its input (Metal's `variableBlurCopyKernel` or
/// `variableBlurMirrorCopyKernel`).
struct VariableBlurChainSource {
    rendering::SurfaceRef input;
    InputRegionData region;
    /// When true (a backdrop group's chain), pixel indices mirror across the first and last valid
    /// texels; when false, samples outside the input frame are transparent.
    bool mirrored = false;
    std::array<float, 2> clampMin{};
    std::array<float, 2> clampMax{};
};

/// The programs of `Shaders/VariableBlur.glsl`: the fragment passes that build a variable blur's or a glass's
/// mip chain level by level, and the
/// variable blur's draw.
class VariableBlurPrograms {
public:
    explicit VariableBlurPrograms(Device &device);
    ~VariableBlurPrograms();
    VariableBlurPrograms(const VariableBlurPrograms &) = delete;
    VariableBlurPrograms &operator=(const VariableBlurPrograms &) = delete;

    /// The format of a chain for a destination format: `RGBA8` for 8-bit formats, `RGBA16Float` for float16.
    static TextureFormat chainFormat(TextureFormat format);

    /// Records the chain `layout` describes of `source`: its first level, then each further level the 13-tap
    /// downsample of the one above, written through per-level framebuffers with `GL_TEXTURE_BASE_LEVEL` and
    /// `GL_TEXTURE_MAX_LEVEL` narrowed to the level above. Its texture is pooled; the caller releases it.
    std::optional<rendering::BackdropChain> buildChain(
        BlurContext &context,
        const VariableBlurChainSource &source,
        const rendering::VariableBlurChain &layout,
        TextureFormat destinationFormat,
        std::string &failure
    );

    /// `FilterChainBackend::drawVariableBlur`: the chain of the draw's input, then the draw over a new pooled
    /// surface of `width` x `height`; a cleared one for a transparent draw. Null when it cannot be recorded.
    rendering::SurfaceRef draw(
        BlurContext &context,
        const rendering::VariableBlurDraw &draw,
        size_t width,
        size_t height,
        double renderScale,
        std::string &failure
    );

    void prepareAsync(ProgramPreparation &preparation);

private:
    enum class Kind : uint32_t {
        copy,
        mirrorCopy,
        downsample,
        draw,
    };

    Program *program(Kind kind);

    Device &device_;
    ProgramCache programs_;
    GLuint linear_ = 0;
    GLuint mipmap_ = 0;
};

} // namespace ipr::webgl
