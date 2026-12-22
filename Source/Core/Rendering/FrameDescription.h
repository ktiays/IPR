//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/CompositeDraw.h"
#include "Rendering/FrameMetrics.h"
#include "Rendering/FrameSchedule.h"
#include "Rendering/SurfaceRegistry.h"
#include "Scene/Layer.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace ipr::rendering {

/// What a frame operation encodes.
enum class FrameOperationKind : uint8_t {
    /// A render pass drawing into `FrameOperation::output`.
    draw,
    /// Copies and mipmap generation.
    blit,
    /// Compute dispatches, consecutive ones joined into one operation (`FrameRecorder::joinComputeOperation`).
    compute,
    /// An attachment access log event recorded in order with the operations (`IPR_ATTACHMENT_VERIFY` only).
    accessRecord,
};

/// How a draw operation's pass starts from its output's contents.
enum class LoadAction : uint8_t {
    dontCare,
    load,
    clear,
};

/// Whether a draw operation's pass keeps what it drew.
enum class StoreAction : uint8_t {
    store,
    dontCare,
};

struct ClearColor {
    double red = 0;
    double green = 0;
    double blue = 0;
    double alpha = 0;
};

/// The surfaces an operation declares it reads or writes: a few held in place, more in a list. The
/// order and repetitions of the declarations are kept.
class SurfaceList {
public:
    void append(SurfaceRef surface);

    size_t size() const { return count_; }

    bool empty() const { return count_ == 0; }

    const SurfaceRef &operator[](size_t index) const {
        return index < inline_.size() ? inline_[index] : overflow_[index - inline_.size()];
    }

    /// Whether `surface` (by identity) is among the declarations.
    bool contains(const Surface *surface) const;

private:
    std::array<SurfaceRef, 8> inline_;
    size_t count_ = 0;
    std::vector<SurfaceRef> overflow_;
};

/// What one step of a blit operation does.
enum class BlitStepKind : uint8_t {
    /// Copies a region of `source` to `destination` (level 0 of each).
    copy,
    /// Generates every mipmap level of `destination` from its level 0.
    generateMipmaps,
};

/// One step of a blit operation, in the order its encoder runs them. Regions are in
/// texels of each surface's level 0.
struct BlitStep {
    BlitStepKind kind = BlitStepKind::copy;
    SurfaceRef source;
    uint32_t sourceX = 0;
    uint32_t sourceY = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    SurfaceRef destination;
    uint32_t destinationX = 0;
    uint32_t destinationY = 0;

    static BlitStep copy(
        SurfaceRef source,
        uint32_t sourceX,
        uint32_t sourceY,
        uint32_t width,
        uint32_t height,
        SurfaceRef destination,
        uint32_t destinationX,
        uint32_t destinationY
    );
    static BlitStep generateMipmaps(SurfaceRef surface);
};

/// Whether `step` names its surfaces and, for a copy, a non-empty region inside the allocated
/// extent of both (`SurfaceDescription`). A backend encodes only valid steps.
bool isValidBlitStep(const BlitStep &step);

/// What one draw of a draw operation is.
enum class DrawStepKind : uint8_t {
    /// A composite run: `FrameDescription::compositeRuns[index]`.
    composite,
    /// A draw whose body is still the backend's: its `index`th native draw of the operation.
    native,
};

/// One draw of a draw operation, in the order the pass encodes them.
struct DrawStep {
    DrawStepKind kind = DrawStepKind::native;
    /// A composite step's run in `FrameDescription::compositeRuns`; a native step's draw among its
    /// operation's native draws, in order.
    uint32_t index = 0;
    /// The operation the step draws in.
    uint32_t operation = 0;
};

/// One operation of a frame: what it writes and reads, how a draw operation's pass loads and stores
/// its output, its attribution, and whether its recording is complete. Backend-owned encoding bodies
/// are indexed alongside this array.
struct FrameOperation {
    FrameOperationKind kind = FrameOperationKind::draw;
    RenderPassReason reason = RenderPassReason::unattributed;
    /// Render identifier of the layer the operation is attributed to; 0 for none.
    uint64_t owner = 0;
    /// The command stream the operation is encoded into (the backend's command buffer): an identity
    /// Core compares and never interprets.
    const void *commandStream = nullptr;
    /// A draw operation's output and the extent of it the pass is valid for, in pixels.
    SurfaceRef output;
    uint32_t outputWidth = 0;
    uint32_t outputHeight = 0;
    LoadAction load = LoadAction::dontCare;
    StoreAction store = StoreAction::store;
    ClearColor clearColor;
    /// The pass clears its output on load.
    bool clears = false;
    /// The operation owns its encoder outright (every kind but `draw`).
    bool exclusive = false;
    bool mipmapped = false;
    /// The recording is complete: a draw operation's pass was ended; every other kind on creation.
    bool ended = false;
    /// Surfaces the operation reads and, beside a draw operation's output, the ones it writes.
    SurfaceList reads;
    SurfaceList writes;
    /// A blit operation's steps. Empty for a backend-managed readback blit.
    std::vector<BlitStep> blitSteps;
    /// How many draw steps and composite runs a draw operation recorded; the steps are
    /// the frame's `drawSteps` that name this operation.
    uint32_t drawStepCount = 0;
    uint32_t compositeRunCount = 0;
};

