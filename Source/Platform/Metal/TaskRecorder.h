//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#import <Metal/Metal.h>
#include "Metal/SurfaceTable.h"
#include "Rendering/CornerMask/CornerMaskDraw.h"
#include "Rendering/FrameDescription.h"
#include "Rendering/FrameMetrics.h"
#include <array>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <utility>
#include <vector>

namespace ipr::metal {

/// Where a task draws: its target and the region of it the task owns. Currently every task owns
/// its whole texture at the origin.
struct TaskPlacement {
    id<MTLTexture> target = nil;
    uint32_t originX = 0;
    uint32_t originY = 0;
    uint32_t width = 0;
    uint32_t height = 0;

    bool operator==(const TaskPlacement &other) const {
        return target == other.target && originX == other.originX && originY == other.originY && width == other.width &&
            height == other.height;
    }
};

/// Encodes a render task's draws into `encoder`, which targets `placement`.
using RenderTaskDraw = std::function<void(id<MTLRenderCommandEncoder> encoder, const TaskPlacement &placement)>;
using BlitTaskDraw = std::function<void(id<MTLBlitCommandEncoder> encoder)>;
using ComputeTaskDraw = std::function<void(id<MTLComputeCommandEncoder> encoder)>;

/// The textures a task reads: a few held in place, more in a list.
class TaskInputs {
public:
    void append(id<MTLTexture> texture) {
        if (!texture) {
            return;
        }
        if (count_ < inline_.size()) {
            inline_[count_] = texture;
        } else {
            overflow_.push_back(texture);
        }
        ++count_;
    }

    size_t size() const { return count_; }

    id<MTLTexture> operator[](size_t index) const { return index < inline_.size() ? inline_[index] : overflow_[index - inline_.size()]; }

    id<MTLTexture> front() const { return (*this)[0]; }

private:
    std::array<id<MTLTexture>, 8> inline_;
    size_t count_ = 0;
    std::vector<id<MTLTexture>> overflow_;
};

/// The colour attachments a render pass opens with.
enum class RenderPassAttachments : uint8_t {
    /// Attachment 0 and the auxiliary attachment every IPR pipeline declares (`Metal/AuxiliaryAttachment.h`).
    withAuxiliary,
    targetOnly,
};

/// The native half of a recorded operation (`rendering::FrameOperation`, kept by the Core
/// `FrameRecorder` at the same index): the command buffer it is encoded into, its encoder label and
/// the closures that encode it.
struct TaskBody {
    id<MTLCommandBuffer> commandBuffer = nil;
    /// The encoder label (`IPR_PASS_LABELS`), or nil.
    NSString *label = nil;
    /// A render task's colour attachments.
    RenderPassAttachments attachments = RenderPassAttachments::withAuxiliary;
    /// A render task's draw. A pass that stays open while its caller continues (a draw list resumed
    /// after a nested group, a restore on a kept destination pass) receives further draws, encoded
    /// after this one on the same encoder.
    RenderTaskDraw draw;
    std::vector<RenderTaskDraw> laterDraws;
    /// A blit whose steps are not Core values (a readback into a buffer); others encode
    /// `rendering::FrameOperation::blitSteps`.
    BlitTaskDraw blitDraw;
    /// A compute task's dispatches, in order: the first opened the encoder, the later ones reused it
    /// (`rendering::FrameRecorder::joinComputeOperation`).
    std::vector<ComputeTaskDraw> computeDraws;
    std::function<void()> accessRecord;
};

/// The textures one operation's encoders actually touched while it was encoded, gathered by the
/// recording encoder (`RenderContext.mm`) while a `TaskAccessAuditScope` is alive: everything an
/// encoder binds or copies from as a read (a compute kernel's written textures included), a blit's
/// destinations and mipmapped textures as writes.
struct TaskAccessAudit {
    std::vector<const void *> reads;
    std::vector<const void *> writes;
};

/// Directs the recording encoders opened on this thread while alive into `audit`.
class TaskAccessAuditScope {
public:
    explicit TaskAccessAuditScope(TaskAccessAudit *audit);
    ~TaskAccessAuditScope();
    TaskAccessAuditScope(const TaskAccessAuditScope &) = delete;
    TaskAccessAuditScope &operator=(const TaskAccessAuditScope &) = delete;

private:
    TaskAccessAudit *previous_;
};

class TaskRecorder;

/// An open render task: the recorded task while a frame records, otherwise a native encoder that
/// encodes each draw as it is given. Copies refer to the same pass. A recorded handle belongs to
/// the frame that recorded it: using it in a later frame is a defect (an assertion in debug
/// builds; otherwise reported, and the draw is dropped).
class RenderPassTask {
public:
    RenderPassTask() = default;

