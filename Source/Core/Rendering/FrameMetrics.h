//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace ipr {

/// Why the renderer opened an encoder. Every encoder of a frame carries exactly one; an encoder
/// that reaches the factory outside any attribution is `unattributed`, which the frame metrics
/// tests treat as a defect.
enum class RenderPassReason : uint8_t {
    unattributed,
    /// The frame's target: the root list and its resumptions after captures.
    final,
    /// The final copy of an offscreen frame texture to a drawable that cannot be sampled.
    copy,
    /// A group drawn offscreen because its opacity applies to several entries at once.
    groupOpacity,
    /// A group drawn offscreen for a projection transform, and the projection resampling itself.
    projection,
    /// A group drawn offscreen because a rounded bounds clip applies to several entries.
    clip,
    /// A group drawn offscreen because it isolates compositing, blends its subtree or holds a sublayer that
    /// blends (`SceneNode::groupsBlending`).
    isolation,
    /// A filter chain's passes, and the offscreen group it filters.
    filter,
    /// A backdrop capture and its filter chain.
    backdrop,
    /// A group drawn offscreen because a portal, filter source or output reads its result.
    outputConsumer,
    /// A deferred group composited at its position in the draw list.
    deferredGroup,
    /// A blit that snapshots a target so a later pass can read what precedes it.
    snapshotBlit,
    /// Rasterization of layer contents into the atlases and dedicated slots.
    atlasUpdate,
    /// Contents prepared outside the atlases: images, fields, standalone textures.
    content,
    /// An SDF layer's field surface (its elements drawn and united), its blur and its effect.
    field,
    /// A pass that only clears a target.
    clear,
    /// Released pool textures overwritten under `IPR_POISON_RELEASED`.
    poison,
    /// A rounded-clip container's corner mask: the copy of the corner
    /// squares its overlapping entries reach and their restoration with the corner's coverage.
    cornerMask,
    /// A layer's image shadow: offscreen group capture and shadow blur pass.
    shadow,
    /// A meshed layer: offscreen group capture and mesh draw into a pixel-aligned surface.
    mesh,
    /// A masked layer (`Layer::mask`): offscreen group and mask surface sampled during composition.
    mask,
};

inline constexpr size_t renderPassReasonCount = static_cast<size_t>(RenderPassReason::mask) + 1;

/// The work of one frame attributed to one pass reason (`FrameMetrics::reasons`). Counted whenever
/// frame metrics are recorded, without pass details.
struct PassReasonTotals {
    /// Temporary surfaces acquired while the reason was current, reused from the pool or newly
    /// allocated.
    uint64_t surfaces = 0;
    /// Encoders opened for the reason: render, blit and compute.
    uint64_t passes = 0;
    /// Color attachment pixels of its render passes: the valid extent, the size requested for a
    /// surface (the texture's size for a target that was not requested, such as a drawable or an
    /// atlas), and the allocated extent, the texture's size including the pool's padding.
    uint64_t validPixels = 0;
    uint64_t allocatedPixels = 0;
};

enum class EncoderKind : uint8_t {
    render,
    blit,
    compute,
};

/// One encoder of a frame, in encoding order. Recorded only when pass details are requested.
struct RenderPassRecord {
    EncoderKind kind = EncoderKind::render;
    RenderPassReason reason = RenderPassReason::unattributed;
    /// `Layer::renderID()` of the layer the pass was opened for; 0 when none applies.
    uint64_t layer = 0;
    /// The color attachment of a render encoder; zero for blit and compute encoders.
    uint32_t width = 0;
    uint32_t height = 0;
    /// The attachment's valid extent (`PassReasonTotals::validPixels`).
    uint32_t validWidth = 0;
    uint32_t validHeight = 0;
    /// Backend pixel format value of the attachment.
    uint32_t pixelFormat = 0;
    /// Backend load and store action values.
    uint8_t loadAction = 0;
    uint8_t storeAction = 0;
    /// The attachment's identity within the frame, numbered from 1 in order of first use; zero
    /// for blit and compute encoders.
    uint32_t target = 0;
    /// The range of `FrameMetrics::draws` encoded into this pass.
    uint32_t firstDraw = 0;
    uint32_t drawCount = 0;
};

