//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "WebGL/Program.h"
#include "WebGL/StateCache.h"
#include "WebGL/Texture.h"

namespace ipr::webgl {

/// Generates a texture's mipmaps (`BlitStepKind::generateMipmaps`) as `webgpu::MipmapGenerator` does: one pass
/// per level reading the level above with `texelFetch` (`Shaders/Mipmap.glsl`), so odd edges clamp identically
/// and 32-bit float textures need no linear filtering. While a level is drawn, the texture's sampled range is
/// narrowed to the level above, which keeps the attachment outside it as GL ES 3.0's feedback rules require.
class MipmapGenerator {
public:
    explicit MipmapGenerator(Device &device) : device_(device) {}
    MipmapGenerator(const MipmapGenerator &) = delete;
    MipmapGenerator &operator=(const MipmapGenerator &) = delete;

    void prepareAsync(ProgramPreparation &preparation);
    /// Fills every level of `texture` below level 0. False when it has no levels to fill, cannot be rendered
    /// into, or the program does not link.
    bool encode(StateCache &state, Texture &texture);

private:
    Program *program();

    Device &device_;
    ProgramCache programs_;
};

} // namespace ipr::webgl
