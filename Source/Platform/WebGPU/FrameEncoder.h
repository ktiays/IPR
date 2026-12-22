//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameDescription.h"
#include "Rendering/FrameSchedule.h"
#include "WebGPU/Device.h"
#include "WebGPU/MipmapGenerator.h"
#include "WebGPU/SurfaceTable.h"
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <vector>

namespace ipr::webgpu {

/// What a draw body encodes into: the pass's output and the extent of it the pass is valid for.
struct DrawTarget {
    Texture *texture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};

/// A native draw, encoded into its operation's render pass.
using RenderDraw = std::function<void(WGPURenderPassEncoder encoder, const DrawTarget &target)>;
/// Copy work whose body is the backend's (a buffer copied into a texture), encoded between passes.
using NativeBlit = std::function<void(WGPUCommandEncoder encoder)>;
/// A compute dispatch, encoded into its operation's compute pass.
using ComputeDispatch = std::function<void(WGPUComputePassEncoder encoder)>;

/// The native half of a recorded operation (`rendering::FrameOperation`, kept by the Core
/// `FrameRecorder` at the same index), as `metal::TaskBody` is Metal's. Blit operations need none:
/// their steps are Core values (`FrameOperation::blitSteps`).
struct OperationBody {
    /// A draw operation's native draws, in order (`DrawStepKind::native`).
    std::vector<RenderDraw> draws;
    /// A compute operation's dispatches, in order: the first opened the pass, the later ones joined it
    /// (`rendering::FrameRecorder::joinComputeOperation`).
    std::vector<ComputeDispatch> dispatches;
    /// A blit operation's copies that are not Core blit steps.
    NativeBlit blit;
    std::function<void()> accessRecord;
};

/// How a draw operation's pass treats its output.
struct DrawPassDescriptor {
    rendering::SurfaceRef output;
    rendering::LoadAction load = rendering::LoadAction::dontCare;
    rendering::StoreAction store = rendering::StoreAction::store;
    rendering::ClearColor clearColor;
    /// The extent of the output the pass is valid for; 0 for the allocated extent.
    uint32_t width = 0;
    uint32_t height = 0;
};

/// Records a frame's operations into a Core `FrameRecorder`, keeps their native bodies, and encodes
/// the passes of Core's schedule into one WebGPU command encoder.
///
/// WebGPU synchronizes for the application, so a transition needs no barrier. Before each pass the
/// encoder realizes its transitions as WebGPU requires them:
/// - **Creation usage.** The usage a transition moves to must be among the texture's creation usages;
///   one that is not is a defect, counted and reported (`usageDefectCount`).
/// - **Usage scopes.** Inside one render pass a texture is an attachment or sampled, never both, and a
///   storage write excludes other uses in one dispatch. A transition that asks for both is a defect to
///   report, not to work around (`usageConflictCount`).
/// - **Old contents.** A draw whose output's previous contents are not needed loads with `clear`:
///   WebGPU has no "don't care" load, and a clear is cheap on tiled GPUs.
class FrameEncoder {
public:
    FrameEncoder(Device &device, SurfaceTable &surfaces);
    FrameEncoder(const FrameEncoder &) = delete;
    FrameEncoder &operator=(const FrameEncoder &) = delete;

    rendering::FrameRecorder &frameRecorder() { return frame_; }
    const rendering::FrameRecorder &frame() const { return frame_; }
    SurfaceTable &surfaces() { return surfaces_; }
    MipmapGenerator &mipmaps() { return mipmaps_; }
    /// The command stream every operation of a frame records into: one command encoder per frame.
    const void *commandStream() const { return this; }

    // MARK: Recording. Operations are attributed to the recorder's current attribution.

