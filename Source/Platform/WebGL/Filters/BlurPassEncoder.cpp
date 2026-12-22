//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/Filters/BlurPassEncoder.h"
#include "Rendering/GaussianBlurRender.h"
#include "WebGL/Filters/FilterPrograms.h"
#include "WebGL/ShaderSources.h"
#include "WebGL/Texture.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <optional>
#include <vector>

namespace ipr::webgl {

using rendering::BlurPass;
using rendering::BlurPassKind;
using rendering::BlurPassSequence;
using rendering::BlurPassTarget;
using rendering::PixelBounds;
using rendering::SurfaceRef;

namespace {

constexpr uint32_t kReadUnit = 0;
constexpr uint32_t kKeptUnit = 1;
constexpr uint32_t kVertexBinding = 0;
constexpr uint32_t kFragmentBinding = 1;
constexpr uint32_t kSourceBinding = 2;

// `Shaders/Blur.glsl`'s structures (the layouts of the WebGPU backend's).
struct BlurVertex {
    std::array<float, 2> position{};
    std::array<float, 2> texcoord{};
    std::array<float, 2> sourceTexcoord{};
};
static_assert(sizeof(BlurVertex) == 24, "the layout of the blur's vertex attributes");

struct BlurVertexUniforms {
    std::array<float, 4> projection{};
    std::array<float, 2> textureScale{};
    std::array<float, 2> sourceTextureScale{};
};
static_assert(sizeof(BlurVertexUniforms) == 32, "std140's layout of BlurVertexUniforms");

/// The offsets are eight vec2s packed in four vec4s (`offsetPairs`): the bytes WGSL's array of vec2 has.
struct BlurFragmentUniforms {
    std::array<float, 16> offset{};
    std::array<float, 8> weight{};
    std::array<float, 4> color{};
    float divide = 0;
    float edrScale = 1;
    int32_t pairCount = 0;
    int32_t hasCenter = 0;
};
static_assert(sizeof(BlurFragmentUniforms) == 128, "std140's layout of BlurFragmentUniforms");

struct BlurSourceUniforms {
    InputRegionData input;
    std::array<int32_t, 2> anchor{};
    std::array<int32_t, 2> targetOrigin{};
    std::array<int32_t, 2> targetSize{};
    std::array<int32_t, 2> padding{};
};
static_assert(sizeof(BlurSourceUniforms) == 80, "std140's layout of BlurSourceUniforms");

constexpr int kSourceLevel = -1;

constexpr const char *kBlurFragments[] = {
    "blurSampleFragment",
    "blurClearEdgeFragment",
    "singlePassBlurFragment",
    "blurDownsample4Fragment",
    "blurDownsample8Fragment",
    "blurSeparableFragment",
    "blurUnpremultipliedUpsampleFragment",
    "blurShadowUpsampleFragment",
    "blurKeptSourceUpsampleFragment",
    "blurFieldResolveFragment",
};
constexpr uint64_t kSourceProgramKey = 1000;

ProgramCache::Builder blurBuilder(const char *fragment) {
    return [fragment]() {
        const std::string entry = std::string("IPR_BLUR_ENTRY ") + fragment;
        ProgramDescription description;
        description.label = fragment;
        description.vertex = shaderSource(false, {entry}, {kCommonShader, kSamplingShader, kBlurShader});
        description.fragment = shaderSource(true, {entry}, {kCommonShader, kSamplingShader, kBlurShader});
        description.samplers = {{"texture0", kReadUnit}, {"texture1", kKeptUnit}};
        description.blocks = {{"BlurVertexUniforms", kVertexBinding}, {"BlurFragmentUniforms", kFragmentBinding}};
        return description;
    };
}

ProgramCache::Builder sourceBuilder() {
    return []() {
        ProgramDescription description;
        description.label = "blur source";
        description.vertex = shaderSource(false, {"IPR_BLUR_SOURCE"}, {kCommonShader, kSamplingShader, kBlurShader});
        description.fragment = shaderSource(true, {"IPR_BLUR_SOURCE"}, {kCommonShader, kSamplingShader, kBlurShader});
        description.samplers = {{"texture0", kReadUnit}};
        description.blocks = {{"BlurSourceUniforms", kSourceBinding}};
        return description;
    };
}

UploadAllocation uploadVertices(BlurContext &context, const void *bytes, size_t size) {
    const UploadAllocation allocation = context.uploads.allocate((size + 3) & ~size_t{3}, 4);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

/// A surface of the blur as the sequence tracks it (Metal's `TrackedSurface`): its surface, its bounds and
/// whether anything has been drawn into it.
struct TrackedSurface {
    SurfaceRef surface;
    PixelBounds bounds;
    bool drawn = false;

    Texture *texture() const { return webgl::texture(surface); }
    int32_t allocatedWidth() const { return texture() ? static_cast<int32_t>(texture()->width()) : 0; }
    int32_t allocatedHeight() const { return texture() ? static_cast<int32_t>(texture()->height()) : 0; }
};

/// The projection of `surface` as (m0, m5, m12, m13): Metal's `surfaceProjection`, in WebGPU's clip space,
/// which the vertex shader flips into the offscreen convention.
std::array<float, 4> surfaceProjection(const TrackedSurface &surface) {
    const float bottom = static_cast<float>(surface.bounds.y);
    const float top = static_cast<float>(surface.allocatedHeight() + surface.bounds.y);
    const float left = static_cast<float>(surface.bounds.x);
    const float right = static_cast<float>(surface.allocatedWidth() + surface.bounds.x);
    const float sx = 1.0f / (right - left);
    const float sy = 1.0f / (top - bottom);
    return {2.0f * sx, -2.0f * sy, -(right + left) * sx, (top + bottom) * sy};
}

void appendQuad(
    std::vector<BlurVertex> &vertices,
    const std::array<float, 4> &rect,
    const std::array<float, 4> &texcoords,
    const std::array<float, 4> &sourceTexcoords = {}
) {
    const BlurVertex v0{{rect[0], rect[1]}, {texcoords[0], texcoords[1]}, {sourceTexcoords[0], sourceTexcoords[1]}};
    const BlurVertex v1{{rect[2], rect[1]}, {texcoords[2], texcoords[1]}, {sourceTexcoords[2], sourceTexcoords[1]}};
    const BlurVertex v2{{rect[0], rect[3]}, {texcoords[0], texcoords[3]}, {sourceTexcoords[0], sourceTexcoords[3]}};
    const BlurVertex v3{{rect[2], rect[3]}, {texcoords[2], texcoords[3]}, {sourceTexcoords[2], sourceTexcoords[3]}};
    vertices.push_back(v0);
    vertices.push_back(v1);
    vertices.push_back(v2);
    vertices.push_back(v2);
    vertices.push_back(v1);
    vertices.push_back(v3);
}

/// A scissor on a texture: x, y, width, height.
using Scissor = std::array<uint32_t, 4>;

/// One draw of a pass (Metal's `RenderDraw`): a program, its blend, its quads (six vertices each, each under its
/// scissor when given) and its fragment arguments.
struct PassDraw {
    Program *program = nullptr;
    bool sourceOver = false;
    std::vector<BlurVertex> vertices;
    std::vector<Scissor> scissors;
    BlurFragmentUniforms uniforms;
};

/// One encoded draw: its program, its vertices and uniforms in the frame's uploads, its scissors.
struct EncodedDraw {
    Program *program = nullptr;
    bool sourceOver = false;
    UploadAllocation vertices;
    UploadAllocation vertexUniforms;
    UploadAllocation fragmentUniforms;
    std::vector<Scissor> scissors;
    uint32_t quads = 0;
};

/// Runs `item` in the open pass: `read` at unit 0 (linear), `kept` at unit 1 (nearest).
void runEncodedDraw(
    StateCache &state,
    const DrawTarget &target,
    const EncodedDraw &item,
    BlurPrograms &programs,
    const SurfaceRef &read,
    const SurfaceRef &kept
) {
    state.useProgram(item.program->name());
    state.setBlend(item.sourceOver ? BlendState::factors(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA)
                                   : BlendState::disabled());
    texture(read)->bindForSampling(kReadUnit);
    state.bindSampler(kReadUnit, programs.linearSampler());
    texture(kept)->bindForSampling(kKeptUnit);
    state.bindSampler(kKeptUnit, programs.nearestSampler());
    state.bindUniformBuffer(kVertexBinding, item.vertexUniforms.buffer, static_cast<GLintptr>(item.vertexUniforms.offset),
        static_cast<GLsizeiptr>(item.vertexUniforms.size));
    state.bindUniformBuffer(kFragmentBinding, item.fragmentUniforms.buffer, static_cast<GLintptr>(item.fragmentUniforms.offset),
        static_cast<GLsizeiptr>(item.fragmentUniforms.size));
    state.bindVertexArray(programs.vertexArray());
    state.bindArrayBuffer(item.vertices.buffer);
    for (GLuint attribute = 0; attribute < 3; ++attribute) {
        glVertexAttribPointer(attribute, 2, GL_FLOAT, GL_FALSE, sizeof(BlurVertex),
            reinterpret_cast<const void *>(static_cast<uintptr_t>(item.vertices.offset + attribute * 8)));
    }
    if (item.scissors.empty()) {
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(6 * item.quads));
        return;
    }
    for (uint32_t quad = 0; quad < item.quads; ++quad) {
        const Scissor &scissor = item.scissors[quad];
        if (scissor[2] == 0 || scissor[3] == 0) {
            continue;
        }
        state.setScissor(static_cast<GLint>(scissor[0]), static_cast<GLint>(scissor[1]), static_cast<GLsizei>(scissor[2]),
            static_cast<GLsizei>(scissor[3]));
        glDrawArrays(GL_TRIANGLES, static_cast<GLint>(6 * quad), 6);
    }
    if (target.texture) {
        state.setScissor(0, 0, static_cast<GLsizei>(target.texture->width()), static_cast<GLsizei>(target.texture->height()));
    }
}

/// Executes one `BlurPassSequence` in the render form (`webgpu`'s `BlurSequenceEncoder`).
class BlurSequenceEncoder {
public:
    BlurSequenceEncoder(
        BlurPrograms &programs,
        BlurContext &context,
        const BlurPassSequence &sequence,
        TrackedSurface source,
        PixelBounds destinationBounds,
        TextureFormat destinationFormat,
        TextureFormat levelFormat,
        std::array<float, 4> color
    ) : programs_(programs),
        context_(context),
        sequence_(sequence),
        source_(std::move(source)),
        destination_{nullptr, destinationBounds, false},
        destinationFormat_(destinationFormat),
        levelFormat_(levelFormat),
        color_(color) {
        source_.drawn = true;
    }

