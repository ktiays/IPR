//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameBuilder.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/Texture.h"
#include "WebGL/UploadArena.h"
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>

namespace ipr::webgl {

/// What a blur, a variable blur, a glass or an SDF field executes in: the frame's encoder and uploads, the
/// device, the frame's pool for its levels, chains and outputs, and the renderer's surface table.
struct BlurContext {
    FrameEncoder &encoder;
    UploadArena &uploads;
    Device &device;
    const DeviceCapabilities &capabilities;
    /// A pooled surface of at least this size, format and usage; null when none can be acquired.
    std::function<rendering::SurfaceRef(size_t width, size_t height, TextureFormat format, TextureUsage usage)> acquire;
    /// A pooled surface of exactly this size with a full mipmap chain.
    std::function<rendering::SurfaceRef(size_t width, size_t height, TextureFormat format, TextureUsage usage)> acquireMipmapped;
    std::function<void(const rendering::SurfaceRef &surface)> release;
    /// The surface of a texture that is not pooled (a view of a chain's levels).
    std::function<rendering::SurfaceRef(const std::shared_ptr<Texture> &texture)> surface;
};

/// A uniform block's bytes in the frame's uploads, aligned for `glBindBufferRange` and padded to 16 bytes;
/// empty when the arena has no memory.
UploadAllocation uploadUniforms(UploadArena &uploads, const DeviceCapabilities &capabilities, const void *bytes, size_t size);

/// Programs of `Shaders/Blur.glsl`: render-form blur passes, upsampling, and blur source preparation.
/// A GL program serves every target format.
class BlurPrograms {
public:
    explicit BlurPrograms(Device &device);
    ~BlurPrograms();
    BlurPrograms(const BlurPrograms &) = delete;
    BlurPrograms &operator=(const BlurPrograms &) = delete;

    /// The program running the fragment function `fragment`; null when it does not link.
    Program *program(const char *fragment);
    /// The source preparation's program.
    Program *sourceProgram();
    void prepareAsync(ProgramPreparation &preparation);

    GLuint linearSampler() const { return linear_; }
    GLuint nearestSampler() const { return nearest_; }
    /// The vertex array of the pass vertices (`BlurVertex`), pointed at each draw's vertices.
    GLuint vertexArray() const { return vertexArray_; }
    Device &device() { return device_; }

private:
    Device &device_;
    ProgramCache programs_;
    std::unordered_map<std::string, uint64_t> keys_;
    GLuint linear_ = 0;
    GLuint nearest_ = 0;
    GLuint vertexArray_ = 0;
};

/// `FilterChainBackend::prepareBlurSource` (Metal's `prepareBlurSourceWithoutImageBlocks`): `input`'s pixels
/// over `bounds` drawn into a new pooled surface of `format` whose texel (0, 0) is `bounds`' origin,
/// transparent everywhere else, `kBlurSourceMargin` texels larger than `bounds` on each far side, as
/// `webgpu::prepareBlurSource`. Null when it cannot be recorded.
rendering::SurfaceRef prepareBlurSource(
    BlurPrograms &programs,
    BlurContext &context,
    const rendering::RenderContent &input,
    const rendering::PixelBounds &bounds,
    double renderScale,
    std::array<int32_t, 2> anchor,
    TextureFormat format
);

/// `FilterChainBackend::drawBlur` (Metal's `drawBlurSurface`): Core's pass sequence executed pass by pass in
/// the render form into a new pooled surface of the destination's size and format. Null, with `failure` set,
/// when a resource is missing or a pass is not executable; nothing is recorded then.
rendering::SurfaceRef drawBlur(BlurPrograms &programs, BlurContext &context, const rendering::BlurDraw &blur, std::string &failure);

struct BatchedBlurStageItem {
    const rendering::BlurPass *pass = nullptr;
    std::array<uint32_t, 2> readOrigin{};
    std::array<uint32_t, 4> writeViewport{};
};

/// Executes one render-form blur stage across a batch of independent cards packed into `readSurface` and
/// writing into their placed slots in cleared `writeSurface` in one pass.
bool encodeBlurBatchStage(
    BlurPrograms &programs,
    BlurContext &context,
    const rendering::SurfaceRef &readSurface,
    const rendering::SurfaceRef &writeSurface,
    std::span<const BatchedBlurStageItem> items,
    std::string &failure
);

} // namespace ipr::webgl