    /// Opens a draw operation; `endDraw` completes it.
    size_t beginDraw(const DrawPassDescriptor &descriptor);
    /// Adds a native draw reading `reads` to the open draw operation `operation`.
    void addDraw(size_t operation, std::initializer_list<rendering::SurfaceRef> reads, RenderDraw draw);
    void addDraw(size_t operation, const std::vector<rendering::SurfaceRef> &reads, RenderDraw draw);
    /// Adds a composite run (`DrawStepKind::composite`) reading `reads` to the open draw operation
    /// `operation`; `draw` is its encoding, prepared from the run (`prepareCompositeRun`).
    void addCompositeRun(size_t operation, const rendering::CompositeRun &run, const std::vector<rendering::SurfaceRef> &reads, RenderDraw draw);
    void endDraw(size_t operation);
    /// Appends a blit operation of Core steps.
    size_t appendBlit(std::vector<rendering::BlitStep> steps);
    /// Appends a blit operation whose copies are the backend's (`FrameOperation::blitSteps` empty): it
    /// reads `reads` and writes `writes` (transfer source and destination in the schedule).
    size_t appendNativeBlit(
        std::initializer_list<rendering::SurfaceRef> reads,
        std::initializer_list<rendering::SurfaceRef> writes,
        NativeBlit blit
    );
    /// Adds a dispatch to the open compute operation, or to a new one; returns the operation.
    size_t addComputeDispatch(
        std::initializer_list<rendering::SurfaceRef> reads,
        std::initializer_list<rendering::SurfaceRef> writes,
        ComputeDispatch dispatch
    );

    // MARK: Encoding

    /// Encodes every complete operation, pass by pass as the Core schedule gives them
    /// (`FrameRecorder::scheduleEncodable`), and stops at the first draw operation still open.
    void encode();
    /// Encodes every operation. An open draw operation here is a defect (`occasion` says where): it is
    /// reported and the frame fails. Returns whether every operation was encoded.
    bool encodeAll(const char *occasion);
    /// Ends the frame's schedule (`FrameRecorder::finishSchedule`) once every operation is encoded.
    void finishFrame();
    /// The frame's commands, ready to submit; null when nothing was encoded. The next operation
    /// encoded starts a new command encoder.
    CommandBufferHandle finishCommands();
    /// Drops every operation and command not yet finished and starts a new generation.
    void discard();

    // MARK: Validation

    /// Whether transitions are checked against creation usages and usage scopes. On in debug builds.
    void setValidatesUsages(bool validates) { validatesUsages_ = validates; }
    bool validatesUsages() const { return validatesUsages_; }
    uint64_t usageDefectCount() const { return usageDefects_; }
    uint64_t usageConflictCount() const { return usageConflicts_; }
    /// Blit steps that named no surface, a region outside one, or formats that cannot be copied.
    uint64_t invalidBlitStepCount() const { return invalidBlitSteps_; }
    /// Operations whose body could not be encoded (no output view, a chain without a pipeline).
    uint64_t failedOperationCount() const { return failedOperations_; }
    uint64_t encodedPassCount() const { return encodedPasses_; }

private:
    WGPUCommandEncoder commandEncoder();
    void validateTransitions(const rendering::ScheduledPass &pass);
    void encodePass(const rendering::ScheduledPass &pass);
    void encodeDraw(const rendering::ScheduledPass &pass);
    void encodeBlit(size_t index);
    bool outputPreservesContents(const rendering::ScheduledPass &pass, const rendering::SurfaceRef &output) const;
    size_t append(rendering::FrameOperationKind kind);

    Device &device_;
    SurfaceTable &surfaces_;
    MipmapGenerator mipmaps_;
    rendering::FrameRecorder frame_;
    std::vector<OperationBody> bodies_;
    CommandEncoderHandle commandEncoder_;
    #if defined(IPR_DEBUG)
    bool validatesUsages_ = true;
    #else
    bool validatesUsages_ = false;
    #endif
    uint64_t usageDefects_ = 0;
    uint64_t usageConflicts_ = 0;
    uint64_t invalidBlitSteps_ = 0;
    uint64_t failedOperations_ = 0;
    uint64_t encodedPasses_ = 0;
};

/// The creation usages a texture needs for a transition to `usage`: none for `none` and `present`.
WGPUTextureUsage requiredTextureUsage(rendering::ResourceUsage usage);

} // namespace ipr::webgpu