    ~BlurSequenceEncoder() {
        for (const SurfaceRef &surface : acquired_) {
            context_.release(surface);
        }
        if (destination_.surface) {
            context_.release(destination_.surface);
        }
    }

    SurfaceRef takeDestination() {
        return std::move(destination_.surface);
    }

    bool encode(std::string &failure, bool mayReuseSource) {
        if (!source_.texture() || destinationFormat_ == TextureFormat::Undefined ||
            destination_.bounds.width < 1 || destination_.bounds.height < 1) {
            failure = "a resource is missing";
            return false;
        }
        if (!supported(failure)) {
            return false;
        }
        size_t first = 0;
        if (mayReuseSource && !sequence_.passes.empty() && canReadSourceLevel(sequence_.passes.front())) {
            const auto &copy = sequence_.passes.front();
            levels_[static_cast<size_t>(copy.writeLevel)] = source_;
            first = 1;
        }
        for (size_t index = first; index < sequence_.passes.size(); ++index) {
            const BlurPass &pass = sequence_.passes[index];
            if (!encodePass(pass, failure)) {
                return false;
            }
            if ((pass.readLevel == 0 || pass.readLevel == 1) && !levelStillReadAfter(index, pass.readLevel)) {
                TrackedSurface &consumed = levels_[static_cast<size_t>(pass.readLevel)];
                releaseAcquired(consumed.surface);
                consumed = {};
            }
        }
        if (sequence_.outcome == rendering::BlurOutcome::upsample && sequence_.upsample) {
            if (!encodeUpsample(*sequence_.upsample, failure)) {
                return false;
            }
        }
        if (!destination_.drawn) {
            if (!ensureDestination(failure)) {
                return false;
            }
            // Nothing reached the destination (an empty sequence): it is transparent.
            context_.encoder.endDraw(context_.encoder.beginDraw(
                {destination_.surface, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}}
            ));
        }
        return true;
    }

private:
    BlurPrograms &programs_;
    BlurContext &context_;
    const BlurPassSequence &sequence_;
    TrackedSurface source_;
    TrackedSurface destination_;
    std::array<TrackedSurface, 2> levels_;
    TextureFormat destinationFormat_ = TextureFormat::Undefined;
    TextureFormat levelFormat_ = TextureFormat::Undefined;
    std::array<float, 4> color_{1, 1, 1, 1};
    std::vector<SurfaceRef> acquired_;

