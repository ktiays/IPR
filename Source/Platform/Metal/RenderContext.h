//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <CoreGraphics/CoreGraphics.h>
#import <Metal/Metal.h>
#include <simd/simd.h>
#include "Metal/SurfaceTable.h"
#include "Metal/TexturePool.h"
#include "Metal/ShaderResources.h"
#include "Metal/PixelFormat.h"
#include "Metal/Shaders/ShaderTypes.h"
#include "Metal/TaskRecorder.h"
#include "Diagnostics/Diagnostics.h"
#include "Rendering/AttachmentAccessLog.h"
#include "Rendering/RenderContext.h"
#include <memory>
#include <vector>

namespace ipr::rendering {
struct BackdropChain;
}

namespace ipr::metal {

// State for one Metal pass. Copying shares GPU resources and the frame record, while
// coordinate and clipping values remain independent for each pass.
struct RenderContext : ipr::RenderContext {
    RenderContext() = default;
    RenderContext(const RenderContext &) = default;
    RenderContext(RenderContext &&) = default;
    RenderContext &operator=(const RenderContext &) = default;
    RenderContext &operator=(RenderContext &&) = default;
    /// A layout state alone has no execution state: take it with `drawing`.
    RenderContext(const ipr::RenderContext &) = delete;
    id<MTLDevice> device = nil;
    id<MTLCommandQueue> commandQueue = nil;
    id<MTLCommandBuffer> currentCommandBuffer = nil;
    /// The render pass open on this context's target, if any.
    RenderPassTask currentRenderTask;
    id<MTLBuffer> fullScreenQuadBuffer = nil;
    std::shared_ptr<TexturePool> texturePool;
    /// The renderer's surface identities; a context without a renderer registers with
    /// `SurfaceTable::fallback()`.
    std::shared_ptr<SurfaceTable> surfaces;
    SurfaceTable &surfaceTable() const { return surfaces ? *surfaces : SurfaceTable::fallback(); }
    /// The surface of a texture this context did not acquire through `acquireSurface`.
    rendering::SurfaceRef surface(id<MTLTexture> texture) const { return surfaceTable().surface(texture); }
    /// The library, pipelines and samplers of the device; null in a context without a renderer.
    std::shared_ptr<ShaderResources> shaderResources;
    MTLPixelFormat destinationPixelFormat = MTLPixelFormatInvalid;
    /// The format of the frame's offscreen surfaces: groups, filter intermediates, backdrop
    /// buffers, blur and glass chains (`ipr::intermediatePixelFormat`).
    MTLPixelFormat intermediatePixelFormat() const { return metal::intermediatePixelFormat(destinationPixelFormat); }
    /// The chain of the backdrop buffer the member now drawing reads, and that buffer's output, if any: a glass
    /// whose input is that output reads the chain.
    const rendering::BackdropChain *backdropChain = nullptr;
    rendering::SurfaceRef backdropChainSource;
    /// `backdropChain` when `surface` is that buffer's output; null otherwise.
    const rendering::BackdropChain *backdropChainFor(const rendering::SurfaceRef &surface) const {
        if (!backdropChain || !surface || !backdropChainSource) {
            return nullptr;
        }
        return surface->backendObject() == backdropChainSource->backendObject() ? backdropChain : nullptr;
    }
    /// Places a render encoder on `groupSurface` in the destination's pixel space; nothing for
    /// any other target.
    void placeOnGroupSurface(const RenderPassTask &pass, id<MTLTexture> target) const {
        if (!pass || !groupSurface || target != texture(groupSurface)) {
            return;
        }
        const MTLViewport viewport = {-(double)groupSurfaceOrigin[0], -(double)groupSurfaceOrigin[1],
            (double)groupSurfaceDestinationSize[0], (double)groupSurfaceDestinationSize[1], 0.0, 1.0};
        pass.draw([viewport](id<MTLRenderCommandEncoder> encoder, const TaskPlacement &) {
            [encoder setViewport:viewport];
        });
    }
    /// This context's execution state with the layout state of `state`: what a group laid out in
    /// `state` (`DeferredGroup::context`) draws with. The draw-time state a list sets on the contexts
    /// it derives (the open pass, the backdrop chain) starts empty.
    RenderContext drawing(const ipr::RenderContext &state) const {
        RenderContext result = *this;
        static_cast<ipr::RenderContext &>(result) = state;
        result.currentRenderTask = {};
        result.backdropChain = nullptr;
        result.backdropChainSource = nullptr;
        return result;
    }
    /// This context's execution state, the open pass and the backdrop chain included, with the layout
    /// state of `state`.
    RenderContext withLayout(const ipr::RenderContext &state) const {
        RenderContext result = *this;
        static_cast<ipr::RenderContext &>(result) = state;
        return result;
    }
    CGRect clipBounds() const {
        if (!clipRect) {
            return CGRectInfinite;
        }
        return CGRectMake(clipRect->origin.x, clipRect->origin.y, clipRect->size.width, clipRect->size.height);
    }
    void setClipBounds(CGRect bounds) {
        if (CGRectIsInfinite(bounds)) {
            clipRect.reset();
        } else {
            clipRect = Rect{bounds.origin.x, bounds.origin.y, bounds.size.width, bounds.size.height};
        }
    }