/// One draw call, in encoding order.
struct DrawRecord {
    /// Index into `FrameMetrics::passes`.
    uint32_t pass = 0;
    /// The pipeline's label: the fragment entry point, with the variant for composites.
    std::string pipeline;
    uint32_t instances = 0;
    /// Pixels covered by the draw's geometry within its target, summed over instances: an
    /// estimate of shaded area from geometry, not a hardware fragment count.
    uint64_t shadedPixels = 0;
    /// Instances by analytic clip count and type.
    uint32_t unclippedInstances = 0;
    uint32_t circularClipInstances = 0;
    uint32_t continuousClipInstances = 0;
    uint32_t multipleClipInstances = 0;
    uint32_t edgeAntialiasedInstances = 0;
    /// The range of `FrameMetrics::drawLayers` naming the layers this draw composites, in
    /// instance order with consecutive duplicates removed.
    uint32_t firstLayer = 0;
    uint32_t layerCount = 0;
};

/// The outcome of one frame. Submission outcomes are known when `renderFrame` returns; GPU
/// outcomes are known when the command buffer completes.
enum class FrameStatus : uint8_t {
    /// No command buffer was committed: the output provided no drawable, or encoding failed.
    notSubmitted,
    /// The frame was not encoded because the in-flight limit was reached.
    skipped,
    /// Committed; GPU execution has not been observed yet.
    submitted,
    /// GPU execution completed.
    completed,
    /// GPU execution failed.
    error,
};