    void releaseAcquired(SurfaceRef &surface) {
        if (!surface) {
            return;
        }
        auto it = std::find(acquired_.begin(), acquired_.end(), surface);
        if (it != acquired_.end()) {
            context_.release(*it);
            acquired_.erase(it);
        }
        surface.reset();
    }

    bool levelStillReadAfter(size_t passIndex, int level) const {
        for (size_t next = passIndex + 1; next < sequence_.passes.size(); ++next) {
            const BlurPass &future = sequence_.passes[next];
            if (future.readLevel == level) {
                return true;
            }
            if (future.target == BlurPassTarget::level && future.writeLevel == level) {
                return false;
            }
        }
        if (sequence_.outcome == rendering::BlurOutcome::upsample &&
            sequence_.upsample &&
            sequence_.upsample->readLevel == level) {
            return true;
        }
        return false;
    }

    bool ensureDestination(std::string &failure) {
        if (destination_.surface) {
            return true;
        }
        destination_.surface = context_.acquire(
            static_cast<size_t>(destination_.bounds.width),
            static_cast<size_t>(destination_.bounds.height),
            destinationFormat_,
            TextureUsage::RenderTarget | TextureUsage::ShaderRead
        );
        if (!destination_.surface) {
            failure = "the destination could not be allocated";
            return false;
        }
        return true;
    }

    TrackedSurface *surfaceAt(int level) {
        if (level == kSourceLevel) {
            return &source_;
        }
        if (level == 0 || level == 1) {
            return &levels_[static_cast<size_t>(level)];
        }
        return &destination_;
    }

    /// Whether every pass and the upsample are executable in the render form, checked before anything is
    /// recorded (Metal's `supported`, less the compute passes, which this form never receives).
    bool supported(std::string &failure) const {
        for (const BlurPass &pass : sequence_.passes) {
            switch (pass.kind) {
                case BlurPassKind::sourceToLinear:
                case BlurPassKind::linearToSRGB:
                case BlurPassKind::colorMatrix:
                    failure = "the blur's colour matrix and linear conversions are not supported";
                    return false;
                default:
                    break;
            }
            if (rendering::blurRenderFragment(pass) == rendering::BlurRenderFragment::unsupported) {
                failure = "the blur pass fragment is not supported";
                return false;
            }
            if (pass.reinterpretsDestination) {
                failure = "the render form's reinterpreted destination is not supported";
                return false;
            }
            if (pass.target == BlurPassTarget::inPlace) {
                failure = "in-place blur passes are not supported";
                return false;
            }
        }
        if (sequence_.outcome == rendering::BlurOutcome::upsample && sequence_.upsample) {
            const auto &upsample = *sequence_.upsample;
            using Function = rendering::BlurUpsampleFunction;
            using Composite = rendering::BlurCompositeFunction;
            const bool resolvesField = upsample.function == Function::fieldResolve;
            const bool keptSource = upsample.function == Function::keptSourceMask;
            const bool asGiven = upsample.function == Function::asGiven &&
                (upsample.composite == Composite::source || upsample.composite == Composite::colorTimesSourceAlpha);
            const bool ported = asGiven || resolvesField || keptSource || upsample.function == Function::unpremultipliedSource;
            if (!ported || (keptSource && !upsample.bindsKeptSource) || upsample.drawsSurround || upsample.reinterpretsRead ||
                upsample.blends != resolvesField) {
                failure = "the blur's upsample function is not supported";
                return false;
            }
        }
        return true;
    }

