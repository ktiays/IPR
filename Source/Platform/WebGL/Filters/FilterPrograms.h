//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/RenderContent.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/UploadArena.h"
#include <array>
#include <cstdint>
#include <span>

namespace ipr::webgl {

/// Metal's `shader::InputRegion` in `std140`: how a pass reads an entry's region.
struct InputRegionData {
    std::array<float, 4> atlasRect{};
    std::array<float, 4> sampleRect{};
    std::array<float, 2> frameMin{};
    std::array<float, 2> frameMax{};
};
static_assert(sizeof(InputRegionData) == 48, "std140's layout of InputRegion");

/// The region `content` covers, expressed for a pass at `renderScale` (Metal's `contentRegion`): the frame in
/// target pixels, the atlas and sample rects normalized. False when it covers no pixel.
bool inputRegion(const rendering::RenderContent &content, double renderScale, InputRegionData &region);

/// The passes of `Shaders/Filters.glsl`: the color-matrix node and the pointwise filters, each a full-screen
/// draw over the frame's raster into a surface of its own, one program per kind.
class FilterPrograms {
public:
    enum class Kind : uint32_t {
        colorMatrix,
        opacityPair,
        alphaThreshold,
        alphaSmoothThreshold,
        displacementMap,
        vibrantColorMatrix,
        luminanceCurveMap,
        chromaticAberration,
        luminanceColorMap,
        luminanceCurveColorMatrix,
    };
    static constexpr uint32_t kKindCount = 10;

    explicit FilterPrograms(Device &device);
    ~FilterPrograms();
    FilterPrograms(const FilterPrograms &) = delete;
    FilterPrograms &operator=(const FilterPrograms &) = delete;

    /// Whether the pass of `kind` can draw into `format`.
    bool hasProgram(Kind kind, TextureFormat format);
    void prepareAsync(ProgramPreparation &preparation);

    struct BatchItem {
        rendering::SurfaceRef input;
        rendering::SurfaceRef secondary;
        std::span<const uint8_t> parameters;
        std::array<uint32_t, 4> viewport{};
    };

    /// Records the pass of `kind` into the cleared `output`, as `webgpu::FilterPipelines::record`. False
    /// (nothing recorded) without a program or upload memory.
    bool record(
        Kind kind,
        FrameEncoder &encoder,
        UploadArena &uploads,
        const rendering::SurfaceRef &output,
        const rendering::SurfaceRef &input,
        const rendering::SurfaceRef &secondary,
        std::span<const uint8_t> parameters
    );
    /// Records `items` of `kind` into the cleared `output` in one pass, each item restricted to its viewport
    /// and scissor rectangle.
    bool recordBatch(
        Kind kind,
        FrameEncoder &encoder,
        UploadArena &uploads,
        const rendering::SurfaceRef &output,
        std::span<const BatchItem> items
    );

private:
    Program *program(Kind kind);

    Device &device_;
    ProgramCache programs_;
    GLuint sampler_ = 0;
};

} // namespace ipr::webgl