    /// Nil for an unsupported core format.
    id<MTLTexture> acquireTemporaryTexture(size_t width, size_t height, ipr::TextureDescriptor descriptor);
    id<MTLTexture> acquireTemporaryTexture(size_t width, size_t height, ipr::TextureDescriptor descriptor, TexturePoolFlags flags);
    id<MTLTexture> acquireTemporaryTexture(
        size_t width,
        size_t height,
        MTLPixelFormat pixelFormat,
        MTLTextureUsage usage
    );
    /// The same with explicit pool flags; `cpuWritable` keeps host access for external content
    /// providers that upload with `replaceRegion:`.
    id<MTLTexture> acquireTemporaryTexture(
        size_t width,
        size_t height,
        MTLPixelFormat pixelFormat,
        MTLTextureUsage usage,
        TexturePoolFlags flags
    );
    /// A host-writable texture for `replaceRegion:`, allocated outside the pool: the command
    /// buffer that reads it keeps it alive, and no later frame can write it while a blit is in
    /// flight.
    id<MTLTexture> acquireStagingTexture(size_t width, size_t height, MTLPixelFormat pixelFormat);
    /// Counts a surface the renderer owns outside the pool (the frame target) for this frame's
    /// metrics, as an acquisition counts a pooled one.
    void countOwnedSurface(id<MTLTexture> texture, size_t width, size_t height);
    /// An exact-size mipmapped pool texture; mip generation never sees pool padding.
    id<MTLTexture> acquireMipmappedTexture(size_t width, size_t height, MTLPixelFormat pixelFormat, MTLTextureUsage usage);
    /// Returns a temporary texture to the pool before frame end, once every read of it has been
    /// encoded; no-op without a pool or for a texture the pool does not own. Later encoders of
    /// this command buffer may then reuse it (tracked resources order the hazard).
    void releaseTemporaryTexture(id<MTLTexture> texture);
    /// A pooled texture checked out for this frame, registered as a frame surface with the size asked
    /// for; null when the texture cannot be acquired.
    rendering::SurfaceRef acquireSurface(
        size_t width,
        size_t height,
        MTLPixelFormat pixelFormat,
        MTLTextureUsage usage,
        TexturePoolFlags flags = {}
    );
    /// Returns a surface's texture to the pool (`releaseTemporaryTexture`).
    void releaseSurface(const rendering::SurfaceRef &surface) { releaseTemporaryTexture(texture(surface)); }
    /// Ends the open render encoder, if any.
    void endRenderEncoding() {
        currentRenderTask.end();
        currentRenderTask = {};
    }
};

/// The reason and layer every encoder opened on this thread receives while the scope is alive.
/// Scopes nest: the innermost applies, and its end restores the enclosing one. A scope without a
/// layer keeps the enclosing scope's layer, and an unattributed scope keeps its reason. While a frame
/// records, the scope pushes onto the frame recorder's attribution, which the builder's scopes share.
class PassAttributionScope {
public:
    PassAttributionScope(RenderPassReason reason, const Layer *layer = nullptr);
    ~PassAttributionScope();
    PassAttributionScope(const PassAttributionScope &) = delete;
    PassAttributionScope &operator=(const PassAttributionScope &) = delete;

private:
    /// The recorder the scope pushed onto while a frame records, or null for the thread's fallback,
    /// and the attribution it replaced.
    rendering::FrameRecorder *recorder_;
    rendering::Attribution previous_;
};

/// The attribution encoders opened now receive: the recording frame's (`FrameRecorder::attribution`,
/// where the builder's and this backend's scopes push), or outside a recording the thread's own.
rendering::Attribution currentAttribution();

/// The frame recorder whose attribution applies on this thread (`TaskRecordingScope`); it stays in force
/// while recording is suspended for external code, which runs under the same attribution.
rendering::FrameRecorder *attributionRecorder();
void setAttributionRecorder(rendering::FrameRecorder *recorder);

/// Labels encoders and debug groups with their attribution (`IPR_PASS_LABELS`) so a GPU capture
/// names each pass; off by default because the strings cost encoding time.
void setLabelsEncoders(bool labels);

bool labelsEncoders();

/// Records one draw into the open pass when pass details are requested. `pipeline` supplies the
/// label; `layer` is the layer composited, if any.
void recordDraw(FrameMetrics *metrics, id<MTLRenderPipelineState> pipeline, uint32_t instances, uint64_t shadedPixels, const Layer *layer = nullptr);

/// Records a composite draw: its instances' clip statistics and layers are filled by the caller.
DrawRecord *beginDrawRecord(FrameMetrics *metrics, id<MTLRenderPipelineState> pipeline);

/// Appends `layer` to the draw's layers unless it repeats the last one.
void appendDrawLayer(FrameMetrics &metrics, DrawRecord &draw, const Layer *layer);

/// Counted Metal object creation. Every encoder, pass descriptor and out-of-pool allocation of
/// a frame goes through these so `FrameMetrics` reports the per-pass driver cost; `metrics` may
/// be null when collection is off.
MTLRenderPassDescriptor *makeRenderPassDescriptor(FrameMetrics *metrics);
/// Opens a render pass on color attachment 0 of `pass`. While a frame records its tasks
/// (`TaskRecorder`) the pass is a recorded task whose draws are encoded later, in recorded order;
/// otherwise each draw is encoded as it is added. The caller ends the task. `attachments` says whether
/// the pass also carries the auxiliary attachment IPR's pipelines declare.
RenderPassTask beginRenderPass(
    id<MTLCommandBuffer> commandBuffer,
    MTLRenderPassDescriptor *pass,
    FrameMetrics *metrics,
    RenderPassAttachments attachments = RenderPassAttachments::withAuxiliary
);
/// A blit pass whose encoding is native code, `draw` (a readback into a buffer, which has no Core
/// step), recorded or encoded now as above; `inputs` are the textures it reads. `draw` does not end
/// the encoder. Every other blit is `encodeBlitSteps`.
void encodeBlitPass(id<MTLCommandBuffer> commandBuffer, FrameMetrics *metrics, std::initializer_list<id<MTLTexture>> inputs, BlitTaskDraw draw);
/// While a frame records its tasks, a compute pass recorded directly after another on the same
/// command buffer joins that pass's encoder (`TaskRecorder::startComputeEncoder`), so `draw` sets
/// every pipeline, binding and imageblock size it uses; encoded immediately, each pass has its own.
void encodeComputePass(id<MTLCommandBuffer> commandBuffer, FrameMetrics *metrics, std::initializer_list<id<MTLTexture>> inputs, ComputeTaskDraw draw);
/// The same, declaring the textures the dispatch writes (`TaskRecorder::declareWrite`).
void encodeComputePass(
    id<MTLCommandBuffer> commandBuffer,
    FrameMetrics *metrics,
    std::initializer_list<id<MTLTexture>> inputs,
    std::initializer_list<id<MTLTexture>> outputs,
    ComputeTaskDraw draw
);
void encodeComputePass(
    id<MTLCommandBuffer> commandBuffer,
    FrameMetrics *metrics,
    const TaskInputs &inputs,
    const TaskInputs &outputs,
    ComputeTaskDraw draw
);
/// A blit pass of Core steps (`rendering::BlitStep`), recorded or encoded now as above. Its reads
/// and writes follow from the steps.
void encodeBlitSteps(id<MTLCommandBuffer> commandBuffer, FrameMetrics *metrics, std::vector<rendering::BlitStep> steps);
/// A blit pass that copies one region of `source` to `destination`.
void encodeCopyPass(
    id<MTLCommandBuffer> commandBuffer,
    FrameMetrics *metrics,
    id<MTLTexture> source,
    MTLOrigin sourceOrigin,
    MTLSize size,
    id<MTLTexture> destination,
    MTLOrigin destinationOrigin
);
/// Ends the render pass external code left open on `context`, the context a content's or filter's
/// callback returned, and reports it through `gate` (`callback` names the callback). `openOnEntry`
/// is the pass the context had when the callback was entered: the renderer's own, which is never
/// ended here. The callback runs under a `TaskRecordingSuspension`, so a pass opened during it is
/// encoded immediately and its draws are in the command buffer already: ending it at the return,
/// before recording resumes, keeps every pass in the order it was made, and the frame continues.
/// Returns whether a pass was ended.
bool endRenderPassLeftOpenByCallback(
    RenderContext &context,
    const RenderPassTask &openOnEntry,
    const char *callback,
    DiagnosticGate &gate
);
/// Whether attachment accesses are recorded and checked after each frame (`IPR_ATTACHMENT_VERIFY=1`).
bool attachmentVerificationRequested();
/// Whether each frame's final pixels are copied out and hashed into `FrameMetrics::frameDigest`
/// (`IPR_FRAME_DIGEST=1`), to compare two runs of a deterministic playback frame by frame.
bool frameDigestRequested();

/// Directs the attachment writes and texture reads of the encoders opened on this thread, while
/// the scope is alive, into `log`. Encoders from the factories above are then wrapped so each
/// texture they bind or copy from is recorded as a read.
class AttachmentAccessScope {
public:
    explicit AttachmentAccessScope(ipr::rendering::AttachmentAccessLog *log);
    ~AttachmentAccessScope();
    AttachmentAccessScope(const AttachmentAccessScope &) = delete;
    AttachmentAccessScope &operator=(const AttachmentAccessScope &) = delete;

private:
    ipr::rendering::AttachmentAccessLog *previous_;
};

/// Records a read the encoder wrappers cannot see (presentation, a cache keeping the texture) into
/// the active log, if any.
void recordTextureRead(id<MTLTexture> texture, ipr::rendering::AttachmentRead read);

/// Counts the texels a blit copy of `size` writes.
inline void countBlitCopy(FrameMetrics *metrics, MTLSize size) {
    if (metrics) {
        metrics->blitPixels += (uint64_t)size.width * size.height * size.depth;
    }
}

/// Counts the texels a mipmap generation of `texture` writes: every level below the base.
inline void countMipmapGeneration(FrameMetrics *metrics, id<MTLTexture> texture) {
    if (!metrics) {
        return;
    }
    for (NSUInteger level = 1; level < texture.mipmapLevelCount; ++level) {
        metrics->blitPixels += (uint64_t)std::max<NSUInteger>(1, texture.width >> level) * std::max<NSUInteger>(1, texture.height >> level);
    }
}
inline void countTextureAllocation(FrameMetrics *metrics) { if (metrics) { ++metrics->textureAllocations; } }
inline void countBufferAllocation(FrameMetrics *metrics) { if (metrics) { ++metrics->bufferAllocations; } }

} // namespace ipr::metal