/// Diagnostic values for one submitted frame. No platform types or retained resources.
/// Operation counters are not a total GPU pass count: custom filters are opaque.
struct FrameMetrics {
    uint64_t sequence = 0;
    /// Monotonic count of committed command buffers; 0 when nothing was committed.
    uint64_t submission = 0;
    FrameStatus status = FrameStatus::notSubmitted;
    bool submitted = false;
    bool completed = false;
    bool gpuTimeAvailable = false;
    double analysisMS = 0;
    double resourcesMS = 0;
    double atlasMS = 0;
    double composeMS = 0;
    double finalEncodeMS = 0;
    /// CPU time from frame start to commit.
    double encodeMS = 0;
    /// Wall time spent blocked in an explicit wait for completion; 0 without one.
    double waitMS = 0;
    double gpuMS = 0;
    /// Wall time from commit to the completion callback.
    double completionLatencyMS = 0;
    double totalMS = 0;
    uint64_t analyzedLayers = 0;
    /// Layers whose content, flags and local geometry were prepared again this frame: every
    /// layer when the node table was rebuilt, otherwise the changed ones and their ancestors.
    uint64_t recomputedLayers = 0;
    /// The frame's damage (`SceneSnapshot::damage`): its rectangles, their summed pixels (a pixel
    /// two rectangles share counts twice), the pixels of their bounding rectangle, and whether the
    /// whole frame is damaged.
    uint64_t damageRects = 0;
    uint64_t damagePixels = 0;
    uint64_t damageBoundsPixels = 0;
    bool fullDamage = false;
    /// The pixels the frame drew: the region a frame that redraws its damage drew into the retained frame
    /// target, else the whole frame; and the layers it culled outside that region.
    uint64_t damageDrawnPixels = 0;
    uint64_t culledLayers = 0;
    /// Scene verification (`IPR_SCENE_VERIFY=1`): differences from a full walk.
    uint64_t sceneVerifyMismatches = 0;
    /// Subtree roots rejected by composition analysis, including roots below projected
    /// backdrops, reused rasters or unavailable contexts; independent of preparation traversal.
    uint64_t culledSubtrees = 0;
    uint64_t sceneCompositionBuilds = 0;
    uint64_t atlasRebuilds = 0;
    uint64_t atlasRasterAttempts = 0;
    uint64_t atlasRasterPixels = 0;
    uint64_t offscreenGroups = 0;
    uint64_t offscreenPixels = 0;
    /// Mask surfaces drawn for masked layers (`FrameBuilder::drawLayerMask`) and their pixels.
    uint64_t layerMasks = 0;
    uint64_t layerMaskPixels = 0;
    uint64_t filterApplications = 0;
    uint64_t backdropCaptures = 0;
    uint64_t partialBackdropCaptures = 0;
    /// The logical texel area requested by the backdrop copies, before compute tile alignment.
    uint64_t backdropCapturePixels = 0;
    /// Core stage classification for the Vulkan scheduled backdrop subset.
    uint64_t pointwiseBackdropStages = 0;
    uint64_t neighbourhoodBackdropStages = 0;
    uint64_t materializedBackdropStages = 0;
    /// Backdrops that read an accumulated copy of the target beneath a local raster (a projected
    /// container's or an offscreen portal's replay) instead of the target itself.
    uint64_t accumulatedCaptures = 0;
    /// Of those, the ones whose local raster belongs to a transformed layer other than a portal: a
    /// transformed container's replay.
    uint64_t transformedContainerAccumulatedCaptures = 0;
    /// Corner masks of rounded-clip containers that copy and restore their destination, the
    /// corners they captured and those captures' pixels; masks whose saved copy aliased the pass's
    /// auxiliary attachment (no copy pass); masks drawn as per-entry clips because their
    /// destination could not be copied; frames whose drawable could not be sampled and that took
    /// the frame target for such a mask alone.
    uint64_t cornerMasks = 0;
    uint64_t cornerMaskAliases = 0;
    uint64_t cornerMaskRegions = 0;
    uint64_t cornerMaskPixels = 0;
    uint64_t cornerMaskFallbacks = 0;
    uint64_t cornerMaskFrameTargets = 0;
    /// Backdrop stages composited in place into their destination: no capture, surface or pass of
    /// their own.
    uint64_t inPlaceBackdropStages = 0;
    uint64_t projectionPasses = 0;
    uint64_t projectionPixels = 0;
    uint64_t compositePasses = 0;
    uint64_t compositeDrawCalls = 0;
    uint64_t compositeInstances = 0;
    /// Composite instances drawn without blending (opaque: alpha 1 at every fragment) and with it,
    /// and the target pixels each set covers (opaque drawing).
    uint64_t opaqueInstances = 0;
    uint64_t blendedInstances = 0;
    uint64_t opaqueShadedPixels = 0;
    uint64_t blendedShadedPixels = 0;
    /// Analytic clips proven opaque over a composite instance and not evaluated for it.
    uint64_t compositeOmittedClips = 0;
    /// Composite entries drawn as a clip-free interior and the bands around it.
    uint64_t compositeSplitEntries = 0;
    /// Composite entries drawn from a solid color, without a texture.
    uint64_t solidFillEntries = 0;
    /// Filter nodes drawn in place on their input surface.
    uint64_t filterNodesInPlace = 0;
    /// Filter chains whose last node, a color matrix, draws into the destination where the layer's result is
    /// composited.
    uint64_t filterNodesInDestination = 0;
    /// Composite entries not drawn because a later opaque fill in the same list covers them.
    uint64_t occludedEntries = 0;
    uint64_t sdfFieldSurfaces = 0;
    uint64_t sdfFieldPixels = 0;
    uint64_t sdfElementDraws = 0;
    uint64_t sdfInlinedFields = 0;
    uint64_t sdfEffectDraws = 0;
    /// The SDF cross-frame cache: renders of an eligible SDF layer
    /// (group nodes), retained fields drawn and stored, stored fields reused (no field drawn), fields
    /// drawn for a group but not stored (over budget), and the cache's bytes after the frame.
    uint64_t sdfCacheGroups = 0;
    uint64_t sdfCacheStores = 0;
    uint64_t sdfCacheHits = 0;
    uint64_t sdfCacheUnstored = 0;
    uint64_t sdfCacheBytes = 0;
    uint64_t outputResidentBytes = 0;
    /// The textures of the backdrop group buffers kept between frames.
    uint64_t backdropBufferBytes = 0;
    /// Backdrop members drawn before their destination's pass opened (early retention), so their
    /// output was composited without ending that pass.
    uint64_t earlyRetainedGroups = 0;
    uint64_t rasterCacheHits = 0;
    /// Offscreen nodes whose raster could be cached but was not found, by reason: no entry,
    /// an entry still establishing stability, a changed revision or routing signature,
    /// changed raster geometry (extent, phase, window or scale) and a changed field storage format.
    uint64_t rasterCacheMissAbsent = 0;
    uint64_t rasterCacheMissPending = 0;
    uint64_t rasterCacheMissRevision = 0;
    uint64_t rasterCacheMissRouting = 0;
    uint64_t rasterCacheMissGeometry = 0;
    /// Offscreen nodes the raster cache could not hold this frame.
    uint64_t rasterCacheIneligible = 0;
    uint64_t rasterCacheBytes = 0;
    /// `IPR_FRAME_DIGEST=1` only: the 64-bit FNV-1a hash of the frame's final pixels, row by row;
    /// 0 when the frame was not hashed (a framebuffer-only drawable drawn directly).
    uint64_t frameDigest = 0;
    /// Bytes of the content atlases resident at the end of the frame.
    uint64_t atlasBytes = 0;
    /// Contents drawn from a dedicated texture instead of a shared atlas, and those textures'
    /// bytes, at the end of the frame.
    uint64_t dedicatedSlots = 0;
    uint64_t dedicatedSlotBytes = 0;
    uint64_t poolAcquisitions = 0;
    uint64_t poolHits = 0;
    uint64_t poolAllocations = 0;
    uint64_t poolAllocatedBytes = 0;
    /// Backend-reported allocation size of pool textures before endFrame cleanup.
    /// Excludes atlas, images, projection mips, buffers and output surfaces.
    uint64_t poolResidentBytes = 0;
    /// Pool textures resident before endFrame cleanup.
    uint64_t poolTextures = 0;
    /// Highest sum of checked-out pool texture bytes at any instant of the frame.
    uint64_t poolPeakInUseBytes = 0;
    /// Highest resident pool total reached at any instant of the frame; eviction during the
    /// frame can lower the total again before the before-cleanup sample.
    uint64_t poolPeakResidentBytes = 0;
    /// Resident pool bytes after endFrame cleanup, when every texture has been returned.
    uint64_t poolIdleBytes = 0;
    uint64_t poolEvictions = 0;
    uint64_t poolEvictedBytes = 0;
    /// Bytes allocated beyond the pool budget during the frame; reclaimed at endFrame.
    uint64_t poolBudgetOverrunBytes = 0;
    /// Bytes of evicted pool textures still retained by submitted, incomplete frames.
    uint64_t poolRetiredInFlightBytes = 0;
    uint64_t poolBudgetBytes = 0;
    /// Largest in-use peak of the recent frames; the idle pool is trimmed to the larger of this
    /// and the budget, so a frame never re-allocates what it needs every frame.
    uint64_t poolWorkingSetBytes = 0;
    /// Command encoders and Metal objects created for this frame; the driver cost per pass.
    uint64_t renderEncoders = 0;
    uint64_t blitEncoders = 0;
    uint64_t computeEncoders = 0;
    /// Physical images assigned to scheduled offscreen tasks, excluding presentation/content.
    uint64_t taskTargets_ = 0;
    /// Task outputs using an image whose previous scheduled lifetime has ended.
    uint64_t taskTargetReuses_ = 0;
    /// Native allocation bytes of those distinct images, including driver alignment.
    uint64_t taskTargetBytes_ = 0;
    /// Texels blits write: each copy's size, and every level below the base of a mipmap generation.
    uint64_t blitPixels = 0;
    /// The atlas update's compute work: dispatches in its one
    /// compute encoder, and the staging texels they write.
    uint64_t atlasDispatches = 0;
    uint64_t atlasDispatchTexels = 0;
    /// Surfaces, passes and attachment pixels by reason, indexed by `RenderPassReason`.
    std::array<PassReasonTotals, renderPassReasonCount> reasons{};
    /// Render passes on the frame's target: its first segment and every resumption after another
    /// pass interrupted it.
    uint64_t frameTargetSegments = 0;
    /// The frame target's backend identity while the frame is encoded; 0 until it is chosen.
    uintptr_t frameTarget = 0;
    /// The requested extent of every surface acquired this frame, by backend identity; the latest
    /// request wins for a surface reissued after a release.
    std::unordered_map<uintptr_t, std::pair<uint32_t, uint32_t>> requestedExtents;
    /// Render encoders that load the attachment the encoder just before them rendered to, with
    /// no other encoder between: passes one encoder could have served. Counted with pass details.
    uint64_t reopenedPasses = 0;
    /// Attachment verification (`IPR_ATTACHMENT_VERIFY=1`): reads of a discarded or memoryless
    /// attachment after its pass, and stored attachment writes nothing read.
    uint64_t attachmentViolations = 0;
    uint64_t unreadAttachmentWrites = 0;
    uint64_t passDescriptors = 0;
    /// Buffers and textures created outside the pool during the frame.
    uint64_t bufferAllocations = 0;
    uint64_t textureAllocations = 0;
    /// Redraw requests received since the previous frame and host callbacks issued for them.
    uint64_t redrawRequests = 0;
    uint64_t redrawCallbacks = 0;
    /// Dependency-graph rebuilds; 0 on a frame whose routing inputs were unchanged.
    uint64_t dependencyBuilds = 0;
    /// 1 when the frame was skipped because nothing could have changed the output.
    uint64_t skippedUnchanged = 0;
    /// Bytes of decoded image textures the renderer keeps between frames, outside the atlases.
    uint64_t imageTextureBytes = 0;
    /// The renderer's `ResourceBudget` at the end of the frame: its total, the resident bytes of
    /// every category, the cache entries it retired while in flight, and the cache entries it
    /// admitted, rejected and evicted during the frame.
    uint64_t resourceBudgetBytes = 0;
    uint64_t resourceResidentBytes = 0;
    uint64_t resourceRetiredBytes = 0;
    uint64_t resourceAdmissions = 0;
    uint64_t resourceRejections = 0;
    uint64_t resourceEvictions = 0;

    /// Pass details, filled only when requested: every encoder, every draw and the layers each
    /// draw composites, with the names of the named layers among them.
    bool recordsPasses = false;
    std::vector<RenderPassRecord> passes;
    std::vector<DrawRecord> draws;
    std::vector<uint64_t> drawLayers;
    std::unordered_map<uint64_t, std::string> layerNames;
    /// `RenderPassRecord::target` by backend attachment identity.
    std::unordered_map<uintptr_t, uint32_t> passTargets;
};

const char *description(RenderPassReason reason);

const char *description(EncoderKind kind);

/// One `key=value` line per pass, each followed by its draws, as the host's pass log prints.
std::vector<std::string> passDescriptions(const FrameMetrics &metrics);

/// The status as a lowercase identifier.
const char *description(FrameStatus status);

/// The metrics as `key=value` pairs in the order of the frame trace line.
std::string description(const FrameMetrics &metrics);

} // namespace ipr