    static RenderPassTask recorded(TaskRecorder *recorder, size_t index, uint64_t generation, TaskPlacement placement);

    static RenderPassTask immediate(id<MTLRenderCommandEncoder> encoder, TaskPlacement placement);

    explicit operator bool() const { return recorder_ != nullptr || encoder_ != nil; }

    bool operator==(const RenderPassTask &other) const {
        return recorder_ == other.recorder_ && index_ == other.index_ && generation_ == other.generation_ && encoder_ == other.encoder_;
    }

    /// The handle's identity for Core (`rendering::OpenPassIdentity`), equal exactly when the handles are.
    ipr::rendering::OpenPassIdentity identity() const {
        return {recorder_, (uint64_t)index_, generation_, (__bridge const void *)encoder_};
    }

    /// Adds a draw to the pass; `inputs` are the textures it reads.
    void draw(RenderTaskDraw draw) const;

    void draw(std::initializer_list<id<MTLTexture>> inputs, RenderTaskDraw draw) const;

    void drawReading(const id<MTLTexture> __strong *inputs, size_t count, RenderTaskDraw draw) const;

    void drawReading(const TaskInputs &inputs, RenderTaskDraw draw) const;

    /// Adds a composite run to the pass: the run is the draw's Core value, recorded in
    /// the frame's `drawSteps` and `compositeRuns`, and `draw` is the backend's encoding prepared from it; `inputs`
    /// are the textures it reads.
    void drawComposite(rendering::CompositeRun run, const TaskInputs &inputs, RenderTaskDraw draw) const;

    /// The batch storage to take the next composite run into: the recording frame's
    /// (`FrameDescription::compositeBatches`) for a recorded pass, a scratch array for an immediate one.
    std::vector<rendering::CompositeBatch> &compositeBatchStorage() const;

    /// Ends the pass. Ending an empty task does nothing.
    void end() const;

    /// The native encoder of an immediately encoded pass; nil for a recorded one.
    id<MTLRenderCommandEncoder> immediateEncoder() const { return encoder_; }

    /// Whether a recorded handle refers to a task of its recorder's current frame. An immediate
    /// handle or an empty one is never stale.
    bool isStale() const;

private:
    /// Whether this handle refers to a recorded operation of the current frame; false for an
    /// immediate or empty handle, and for a stale one, which is reported (`use` names the use).
    bool recorded(const char *use) const;
    /// Appends `draw` to the recorded body, after the draws already added.
    void appendBodyDraw(RenderTaskDraw draw) const;

    TaskRecorder *recorder_ = nullptr;
    size_t index_ = 0;
    uint64_t generation_ = 0;
    id<MTLRenderCommandEncoder> encoder_ = nil;
    TaskPlacement placement_;
};

/// The frame's recorded operations and their execution. The Core `FrameRecorder` holds each
/// operation's header (what it writes and reads, how its pass loads and stores, its attribution) and
/// the recording rules; this recorder keeps each operation's native body at the same index and
/// encodes the operations in recorded order. The renderer owns one recorder and serves every frame
/// with it, under a new generation each frame, so a handle from an earlier frame is detected
/// (`RenderPassTask::isStale`).
class TaskRecorder {
public:
    /// The table declared textures are registered with; `SurfaceTable::fallback()` without one.
    void setSurfaceTable(SurfaceTable *table) { surfaces_ = table; }

    SurfaceTable &surfaceTable() const { return surfaces_ ? *surfaces_ : SurfaceTable::fallback(); }