    // A full, one-to-one copy with a transparent border has the same texels as the color filter's output. Both
    // logical extents and allocation sizes must also agree so all subsequent normalized blur coordinates sample
    // the same texel centers.
    bool canReadSourceLevel(const BlurPass &copy) const {
        const auto &bounds = copy.levelSurfaceBounds;
        const auto &source = source_.bounds;
        if (copy.kind != BlurPassKind::copy || copy.target != BlurPassTarget::level || copy.readLevel != kSourceLevel ||
            copy.edges != rendering::BlurEdgeTreatment::clear || !copy.clearsOnAttach || !copy.shape || copy.shape->size() != 1 ||
            copy.shape->front() != source || copy.readSurfaceBounds != source || bounds != source || copy.samplingScaleX != 1 ||
            copy.samplingScaleY != 1 || source_.texture()->format() != TextureFormat::RGBA8 || levelFormat_ != TextureFormat::RGBA8) {
            return false;
        }
        const auto &size = source_.surface->description();
        if (size.requestedWidth != static_cast<size_t>(bounds.width) || size.requestedHeight != static_cast<size_t>(bounds.height) ||
            size.allocatedWidth != rendering::pooledTextureDimension(size.requestedWidth) ||
            size.allocatedHeight != rendering::pooledTextureDimension(size.requestedHeight)) {
            return false;
        }
        // Later ping-pong passes may overwrite this level. No subsequent pass may read the original source,
        // including an upsample which keeps it as a second texture.
        if (sequence_.upsample && (sequence_.upsample->bindsKeptSource || sequence_.upsample->readLevel == kSourceLevel)) {
            return false;
        }
        return std::none_of(sequence_.passes.begin() + 1, sequence_.passes.end(), [](const BlurPass &pass) {
            return pass.readLevel == kSourceLevel;
        });
    }

    bool attachLevel(const BlurPass &pass) {
        TrackedSurface &level = levels_[static_cast<size_t>(pass.writeLevel)];
        const PixelBounds &bounds = pass.levelSurfaceBounds;
        const size_t reqWidth = rendering::pooledTextureDimension(static_cast<size_t>(std::max(bounds.width, 1)));
        const size_t reqHeight = rendering::pooledTextureDimension(static_cast<size_t>(std::max(bounds.height, 1)));
        const int64_t reqArea = static_cast<int64_t>(reqWidth) * static_cast<int64_t>(reqHeight);
        const int64_t curArea = static_cast<int64_t>(level.allocatedWidth()) * static_cast<int64_t>(level.allocatedHeight());
        const bool fits = level.texture() && bounds.width >= 1 && bounds.height >= 1 && bounds.width <= level.allocatedWidth() &&
            bounds.height <= level.allocatedHeight() && curArea <= reqArea * 2;
        if (!fits) {
            if (level.surface) {
                releaseAcquired(level.surface);
            }
            SurfaceRef surface = context_.acquire(reqWidth, reqHeight, levelFormat_, TextureUsage::RenderTarget | TextureUsage::ShaderRead);
            if (!surface) {
                return false;
            }
            acquired_.push_back(surface);
            level.surface = std::move(surface);
            level.drawn = false;
        }
        level.bounds = bounds;
        return true;
    }

    bool encodePass(const BlurPass &pass, std::string &failure) {
        TrackedSurface *read = surfaceAt(pass.readLevel);
        if (!read->texture()) {
            failure = "a blur pass reads a level that was not written";
            return false;
        }
        TrackedSurface *target = &destination_;
        if (pass.target == BlurPassTarget::level) {
            if (!attachLevel(pass)) {
                failure = "a level could not be allocated";
                return false;
            }
            target = &levels_[static_cast<size_t>(pass.writeLevel)];
        } else {
            if (!ensureDestination(failure)) {
                return false;
            }
            destination_.bounds = pass.destinationBounds;
        }
        return encodeRenderFormPass(pass, *read, *target, failure);
    }