/// What a group of operations is.
enum class OperationGroupKind : uint8_t {
    /// The operations one filter recorded while it was applied (`FilterPass::apply`).
    filterApplication,
    /// The operations that rasterized contents into their atlas slots: the staged contents' kernels
    /// and the copies into the slots (`ContentRasterization`).
    contentRasterization,
};

/// One content rasterized into a slot: what was rasterized where. The content itself is rasterized
/// by the backend's content registry.
struct ContentRasterization {
    /// The content's rasterizer, an identity Core never interprets.
    const void *content = nullptr;
    /// The slot's surface and its rectangle in texels.
    SurfaceRef destination;
    uint32_t destinationX = 0;
    uint32_t destinationY = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    /// Only this region of the content's raster (its bands), in the content's raster pixels.
    bool regionOnly = false;
    Rect region;
    /// Whether the content's rasterization succeeded.
    bool rasterized = false;
};

/// A run of operations that one backend execution unit recorded: a filter application or a
/// content rasterization. A backend that does not execute the unit itself sees its boundary, its
/// external inputs and its output. Groups do not nest.
struct OperationGroup {
    OperationGroupKind kind = OperationGroupKind::filterApplication;
    /// The filter model or, for a content rasterization, null; an identity Core never interprets.
    const void *model = nullptr;
    /// The operations recorded inside the group: `firstOperation` up to `endOperation`.
    size_t firstOperation = 0;
    size_t endOperation = 0;
    /// The first operation was open when the group began and also holds work recorded before it: a
    /// compute dispatch joins the open compute operation (`FrameRecorder::joinComputeOperation`).
    bool sharesFirstOperation = false;
    /// What the unit read from outside it and what it produced.
    SurfaceList inputs;
    SurfaceRef output;
    std::vector<ContentRasterization> rasterizations;
};

/// The operations of one frame, in the order they are encoded.
struct FrameDescription {
    std::vector<FrameOperation> operations;
    std::vector<OperationGroup> groups;
    /// The draw operations' draws, in recording order, each naming its operation. A draw operation's
    /// own steps, in this order, are its encode order.
    std::vector<DrawStep> drawSteps;
    /// The composite runs the steps name, and the batches the runs hold. One array each for the
    /// frame, so a frame that records as many as the last allocates nothing for them.
    std::vector<CompositeRun> compositeRuns;
    std::vector<CompositeBatch> compositeBatches;
};

/// Who the operations recorded now are attributed to: the reason of their pass and the layer that
/// owns it (`FrameRecorder::attribution`).
struct Attribution {
    RenderPassReason reason = RenderPassReason::unattributed;
    const Layer *layer = nullptr;

    /// The layer's render identifier, or 0.
    uint64_t owner() const { return layer ? layer->renderID() : 0; }
};

/// Records a frame's operations and tracks which of them a backend has encoded. A renderer keeps
/// one and serves every frame with it: storage keeps its capacity, and each frame records under a
/// new generation, so a reference to an operation of an earlier frame is detected.
class FrameRecorder {
public:
    /// Appends an operation of `kind`; every kind but `draw` is exclusive and complete at once.
    size_t append(FrameOperationKind kind, const void *commandStream, RenderPassReason reason, uint64_t owner);

    std::pair<size_t, bool> joinComputeOperation(const void *commandStream, RenderPassReason reason, uint64_t owner);
    /// Appends a blit operation of `steps`; it reads every copy's source and writes every copy's
    /// destination, and reads and writes every surface whose mipmaps it generates.
    size_t appendBlit(const void *commandStream, RenderPassReason reason, uint64_t owner, std::vector<BlitStep> steps);
    /// No group: what `beginGroup` returns while another group is open.
    static constexpr size_t kNoGroup = static_cast<size_t>(-1);
    /// Starts a group: the operations recorded until `endGroup` belong to it. Returns its index, or
    /// `kNoGroup` while another group is open: work recorded inside a group (a filter that draws
    /// through the renderer) belongs to that group.
    size_t beginGroup(OperationGroupKind kind, const void *model);
    /// Ends the open group `index`; `kNoGroup` does nothing.
    void endGroup(size_t index);
    OperationGroup &group(size_t index) { return description_.groups[index]; }

