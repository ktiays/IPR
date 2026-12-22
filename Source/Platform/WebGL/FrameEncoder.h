//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameDescription.h"
#include "Rendering/FrameSchedule.h"
#include "WebGL/Device.h"
#include "WebGL/MipmapGenerator.h"
#include "WebGL/SurfaceTable.h"
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <memory>
#include <span>
#include <vector>

namespace ipr::webgl {

/// What a draw body renders into: the pass's output and the extent of it the pass is valid for.
struct DrawTarget {
    Texture *texture = nullptr;
    uint32_t width = 0;
    uint32_t height = 0;
};

/// A native draw, run inside its operation's pass: the pass's framebuffer is bound, its viewport and
/// scissor cover the attachment, and the draw sets every other state it needs through `state`.
using RenderDraw = std::function<void(StateCache &state, const DrawTarget &target)>;
/// Work between passes whose body is the backend's: host bytes written into a texture, or a mip chain
/// built level by level with fragment passes (the WebGPU backend's compute kernels). The body binds every
/// framebuffer and state it uses.
using NativeBlit = std::function<void(StateCache &state)>;

/// The native half of a recorded operation (`rendering::FrameOperation`, kept by the Core `FrameRecorder`
/// at the same index), as `webgpu::OperationBody`. WebGL 2 has no compute passes.
struct OperationBody {
    std::vector<RenderDraw> draws;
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

/// The GL commands of a frame, in the schedule's order: WebGPU's command buffer. They run after the
/// frame's uploads are written (`LayerRenderer::renderFrame`), as a WebGPU submission runs after its queue
/// writes.
class CommandList {
public:
    explicit operator bool() const { return !commands_.empty(); }
    void append(std::function<void()> command) { commands_.push_back(std::move(command)); }
    void execute();
    size_t size() const { return commands_.size(); }

private:
    std::vector<std::function<void()>> commands_;
};

/// Records a frame's operations into a Core `FrameRecorder`, keeps their native bodies, and encodes the
/// passes of Core's schedule into a command list, as `webgpu::FrameEncoder` encodes them into a command
/// encoder.
///
/// A pass binds its output's framebuffer and covers it with viewport and scissor, then:
/// - **Load.** A pass that needs the old contents loads them; any other clears to its clear color, as on
///   WebGPU, which has no "don't care" load.
/// - **Store.** A `dontCare` store invalidates the attachment at the pass's end
///   (`glInvalidateFramebuffer`), so tiled GPUs skip the writeback.
/// - **Copies** are `glBlitFramebuffer` between the levels' framebuffers, with the scissor test off; a copy
///   into the drawing buffer flips rows, as the drawing buffer is bottom-up.
///
/// Before each pass the encoder checks its transitions as WebGPU's does: a usage the texture was not
/// created for is a defect (`usageDefectCount`), and a pass sampling its own attachment is a feedback
/// loop GL leaves undefined (`usageConflictCount`). Debug builds also read `glGetError` after every pass.
class FrameEncoder {
public:
    struct ScheduleStatistics {
        size_t passes = 0;
        size_t transitions = 0;
        size_t dependencies = 0;
        size_t resources = 0;
        size_t segments = 0;
        bool presents = false;
    };

    FrameEncoder(Device &device, SurfaceTable &surfaces);
    FrameEncoder(const FrameEncoder &) = delete;
    FrameEncoder &operator=(const FrameEncoder &) = delete;

    rendering::FrameRecorder &frameRecorder() { return frame_; }
    const rendering::FrameRecorder &frame() const { return frame_; }
    SurfaceTable &surfaces() { return surfaces_; }
    MipmapGenerator &mipmaps() { return mipmaps_; }
    Device &device() { return device_; }
    /// The command stream every operation of a frame records into: one command list per frame.
    const void *commandStream() const { return this; }

    // MARK: Recording. Operations are attributed to the recorder's current attribution.

    size_t beginDraw(const DrawPassDescriptor &descriptor);
    void addDraw(size_t operation, std::initializer_list<rendering::SurfaceRef> reads, RenderDraw draw);
    void addDraw(size_t operation, const std::vector<rendering::SurfaceRef> &reads, RenderDraw draw);
    void addCompositeRun(size_t operation, const rendering::CompositeRun &run, const std::vector<rendering::SurfaceRef> &reads, RenderDraw draw);
    void endDraw(size_t operation);
    /// A draw operation of one draw: `beginDraw`, `addDraw` and `endDraw`.
    size_t appendDraw(const DrawPassDescriptor &descriptor, std::initializer_list<rendering::SurfaceRef> reads, RenderDraw draw);
    size_t appendBlit(std::vector<rendering::BlitStep> steps);
    size_t appendNativeBlit(
        std::span<const rendering::SurfaceRef> reads,
        std::span<const rendering::SurfaceRef> writes,
        NativeBlit blit
    );
    size_t appendNativeBlit(
        std::initializer_list<rendering::SurfaceRef> reads,
        std::initializer_list<rendering::SurfaceRef> writes,
        NativeBlit blit
    ) {
        return appendNativeBlit(
            std::span<const rendering::SurfaceRef>(reads.begin(), reads.size()),
            std::span<const rendering::SurfaceRef>(writes.begin(), writes.size()),
            std::move(blit)
        );
    }
    size_t appendNativeBlit(
        std::initializer_list<rendering::SurfaceRef> reads,
        const std::vector<rendering::SurfaceRef> &writes,
        NativeBlit blit
    ) {
        return appendNativeBlit(
            std::span<const rendering::SurfaceRef>(reads.begin(), reads.size()),
            std::span<const rendering::SurfaceRef>(writes.data(), writes.size()),
            std::move(blit)
        );
    }
    size_t appendAccessRecord(std::function<void()> callback);