    bool encodeRenderFormPass(const BlurPass &pass, const TrackedSurface &read, TrackedSurface &target, std::string &failure) {
        const char *entry = blurFragmentName(pass);
        Program *main = entry ? programs_.program(entry) : nullptr;
        if (!main) {
            failure = "a render-form blur program is missing";
            return false;
        }
        const bool clears = pass.target == BlurPassTarget::level ? pass.clearsOnAttach : !target.drawn;
        std::vector<PassDraw> draws;
        // A transparent attachment clear already covers the band outside the blur.
        if (pass.edges == rendering::BlurEdgeTreatment::replicate || (pass.edges == rendering::BlurEdgeTreatment::clear && !clears)) {
            const bool replicate = pass.edges == rendering::BlurEdgeTreatment::replicate;
            PassDraw edges;
            edges.program = programs_.program(replicate ? "blurSampleFragment" : "blurClearEdgeFragment");
            if (!edges.program) {
                failure = "the render-form band's program is missing";
                return false;
            }
            for (const auto &quad : rendering::blurEdgeQuads(pass)) {
                appendQuad(edges.vertices, quad.rect, quad.texcoords);
            }
            draws.push_back(std::move(edges));
        }
        PassDraw body;
        body.program = main;
        const bool clampToZero =
            pass.readLevel == kSourceLevel && pass.edges != rendering::BlurEdgeTreatment::replicate;
        if (pass.kind == BlurPassKind::singlePassBlur) {
            // Single-pass 4-tap blur uniforms: normalized offsets and shared tap weight in weight[0].
            const float tx = 1.0f / static_cast<float>(read.allocatedWidth());
            const float ty = 1.0f / static_cast<float>(read.allocatedHeight());
            for (size_t index = 0; index < 4; ++index) {
                body.uniforms.offset[2 * index] = pass.offsets[2 * index] * tx;
                body.uniforms.offset[2 * index + 1] = pass.offsets[2 * index + 1] * ty;
            }
            body.uniforms.weight[0] = pass.weights[0];
            body.uniforms.divide = pass.divides ? 1.0f : 0.0f;
            body.uniforms.hasCenter = clampToZero ? 2 : 0;
        } else {
            const auto arguments = rendering::blurRenderUniforms(pass, read.allocatedWidth(), read.allocatedHeight());
            body.uniforms.offset = arguments.offsets;
            body.uniforms.weight = arguments.weights;
            body.uniforms.divide = arguments.divide;
            body.uniforms.pairCount = arguments.pairCount;
            body.uniforms.hasCenter = arguments.hasCenter | (clampToZero ? 2 : 0);
        }
        for (const auto &quad : rendering::blurPassQuads(pass)) {
            appendQuad(body.vertices, quad.rect, quad.texcoords);
        }
        draws.push_back(std::move(body));
        return encodeRenderPass(target, read, nullptr, std::move(draws), clears, failure);
    }

    /// The scissor of a clip rectangle on the destination's texture (Metal's `destinationScissor`).
    Scissor destinationScissor(const PixelBounds &rect) const {
        const PixelBounds &bounds = destination_.bounds;
        const int64_t width = destination_.allocatedWidth();
        const int64_t height = destination_.allocatedHeight();
        const int64_t x0 = std::clamp<int64_t>(int64_t(rect.x) - bounds.x, 0, width);
        const int64_t y0 = std::clamp<int64_t>(int64_t(rect.y) - bounds.y, 0, height);
        const int64_t x1 = std::clamp<int64_t>(int64_t(rect.x) + rect.width - bounds.x, 0, width);
        const int64_t y1 = std::clamp<int64_t>(int64_t(rect.y) + rect.height - bounds.y, 0, height);
        return {uint32_t(x0), uint32_t(y0), uint32_t(std::max<int64_t>(x1 - x0, 0)), uint32_t(std::max<int64_t>(y1 - y0, 0))};
    }

    bool encodeUpsample(const rendering::BlurUpsample &upsample, std::string &failure) {
        TrackedSurface *read = surfaceAt(upsample.readLevel);
        if (!read->texture()) {
            failure = "the upsample reads a level that was not written";
            return false;
        }
        if (!ensureDestination(failure)) {
            return false;
        }
        using Function = rendering::BlurUpsampleFunction;
        const bool keptSource = upsample.function == Function::keptSourceMask;
        const char *entry = "blurSampleFragment";
        if (keptSource) {
            entry = "blurKeptSourceUpsampleFragment";
        } else if (upsample.function == Function::asGiven && upsample.composite == rendering::BlurCompositeFunction::colorTimesSourceAlpha) {
            entry = "blurShadowUpsampleFragment";
        } else if (upsample.function == Function::fieldResolve) {
            entry = "blurFieldResolveFragment";
        } else if (upsample.function == Function::unpremultipliedSource) {
            entry = "blurUnpremultipliedUpsampleFragment";
        }
        PassDraw draw;
        draw.program = programs_.program(entry);
        draw.sourceOver = upsample.blends;
        if (!draw.program || (upsample.blends && !supportsBlending(destination_.texture()->format(), context_.capabilities))) {
            failure = "the upsample's program is missing";
            return false;
        }
        for (const PixelBounds &rect : upsample.scissors) {
            draw.scissors.push_back(destinationScissor(rect));
            appendQuad(draw.vertices, upsample.quad, upsample.texcoords, keptSource ? upsample.keptSourceTexcoords : std::array<float, 4>{});
        }
        draw.uniforms.color = color_;
        std::vector<PassDraw> draws;
        draws.push_back(std::move(draw));
        return encodeRenderPass(destination_, *read, keptSource ? &source_ : nullptr, std::move(draws), !destination_.drawn, failure);
    }