    /// Records a native draw of the draw operation `operation`.
    void appendNativeDrawStep(size_t operation);
    /// The batch storage to take a composite run into (`CompositeBatcher::takeRun`).
    std::vector<CompositeBatch> &compositeBatches() { return description_.compositeBatches; }
    /// Records the composite run `run`, whose batches are in `compositeBatches`, as a draw of the
    /// draw operation `operation`.
    void appendCompositeRun(size_t operation, CompositeRun run);

    FrameOperation &operation(size_t index) { return description_.operations[index]; }

    const FrameDescription &description() const { return description_; }

    const std::vector<FrameOperation> &operations() const { return description_.operations; }

    uint64_t generation() const { return generation_; }

    /// Whether `index` refers to an operation of this frame recorded under `generation`.
    bool isCurrent(size_t index, uint64_t generation) const {
        return generation == generation_ && index < description_.operations.size();
    }

    /// Operations a backend has encoded, from the first.
    size_t encodedCount() const { return encoded_; }

    /// The end of the run of complete operations starting at the first one not encoded: the
    /// backend may encode up to it, and stops at the first draw operation still open.
    size_t encodableEnd() const;

    /// The backend encoded every operation before `end`.
    void markEncoded(size_t end);

    /// Operations recorded and not yet encoded.
    size_t pendingOperations() const { return description_.operations.size() - encoded_; }

    /// Called where every operation had to be encoded: returns true if every one was. Otherwise a
    /// draw operation was left open, a defect: it is reported (`occasion` says where it was found)
    /// and the recorder is marked failed.
    bool requireAllEncoded(const char *occasion);

    /// Whether an operation was found open where every operation had to be encoded; the frame is
    /// then abandoned.
    bool failed() const { return failed_; }

    /// Drops every operation and starts a new generation (a frame's start and end).
    void discard();

    // MARK: Attribution

    /// Attributes the operations recorded from now on to `reason` and `layer`, and returns the
    /// attribution it replaces, which the matching `restoreAttribution` puts back. An unattributed
    /// reason keeps the current one, and a null layer the current layer. The builder brackets each
    /// layer's and group's work (`AttributionScope`); a backend brackets its own (a solid fill's raster,
    /// the final copy) the same way. Each scope keeps what it replaced, so nesting costs no storage.
    Attribution pushAttribution(RenderPassReason reason, const Layer *layer) {
        const Attribution previous = attribution_;
        if (reason != RenderPassReason::unattributed) {
            attribution_.reason = reason;
        }
        if (layer) {
            attribution_.layer = layer;
        }
        ++attributionDepth_;
        return previous;
    }
    void restoreAttribution(const Attribution &previous);
    /// The current attribution.
    const Attribution &attribution() const { return attribution_; }
    /// Scopes open now.
    size_t attributionDepth() const { return attributionDepth_; }
    /// Makes `base` the current attribution with no scope open (a recording scope's start).
    void setAttributionBase(Attribution base) {
        attribution_ = base;
        attributionDepth_ = 0;
    }

    // MARK: Schedule

    /// The schedule of the operations scheduled so far (`FrameScheduler`).
    const FrameSchedule &schedule() const { return scheduler_.schedule(); }
    const FrameScheduler &scheduler() const { return scheduler_; }
    /// Schedules the operations up to `encodableEnd` and returns the range of passes it added, which
    /// the backend encodes in order.
    std::pair<size_t, size_t> scheduleEncodable();
    /// The frame's target and the surface it presents, once the frame decides them.
    void setFrameTarget(SurfaceRef target) { scheduler_.setFrameTarget(std::move(target)); }
    void setPresentedSurface(SurfaceRef surface) { scheduler_.setPresentedSurface(std::move(surface)); }
    /// Ends the frame's schedule: its frame-target segments and presentation (`FrameScheduler::finish`).
    void finishSchedule() { scheduler_.finish(); }

private:
    FrameDescription description_;
    FrameScheduler scheduler_;
    Attribution attribution_;
    size_t attributionDepth_ = 0;
    /// The group being recorded, or `kNoGroup`.
    size_t openGroup_ = kNoGroup;
    size_t encoded_ = 0;
    uint64_t generation_ = 1;
    bool failed_ = false;
};

/// Attributes the operations recorded while it is alive (`FrameRecorder::pushAttribution`); nothing
/// without a recorder.
class AttributionScope {
public:
    AttributionScope(FrameRecorder *recorder, RenderPassReason reason, const Layer *layer) : recorder_(recorder) {
        if (recorder_) {
            previous_ = recorder_->pushAttribution(reason, layer);
        }
    }

    ~AttributionScope() {
        if (recorder_) {
            recorder_->restoreAttribution(previous_);
        }
    }

    AttributionScope(const AttributionScope &) = delete;
    AttributionScope &operator=(const AttributionScope &) = delete;

private:
    FrameRecorder *recorder_;
    Attribution previous_;
};

} // namespace ipr::rendering
