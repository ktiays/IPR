//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CompositeDraw.h"
#include "WebGL/FrameEncoder.h"
#include "WebGL/Program.h"
#include "WebGL/UploadArena.h"
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace ipr::webgl {

/// One composite instance as `Shaders/Composite.glsl` reads it from instance-stepped attributes, the layout
/// of `webgpu::CompositeInstanceData`. All rects are (minX, minY, maxX, maxY).
struct CompositeInstanceData {
    std::array<float, 4> atlasRect;
    std::array<float, 4> sampleRect;
    std::array<float, 4> positionRect;
    std::array<float, 4> pieceRect;
    std::array<float, 4> pixelMap;
    std::array<float, 4> edgeCoverage;
    std::array<float, 4> tint;
    std::array<float, 2> localSize;
    float opacity;
    uint32_t clipOffset;
    uint32_t clipCount;
};
static_assert(sizeof(CompositeInstanceData) == 132, "the composite vertex layout");

/// One rounded clip as `Shaders/RoundedClipCoverage.glsl` reads it: nine RGBA32F texels of the frame's clip
/// table. The last texel holds the continuous flag and the mask region count as floats, so no integer bit
/// pattern passes through a float texture.
struct RoundedClipData {
    std::array<float, 4> bounds;
    std::array<float, 4> radii;
    std::array<float, 4> blendX;
    std::array<float, 4> blendY;
    std::array<std::array<float, 4>, 4> maskRegions;
    float continuous;
    float maskRegionCount;
    std::array<float, 2> scale;
};
static_assert(sizeof(RoundedClipData) == 144, "nine texels per clip");

/// The parameters of a shadow batch as `Shaders/ShadowComposite.glsl` reads them, in `std140`, the layout of
/// `webgpu::ShadowParameters`.
struct ShadowParameters {
    std::array<float, 4> color;
    std::array<float, 8> coefficients;
    std::array<float, 4> sourceRect;
    uint32_t kind;
    uint32_t inverted;
    uint32_t punchout;
    uint32_t sourceKind;
    std::array<float, 4> sourceParameters;
    std::array<float, 4> meshTransform;
};
static_assert(sizeof(ShadowParameters) == 112, "std140's layout of ShadowParameters");

/// One clip's shader data, its scale divided by `divisor` (Metal's `roundedClipData`).
RoundedClipData roundedClipData(const rendering::RoundedClip &clip, double divisorX = 1, double divisorY = 1);

/// The rounded clips of a frame in one `GL_RGBA32F` data texture, 1024 texels wide: WebGL 2 has no storage buffers, and a texture holds any
/// number of clips without splitting a run at a uniform block's size. Clips are appended while the frame is
/// recorded, their indices absolute in the table, and written once before its commands run.
class ClipTable {
public:
    ClipTable() = default;
    ~ClipTable();
    ClipTable(const ClipTable &) = delete;
    ClipTable &operator=(const ClipTable &) = delete;

    /// Appends `clips`; returns the index of the first.
    uint32_t append(std::span<const RoundedClipData> clips);
    uint32_t count() const { return static_cast<uint32_t>(clips_.size()); }
    /// Writes the frame's clips into the texture, growing it when they do not fit.
    void flush();
    void reset() { clips_.clear(); }
    /// The data texture, bound by draws that evaluate clips; never null after `flush` or `prepare`.
    GLuint texture() const { return texture_; }
    void prepare();

private:
    std::vector<RoundedClipData> clips_;
    GLuint texture_ = 0;
    uint32_t rows_ = 0;
};

/// Units every composite program samples at: the source at 0 and the clip table at 1; a shadow's
/// punchout, a mask or the gradient's noise at 2; a shadow's Gaussian lookup at 3.
constexpr uint32_t kSourceUnit = 0;
constexpr uint32_t kClipUnit = 1;
constexpr uint32_t kSecondaryUnit = 2;
constexpr uint32_t kGaussianUnit = 3;
/// The uniform block bindings of the composite programs: the batch's parameters, and an SDF effect's input
/// size.
constexpr uint32_t kParameterBinding = 0;
constexpr uint32_t kInputSizeBinding = 1;

/// Blend state for a compositing mode (`webgpu::compositeBlend`).
BlendState compositeBlend(CompositingMode mode);

/// The composite programs: one program
/// per variant and solid fill, chosen with `#define`s, and the shadow, color-matrix, gradient, mask and
/// SDF-effect programs. A GL program serves every target format and compositing mode; the blend is set per
/// draw. Also the content samplers, the textures solid fills and gradients bind, and the vertex array
/// objects instances are read through.
class CompositePrograms {
public:
    explicit CompositePrograms(Device &device);
    ~CompositePrograms();
    CompositePrograms(const CompositePrograms &) = delete;
    CompositePrograms &operator=(const CompositePrograms &) = delete;

    /// Links the common composite programs synchronously ahead of the first frame.
    bool prepare();
    /// Starts linking every composite program and warms the samplers and static textures.
    void prepareAsync(ProgramPreparation &preparation);

    /// The program of a base batch; null when it does not link (reported).
    Program *program(rendering::CompositeVariant variant, bool solid);
    Program *shadowProgram(bool mesh);
    Program *colorMatrixProgram();
    Program *gradientProgram();
    Program *maskedProgram();
    /// The program of one operation of an SDF effect drawn in the destination (`kind` as
    /// `SDFEffectOperationData::kind`).
    Program *sdfEffectProgram(uint32_t kind);

    /// Clamp-to-edge sampling with a content's filters, as `webgpu::CompositePipelines::sampler`.
    GLuint sampler(ContentFilter minification, ContentFilter magnification, bool mipmapped);
    /// The rectangle shadow's Gaussian lookup sampler: linear with mipmaps, anisotropy 8.
    GLuint gaussianSampler();
    /// Linear sampling that repeats: a conic gradient's colour map.
    GLuint repeatingSampler();
    /// A transparent 1 × 1 texture for the source a solid fill binds but does not sample.
    GLuint transparentTexture();
    /// The gradient dither's noise tile (`rendering::gradientNoiseTexels`), 32 × 32.
    GLuint gradientNoiseTexture();
    /// The vertex array that reads composite instances, and the one that reads a shadow mesh with them.
    GLuint instanceArray() const { return instanceArray_; }
    GLuint meshArray() const { return meshArray_; }

    Device &device() { return device_; }

private:
    using Builder = ProgramCache::Builder;
    Builder baseBuilder(rendering::CompositeVariant variant, bool solid) const;
    Builder shadowBuilder(bool mesh) const;
    Builder extendedBuilder(const char *label, const char *module, const char *dependency) const;
    Builder sdfEffectBuilder(uint32_t kind) const;

    Device &device_;
    ProgramCache programs_;
    std::array<GLuint, 8> samplers_{};
    GLuint gaussianSampler_ = 0;
    GLuint repeatingSampler_ = 0;
    std::shared_ptr<Texture> transparent_;
    std::shared_ptr<Texture> gradientNoise_;
    GLuint instanceArray_ = 0;
    GLuint meshArray_ = 0;
};

/// Points the instance attributes of the bound vertex array at `offset` in `buffer` (a batch's first
/// instance: WebGL 2 has no base instance).
void pointCompositeInstances(StateCache &state, GLuint buffer, uint64_t offset);

/// A composite run prepared for its pass: the draw that encodes it, and the surfaces it samples.
struct PreparedCompositeRun {
    RenderDraw draw;
    std::vector<rendering::SurfaceRef> reads;
    /// Batches this backend could not prepare (no program, texture or upload space); each is reported and
    /// left out of the draw.
    uint32_t unsupportedBatches = 0;
};

/// Prepares the draw of a composite run from the run alone (`webgpu::prepareCompositeRun`): each batch's
/// program, textures and samplers from its key, the instances packed from its entries in the run's
/// placement, and the clips appended to the frame's clip table, all written into `uploads` now and bound
/// when the pass runs.
PreparedCompositeRun prepareCompositeRun(
    const rendering::CompositeRun &run,
    std::span<const rendering::CompositeBatch> batches,
    TextureFormat format,
    CompositePrograms &programs,
    UploadArena &uploads,
    UploadArena &indices,
    ClipTable &clipTable
);

} // namespace ipr::webgl