    /// One pass into `target` encoding `draws` in order, with `read` on unit 0 and `kept` on unit 1 (nearest)
    /// when given (Metal's `encodeRenderDraws`).
    bool encodeRenderPass(
        TrackedSurface &target,
        const TrackedSurface &read,
        const TrackedSurface *kept,
        std::vector<PassDraw> draws,
        bool clears,
        std::string &failure
    ) {
        const TrackedSurface &second = kept ? *kept : read;
        BlurVertexUniforms vertexUniforms;
        vertexUniforms.projection = surfaceProjection(target);
        vertexUniforms.textureScale = {1.0f / static_cast<float>(read.allocatedWidth()), 1.0f / static_cast<float>(read.allocatedHeight())};
        vertexUniforms.sourceTextureScale = {1.0f / static_cast<float>(second.allocatedWidth()), 1.0f / static_cast<float>(second.allocatedHeight())};
        const UploadAllocation vertexUniformData = uploadUniforms(context_.uploads, context_.capabilities, &vertexUniforms, sizeof(vertexUniforms));
        if (!vertexUniformData) {
            failure = "upload memory is exhausted";
            return false;
        }
        std::vector<EncodedDraw> encoded;
        for (const PassDraw &draw : draws) {
            if (draw.vertices.empty()) {
                continue;
            }
            EncodedDraw item;
            item.program = draw.program;
            item.sourceOver = draw.sourceOver;
            item.vertices = uploadVertices(context_, draw.vertices.data(), draw.vertices.size() * sizeof(BlurVertex));
            item.vertexUniforms = vertexUniformData;
            item.fragmentUniforms = uploadUniforms(context_.uploads, context_.capabilities, &draw.uniforms, sizeof(draw.uniforms));
            if (!item.vertices || !item.fragmentUniforms) {
                failure = "upload memory is exhausted";
                return false;
            }
            item.scissors = draw.scissors;
            item.quads = static_cast<uint32_t>(draw.vertices.size() / 6);
            encoded.push_back(std::move(item));
        }
        FrameEncoder &encoder = context_.encoder;
        const size_t operation = encoder.beginDraw({
            target.surface,
            clears ? rendering::LoadAction::clear : rendering::LoadAction::load,
            rendering::StoreAction::store,
            {0, 0, 0, 0},
        });
        const SurfaceRef readSurface = read.surface;
        const SurfaceRef keptSurface = kept ? kept->surface : nullptr;
        const SurfaceRef secondSurface = second.surface;
        BlurPrograms *programs = &programs_;
        for (EncodedDraw &item : encoded) {
            encoder.addDraw(operation, {readSurface, keptSurface}, [item = std::move(item), programs, readSurface, secondSurface](
                StateCache &state,
                const DrawTarget &drawTarget
            ) {
                runEncodedDraw(state, drawTarget, item, *programs, readSurface, secondSurface);
            });
        }
        encoder.endDraw(operation);
        target.drawn = true;
        return true;
    }

public:
    /// The fragment function of a render-form pass (Metal's `renderFormFragment`, the float family).
    static const char *blurFragmentName(const BlurPass &pass) {
        switch (rendering::blurRenderFragment(pass)) {
            case rendering::BlurRenderFragment::sample:
                return "blurSampleFragment";
            case rendering::BlurRenderFragment::boxDownsampleByFour:
                return "blurDownsample4Fragment";
            case rendering::BlurRenderFragment::boxDownsampleByEight:
                return "blurDownsample8Fragment";
            case rendering::BlurRenderFragment::separableBlur:
                return "blurSeparableFragment";
            case rendering::BlurRenderFragment::singlePassBlur:
                return "singlePassBlurFragment";
            case rendering::BlurRenderFragment::unsupported:
                return nullptr;
        }
        return nullptr;
    }
};

} // namespace

UploadAllocation uploadUniforms(UploadArena &uploads, const DeviceCapabilities &capabilities, const void *bytes, size_t size) {
    const UploadAllocation allocation = uploads.allocate((size + 15) & ~size_t{15}, capabilities.uniformBufferOffsetAlignment);
    if (allocation) {
        std::memset(allocation.bytes, 0, allocation.size);
        std::memcpy(allocation.bytes, bytes, size);
    }
    return allocation;
}

