//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/UploadArena.h"
#include <cstdint>

namespace ipr::webgl {

/// Render-form backdrop capture copy programs (`Shaders/BackdropCopy.glsl`), selecting direct copy,
/// 4-tap downsample, or 16-tap downsample according to `BackdropDownsampleMode`.
class BackdropCopyPrograms {
public:
    explicit BackdropCopyPrograms(Device &device);
    ~BackdropCopyPrograms();
    BackdropCopyPrograms(const BackdropCopyPrograms &) = delete;
    BackdropCopyPrograms &operator=(const BackdropCopyPrograms &) = delete;

    void prepareAsync(ProgramPreparation &preparation);
    /// Records `copy`. False (nothing recorded) when its form is not the render form, a surface or program is
    /// missing, or upload memory is exhausted.
    bool record(FrameEncoder &encoder, UploadArena &uploads, const rendering::BackdropCopy &copy);

private:
    Program *program(rendering::BackdropDownsampleMode mode);

    Device &device_;
    ProgramCache programs_;
    GLuint linear_ = 0;
    GLuint nearest_ = 0;
    GLuint vertexArray_ = 0;
};

} // namespace ipr::webgl