    size_t appendTask(rendering::FrameOperationKind kind, id<MTLCommandBuffer> commandBuffer, RenderPassReason reason, uint64_t owner);

    /// `rendering::FrameRecorder::joinComputeOperation` for `commandBuffer`.
    std::pair<size_t, bool>
    startComputeEncoder(id<MTLCommandBuffer> commandBuffer, RenderPassReason reason, uint64_t owner);

    /// `rendering::FrameRecorder::appendBlit` for `commandBuffer`.
    size_t appendBlit(id<MTLCommandBuffer> commandBuffer, RenderPassReason reason, uint64_t owner, std::vector<rendering::BlitStep> steps);
    /// `rendering::FrameRecorder::beginGroup` and `endGroup`.
    size_t beginGroup(rendering::OperationGroupKind kind, const void *model) { return frame_.beginGroup(kind, model); }
    void endGroup(size_t index);
    rendering::OperationGroup &group(size_t index) { return frame_.group(index); }
    rendering::FrameOperation &operation(size_t index) { return frame_.operation(index); }
    void appendNativeDrawStep(size_t index) { frame_.appendNativeDrawStep(index); }
    std::vector<rendering::CompositeBatch> &compositeBatches() { return frame_.compositeBatches(); }
    void appendCompositeRun(size_t index, const rendering::CompositeRun &run) { frame_.appendCompositeRun(index, run); }

    TaskBody &body(size_t index) { return bodies_[index]; }

    /// The frame's operations as Core records them.
    const rendering::FrameRecorder &frame() const { return frame_; }
    rendering::FrameRecorder &frameRecorder() { return frame_; }

    /// Declares that operation `index` reads or writes `texture`, registered with the surface table.
    void declareRead(size_t index, id<MTLTexture> texture);
    void declareWrite(size_t index, id<MTLTexture> texture);

    uint64_t generation() const { return frame_.generation(); }

    /// Encodes every recorded operation whose recording is complete, pass by pass as the Core schedule
    /// gives them (`rendering::FrameRecorder::scheduleEncodable`), and stops at the first render task
    /// still open.
    void encode();

    /// Encodes every recorded operation, in recorded order. A render task still open at this point
    /// is a defect (`occasion` says where it was found): it is reported, the recorder is marked
    /// failed, and that task and the ones after it are not encoded. Returns whether every task was
    /// encoded.
    bool encodeAll(const char *occasion);

    /// Whether the recording met an open render task where every task had to be encoded; the
    /// frame is then abandoned (`LayerRenderer::renderFrame`).
    bool failed() const { return frame_.failed(); }

    /// Drops every operation not yet encoded and starts a new generation (a frame's start and end).
    void discard();

    /// Operations recorded and not yet encoded.
    size_t pendingTasks() const { return frame_.pendingOperations(); }

    /// Compares what each operation's encoders touch with what it declared (`TaskAccessAudit`): a
    /// texture read or written without a declaration is counted and reported as misuse. Backends
    /// that track resource state (Vulkan, WebGPU) derive their barriers from the declarations.
    void setAuditsDeclarations(bool audits) { audits_ = audits; }

    uint64_t undeclaredAccessCount() const { return undeclaredAccesses_; }
    /// Blit steps recorded while auditing that name a missing surface or a region outside one
    /// (`rendering::isValidBlitStep`).
    uint64_t invalidBlitStepCount() const { return invalidBlitSteps_; }
    /// Groups ended so far, of each kind, and the filter applications that produced an output.
    uint64_t filterApplicationCount() const { return filterApplications_; }
    uint64_t filterApplicationOutputCount() const { return filterApplicationOutputs_; }
    uint64_t contentRasterizationCount() const { return contentRasterizations_; }
    /// Composite runs and native draws of the audited draw operations, and the draw operations whose
    /// steps did not match their draws.
    uint64_t compositeRunCount() const { return compositeRuns_; }
    uint64_t invalidDrawStepCount() const { return invalidDrawSteps_; }

    /// Operations whose accesses were compared with their declarations.
    uint64_t auditedOperationCount() const { return auditedOperations_; }