BlurPrograms::BlurPrograms(Device &device) : device_(device) {
    for (const auto [sampler, filter] : {std::pair{&linear_, GL_LINEAR}, std::pair{&nearest_, GL_NEAREST}}) {
        glGenSamplers(1, sampler);
        glSamplerParameteri(*sampler, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(*sampler, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glSamplerParameteri(*sampler, GL_TEXTURE_MIN_FILTER, filter);
        glSamplerParameteri(*sampler, GL_TEXTURE_MAG_FILTER, filter);
    }
    glGenVertexArrays(1, &vertexArray_);
    device_.state().bindVertexArray(vertexArray_);
    for (GLuint attribute = 0; attribute < 3; ++attribute) {
        glEnableVertexAttribArray(attribute);
    }
    device_.state().bindVertexArray(0);
    for (uint64_t index = 0; index < std::size(kBlurFragments); ++index) {
        keys_.emplace(kBlurFragments[index], index);
    }
}

BlurPrograms::~BlurPrograms() {
    StateCache *state = StateCache::current();
    for (GLuint *sampler : {&linear_, &nearest_}) {
        if (*sampler) {
            if (state) {
                state->forgetSampler(*sampler);
            }
            glDeleteSamplers(1, sampler);
        }
    }
    if (vertexArray_) {
        if (state) {
            state->forgetVertexArray(vertexArray_);
        }
        glDeleteVertexArrays(1, &vertexArray_);
    }
}

Program *BlurPrograms::program(const char *fragment) {
    const auto found = keys_.find(fragment);
    if (found == keys_.end()) {
        return nullptr;
    }
    return programs_.program(found->second, blurBuilder(kBlurFragments[found->second]));
}

Program *BlurPrograms::sourceProgram() {
    return programs_.program(kSourceProgramKey, sourceBuilder());
}

void BlurPrograms::prepareAsync(ProgramPreparation &preparation) {
    programs_.prepare(kSourceProgramKey, sourceBuilder(), preparation.pending());
    for (uint64_t index = 0; index < std::size(kBlurFragments); ++index) {
        programs_.prepare(index, blurBuilder(kBlurFragments[index]), preparation.pending());
    }
}

SurfaceRef prepareBlurSource(
    BlurPrograms &programs,
    BlurContext &context,
    const rendering::RenderContent &input,
    const PixelBounds &bounds,
    double renderScale,
    std::array<int32_t, 2> anchor,
    TextureFormat format
) {
    if (!texture(input.surface) || bounds.width < 1 || bounds.height < 1 || !isRenderable(format, context.capabilities)) {
        return nullptr;
    }
    Program *program = programs.sourceProgram();
    if (!program) {
        return nullptr;
    }
    BlurSourceUniforms uniforms;
    inputRegion(input, renderScale, uniforms.input);
    uniforms.anchor = anchor;
    uniforms.targetOrigin = {bounds.x, bounds.y};
    uniforms.targetSize = {bounds.width, bounds.height};
    const UploadAllocation uniformData = uploadUniforms(context.uploads, context.capabilities, &uniforms, sizeof(uniforms));
    if (!uniformData) {
        return nullptr;
    }
    const SurfaceRef surface = context.acquire(
        static_cast<size_t>(bounds.width + rendering::kBlurSourceMargin),
        static_cast<size_t>(bounds.height + rendering::kBlurSourceMargin),
        format,
        TextureUsage::RenderTarget | TextureUsage::ShaderRead
    );
    if (!surface) {
        return nullptr;
    }
    const SurfaceRef inputSurface = input.surface;
    const GLuint linear = programs.linearSampler();
    const GLuint vertexArray = context.device.emptyVertexArray();
    const size_t operation = context.encoder.beginDraw({surface, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    context.encoder.addDraw(operation, {input.surface}, [program, inputSurface, uniformData, linear, vertexArray](StateCache &state, const DrawTarget &) {
        state.useProgram(program->name());
        state.setBlend(BlendState::disabled());
        texture(inputSurface)->bindForSampling(kReadUnit);
        state.bindSampler(kReadUnit, linear);
        state.bindUniformBuffer(kSourceBinding, uniformData.buffer, static_cast<GLintptr>(uniformData.offset),
            static_cast<GLsizeiptr>(uniformData.size));
        state.bindVertexArray(vertexArray);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    });
    context.encoder.endDraw(operation);
    return surface;
}

SurfaceRef drawBlur(BlurPrograms &programs, BlurContext &context, const rendering::BlurDraw &blur, std::string &failure) {
    const TextureFormat destinationFormat = textureFormat(blur.destinationFormat, context.capabilities);
    const TextureFormat levelFormat = textureFormat(blur.levelFormat, context.capabilities);
    const PixelBounds &bounds = blur.destinationBounds;
    if (!texture(blur.source) || destinationFormat == TextureFormat::Undefined || levelFormat == TextureFormat::Undefined || bounds.width < 1 ||
        bounds.height < 1) {
        failure = "a resource is missing";
        return nullptr;
    }
    BlurSequenceEncoder encoder(
        programs,
        context,
        blur.sequence,
        TrackedSurface{blur.source, blur.sourceBounds, true},
        bounds,
        destinationFormat,
        levelFormat,
        blur.color
    );
    if (!encoder.encode(failure, blur.mayReuseSource)) {
        return nullptr;
    }
    return encoder.takeDestination();
}

bool encodeBlurBatchStage(
    BlurPrograms &programs,
    BlurContext &context,
    const SurfaceRef &readSurface,
    const SurfaceRef &writeSurface,
    std::span<const BatchedBlurStageItem> items,
    std::string &failure
) {
    Texture *readTexture = texture(readSurface);
    Texture *writeTexture = texture(writeSurface);
    if (!readTexture || !writeTexture || items.empty()) {
        failure = "a resource is missing";
        return false;
    }
    const int32_t readAllocW = static_cast<int32_t>(readTexture->width());
    const int32_t readAllocH = static_cast<int32_t>(readTexture->height());
    const int32_t writeAllocW = static_cast<int32_t>(writeTexture->width());
    const int32_t writeAllocH = static_cast<int32_t>(writeTexture->height());
    const TrackedSurface target{writeSurface, {0, 0, writeAllocW, writeAllocH}, false};

    std::vector<PassDraw> draws;
    for (const BatchedBlurStageItem &entry : items) {
        if (!entry.pass) {
            failure = "missing blur pass";
            return false;
        }
        const BlurPass &pass = *entry.pass;
        const char *name = BlurSequenceEncoder::blurFragmentName(pass);
        Program *program = name ? programs.program(name) : nullptr;
        if (!program) {
            failure = "a render-form blur program is missing";
            return false;
        }
        const auto &vp = entry.writeViewport;
        if (vp[2] == 0 || vp[3] == 0 || vp[0] + vp[2] > writeTexture->width() || vp[1] + vp[3] > writeTexture->height()) {
            failure = "a batched blur viewport is out of bounds";
            return false;
        }
        BlurFragmentUniforms uniforms;
        if (pass.kind == BlurPassKind::singlePassBlur) {
            const float tx = 1.0f / static_cast<float>(readAllocW);
            const float ty = 1.0f / static_cast<float>(readAllocH);
            for (size_t index = 0; index < 4; ++index) {
                uniforms.offset[2 * index] = pass.offsets[2 * index] * tx;
                uniforms.offset[2 * index + 1] = pass.offsets[2 * index + 1] * ty;
            }
            uniforms.weight[0] = pass.weights[0];
            uniforms.divide = pass.divides ? 1.0f : 0.0f;
        } else {
            const auto arguments = rendering::blurRenderUniforms(pass, readAllocW, readAllocH);
            uniforms.offset = arguments.offsets;
            uniforms.weight = arguments.weights;
            uniforms.divide = arguments.divide;
            uniforms.pairCount = arguments.pairCount;
            uniforms.hasCenter = arguments.hasCenter;
        }

        // Coalesce items with identical program and uniforms into one draw batch.
        PassDraw *group = nullptr;
        for (PassDraw &candidate : draws) {
            if (candidate.program == program && std::memcmp(&candidate.uniforms, &uniforms, sizeof(uniforms)) == 0) {
                group = &candidate;
                break;
            }
        }
        if (!group) {
            draws.push_back(PassDraw{program, false, {}, {}, uniforms});
            group = &draws.back();
        }
        const PixelBounds writeBounds = pass.target == BlurPassTarget::destination ? pass.destinationBounds : pass.levelSurfaceBounds;
        const float rectShiftX = static_cast<float>(vp[0]) - static_cast<float>(writeBounds.x);
        const float rectShiftY = static_cast<float>(vp[1]) - static_cast<float>(writeBounds.y);
        const float texShiftX = static_cast<float>(entry.readOrigin[0]);
        const float texShiftY = static_cast<float>(entry.readOrigin[1]);
        const std::array<float, 4> minTexcoord = {texShiftX + 0.5f, texShiftY + 0.5f, texShiftX + 0.5f, texShiftY + 0.5f};
        const Scissor scissor = vp;
        for (const auto &quad : rendering::blurPassQuads(pass)) {
            const std::array<float, 4> placedRect = {
                quad.rect[0] + rectShiftX,
                quad.rect[1] + rectShiftY,
                quad.rect[2] + rectShiftX,
                quad.rect[3] + rectShiftY,
            };
            const std::array<float, 4> placedTexcoords = {
                quad.texcoords[0] + texShiftX,
                quad.texcoords[1] + texShiftY,
                quad.texcoords[2] + texShiftX,
                quad.texcoords[3] + texShiftY,
            };
            appendQuad(group->vertices, placedRect, placedTexcoords, minTexcoord);
            group->scissors.push_back(scissor);
        }
    }

    BlurVertexUniforms vertexUniforms;
    vertexUniforms.projection = surfaceProjection(target);
    vertexUniforms.textureScale = {1.0f / static_cast<float>(readAllocW), 1.0f / static_cast<float>(readAllocH)};
    vertexUniforms.sourceTextureScale = vertexUniforms.textureScale;
    const UploadAllocation vertexUniformData = uploadUniforms(context.uploads, context.capabilities, &vertexUniforms, sizeof(vertexUniforms));
    if (!vertexUniformData) {
        failure = "upload memory is exhausted";
        return false;
    }
    std::vector<EncodedDraw> encoded;
    encoded.reserve(draws.size());
    for (const PassDraw &draw : draws) {
        if (draw.vertices.empty()) {
            continue;
        }
        EncodedDraw item;
        item.program = draw.program;
        item.vertices = uploadVertices(context, draw.vertices.data(), draw.vertices.size() * sizeof(BlurVertex));
        item.vertexUniforms = vertexUniformData;
        item.fragmentUniforms = uploadUniforms(context.uploads, context.capabilities, &draw.uniforms, sizeof(draw.uniforms));
        if (!item.vertices || !item.fragmentUniforms) {
            failure = "upload memory is exhausted";
            return false;
        }
        item.scissors = draw.scissors;
        item.quads = static_cast<uint32_t>(draw.vertices.size() / 6);
        encoded.push_back(std::move(item));
    }
    const size_t operation = context.encoder.beginDraw({writeSurface, rendering::LoadAction::clear, rendering::StoreAction::store, {0, 0, 0, 0}});
    BlurPrograms *programsPointer = &programs;
    for (EncodedDraw &item : encoded) {
        context.encoder.addDraw(operation, {readSurface}, [item = std::move(item), programsPointer, readSurface](
            StateCache &state,
            const DrawTarget &drawTarget
        ) {
            runEncodedDraw(state, drawTarget, item, *programsPointer, readSurface, readSurface);
        });
    }
    context.encoder.endDraw(operation);
    return true;
}

} // namespace ipr::webgl