    // MARK: Encoding

    void encode();
    bool encodeAll(const char *occasion);
    void finishFrame();
    /// The frame's commands, ready to run; empty when nothing was encoded.
    CommandList finishCommands();
    void discard();

    // MARK: Validation & Audits

    void setValidatesUsages(bool validates) { validatesUsages_ = validates; }
    bool validatesUsages() const { return validatesUsages_; }
    void setAuditsDeclarations(bool audits) { auditsDeclarations_ = audits; }
    bool auditsDeclarations() const { return auditsDeclarations_; }
    uint64_t usageDefectCount() const { return usageDefects_; }
    uint64_t usageConflictCount() const { return usageConflicts_; }
    uint64_t invalidBlitStepCount() const { return invalidBlitSteps_; }
    uint64_t invalidDrawStepCount() const { return invalidDrawSteps_; }
    uint64_t compositeRunCount() const { return compositeRuns_; }
    uint64_t filterApplicationCount() const { return filterApplications_; }
    uint64_t filterApplicationOutputCount() const { return filterApplicationOutputs_; }
    uint64_t contentRasterizationCount() const { return contentRasterizations_; }
    uint64_t auditedOperationCount() const { return auditedOperations_; }
    uint64_t undeclaredAccessCount() const { return counters_->undeclaredAccesses; }
    uint64_t auditedAccessCount() const { return counters_->auditedAccesses; }
    uint64_t uncoveredAccessCount() const { return counters_->uncoveredAccesses; }
    uint64_t failedOperationCount() const { return counters_->failedOperations; }
    uint64_t encodedPassCount() const { return encodedPasses_; }
    const ScheduleStatistics &lastSchedule() const { return lastSchedule_; }

private:
    struct AuditCounters {
        uint64_t undeclaredAccesses = 0;
        uint64_t auditedAccesses = 0;
        uint64_t uncoveredAccesses = 0;
        uint64_t failedOperations = 0;
    };

    void validateTransitions(const rendering::ScheduledPass &pass);
    void auditDrawSteps(size_t index, const OperationBody &body);
    void encodePass(const rendering::ScheduledPass &pass);
    void encodeDraw(const rendering::ScheduledPass &pass);
    void encodeBlit(const rendering::ScheduledPass &pass);
    bool outputPreservesContents(const rendering::ScheduledPass &pass, const rendering::SurfaceRef &output) const;
    size_t append(rendering::FrameOperationKind kind);

    Device &device_;
    SurfaceTable &surfaces_;
    MipmapGenerator mipmaps_;
    rendering::FrameRecorder frame_;
    std::vector<OperationBody> bodies_;
    CommandList commands_;
    #if defined(IPR_DEBUG)
    bool validatesUsages_ = true;
    bool auditsDeclarations_ = true;
    #else
    bool validatesUsages_ = false;
    bool auditsDeclarations_ = false;
    #endif
    uint64_t usageDefects_ = 0;
    uint64_t usageConflicts_ = 0;
    uint64_t invalidBlitSteps_ = 0;
    uint64_t invalidDrawSteps_ = 0;
    uint64_t compositeRuns_ = 0;
    uint64_t filterApplications_ = 0;
    uint64_t filterApplicationOutputs_ = 0;
    uint64_t contentRasterizations_ = 0;
    uint64_t auditedOperations_ = 0;
    uint64_t encodedPasses_ = 0;
    std::shared_ptr<AuditCounters> counters_ = std::make_shared<AuditCounters>();
    ScheduleStatistics lastSchedule_{};
};

/// The usages a texture needs for a transition to `usage`.
uint8_t requiredTextureUsage(rendering::ResourceUsage usage);

/// Copies a region between two textures' level 0 with `glBlitFramebuffer`, flipping rows into the drawing
/// buffer; the scissor test is off afterwards.
void blitRegion(
    StateCache &state,
    Texture &source,
    uint32_t sourceX,
    uint32_t sourceY,
    uint32_t width,
    uint32_t height,
    Texture &destination,
    uint32_t destinationX,
    uint32_t destinationY
);

} // namespace ipr::webgl