    /// Accesses compared with the schedule's transitions, and those no transition of their pass covered
    /// (a read without a transition, a write without a writing one).
    uint64_t auditedAccessCount() const { return auditedAccesses_; }
    uint64_t uncoveredAccessCount() const { return uncoveredAccesses_; }

    /// Ends the frame's schedule once every operation is encoded (`rendering::FrameRecorder::finishSchedule`).
    void finishFrame();

    /// The sizes of the last finished frame's schedule.
    struct ScheduleStatistics {
        size_t passes = 0;
        size_t transitions = 0;
        size_t dependencies = 0;
        size_t resources = 0;
        size_t segments = 0;
        bool presents = false;
    };
    const ScheduleStatistics &lastSchedule() const { return lastSchedule_; }

private:
    void encodePass(const rendering::ScheduledPass &pass);
    void auditDeclarations(const rendering::ScheduledPass &pass, const TaskAccessAudit &audit);
    void auditTransitions(const rendering::ScheduledPass &pass, const TaskAccessAudit &audit);
    void auditDrawSteps(size_t index, const TaskBody &body);

    rendering::FrameRecorder frame_;
    std::vector<TaskBody> bodies_;
    SurfaceTable *surfaces_ = nullptr;
    bool audits_ = false;
    uint64_t undeclaredAccesses_ = 0;
    uint64_t compositeRuns_ = 0;
    uint64_t invalidDrawSteps_ = 0;
    uint64_t invalidBlitSteps_ = 0;
    uint64_t filterApplications_ = 0;
    uint64_t filterApplicationOutputs_ = 0;
    uint64_t contentRasterizations_ = 0;
    uint64_t auditedOperations_ = 0;
    uint64_t auditedAccesses_ = 0;
    uint64_t uncoveredAccesses_ = 0;
    ScheduleStatistics lastSchedule_;
};

/// Directs the passes the factories open on this thread, while the scope is alive, into `recorder`
/// instead of the command buffer. The scope's start and end discard what was not encoded.
class TaskRecordingScope {
public:
    explicit TaskRecordingScope(TaskRecorder *recorder);
    ~TaskRecordingScope();
    TaskRecordingScope(const TaskRecordingScope &) = delete;
    TaskRecordingScope &operator=(const TaskRecordingScope &) = delete;

private:
    TaskRecorder *recorder_;
    TaskRecorder *previous_;
    rendering::FrameRecorder *previousAttribution_;
};

/// The recorder of the innermost scope on this thread, or null.
TaskRecorder *currentTaskRecorder();

/// Suspends the current recorder while external code runs (an external filter's apply, an
/// external content's rendering). On
/// entry every task recorded so far is encoded; while the scope is alive the factories encode
/// immediately, including work a built-in filter does on the external code's behalf; its end
/// resumes recording. The external code therefore sees the command buffer exactly as an
/// immediately encoding renderer leaves it. A render task still open on entry is the defect of
/// `TaskRecorder::encodeAll`, and the frame is abandoned: the renderer ends its passes before it
/// calls external code, as Metal required when each pass was encoded where it was opened.
class TaskRecordingSuspension {
public:
    TaskRecordingSuspension();
    ~TaskRecordingSuspension();
    TaskRecordingSuspension(const TaskRecordingSuspension &) = delete;
    TaskRecordingSuspension &operator=(const TaskRecordingSuspension &) = delete;

private:
    TaskRecorder *recorder_;
};

/// Encodes one Core blit step (`rendering::BlitStep`) into `encoder`.
void encodeBlitStep(id<MTLBlitCommandEncoder> encoder, const rendering::BlitStep &step);

/// Opens the native encoder of a recorded task as it is encoded (`RenderContext.mm`): the
/// attachment access log, tracing and the label apply to it as to an immediately encoded pass.
id<MTLRenderCommandEncoder> openRecordedRenderEncoder(const rendering::FrameOperation &operation, const TaskBody &body);
id<MTLBlitCommandEncoder> openRecordedBlitEncoder(const TaskBody &body);
id<MTLComputeCommandEncoder> openRecordedComputeEncoder(const TaskBody &body);

} // namespace ipr::metal
