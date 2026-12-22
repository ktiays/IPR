//
//  Created by ktiays on 2026/11/24.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/GlassDraw.h"
#include "WebGL/Filters/BlurPassEncoder.h"
#include "WebGL/Filters/VariableBlur.h"
#include "WebGL/Program.h"
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace ipr::webgl {

/// Glass background and foreground optical programs (`Shaders/Glass.glsl`).
class GlassPrograms {
public:
    explicit GlassPrograms(Device &device);
    ~GlassPrograms();
    GlassPrograms(const GlassPrograms &) = delete;
    GlassPrograms &operator=(const GlassPrograms &) = delete;

    rendering::SurfaceRef drawBackground(
        BlurContext &context,
        VariableBlurPrograms &chains,
        const rendering::GlassBackgroundFilterDraw &draw,
        size_t width,
        size_t height,
        TextureFormat format,
        std::string &failure
    );

    rendering::SurfaceRef drawForeground(
        BlurContext &context,
        const rendering::GlassForegroundFilterDraw &draw,
        size_t width,
        size_t height,
        TextureFormat format,
        std::string &failure
    );

    void prepareAsync(ProgramPreparation &preparation);

private:
    enum class Kind : uint32_t {
        background,
        backgroundSDF,
        foreground,
        foregroundSDF,
    };

    Program *program(Kind kind);
    rendering::SurfaceRef record(
        BlurContext &context,
        Program *pass,
        const rendering::SurfaceRef &source,
        const rendering::SurfaceRef &shape,
        const std::vector<std::pair<uint32_t, UploadAllocation>> &blocks,
        size_t width,
        size_t height,
        TextureFormat format
    );

    Device &device_;
    ProgramCache programs_;
    GLuint mipmapLinear_ = 0;
    GLuint mipmapNearest_ = 0;
};

} // namespace ipr::webgl
