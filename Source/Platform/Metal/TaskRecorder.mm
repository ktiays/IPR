//
//  Created by ktiays on 2026/10/4.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/TaskRecorder.h"
#include "Metal/RenderContext.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>
#include <optional>

namespace ipr::metal {

namespace {

thread_local TaskRecorder *currentRecorder = nullptr;

} // namespace

RenderPassTask RenderPassTask::recorded(TaskRecorder *recorder, size_t index, uint64_t generation, TaskPlacement placement) {
    RenderPassTask task;
    task.recorder_ = recorder;
    task.index_ = index;
    task.generation_ = generation;
    task.placement_ = placement;
    return task;
}

RenderPassTask RenderPassTask::immediate(id<MTLRenderCommandEncoder> encoder, TaskPlacement placement) {
    RenderPassTask task;
    task.encoder_ = encoder;
    task.placement_ = placement;
    return task;
}

bool RenderPassTask::isStale() const {
    return recorder_ && !recorder_->frame().isCurrent(index_, generation_);
}

bool RenderPassTask::recorded(const char *use) const {
    if (!recorder_) {
        return false;
    }
    if (isStale()) {
        IPR_ASSERT(!isStale(), "a render task handle of an earlier frame was used");
        IPR_REPORT_ERROR("Renderer", "a render task of an earlier frame was used (", use, "); it is ignored");
        return false;
    }
    return true;
}

void RenderPassTask::draw(RenderTaskDraw draw) const {
    if (encoder_) {
        draw(encoder_, placement_);
        return;
    }
    if (!recorded("draw")) {
        return;
    }
    if (recorder_->operation(index_).ended) {
        IPR_REPORT_ERROR("Renderer", "a draw was added to an ended render task; it is dropped");
        return;
    }
    recorder_->appendNativeDrawStep(index_);
    appendBodyDraw(std::move(draw));
}

void RenderPassTask::appendBodyDraw(RenderTaskDraw draw) const {
    TaskBody &body = recorder_->body(index_);
    if (!body.draw) {
        body.draw = std::move(draw);
    } else {
        body.laterDraws.push_back(std::move(draw));
    }
}

std::vector<rendering::CompositeBatch> &RenderPassTask::compositeBatchStorage() const {
    if (!encoder_ && recorder_ && !isStale()) {
        return recorder_->compositeBatches();
    }
    // An immediate pass encodes its run at once; the storage is emptied after each draw.
    thread_local std::vector<rendering::CompositeBatch> immediateStorage;
    return immediateStorage;
}

void RenderPassTask::drawComposite(rendering::CompositeRun run, const TaskInputs &inputs, RenderTaskDraw draw) const {
    if (encoder_ || !recorder_ || isStale()) {
        // The run's batches went into the immediate storage (`compositeBatchStorage`).
        compositeBatchStorage().clear();
    }
    if (encoder_) {
        draw(encoder_, placement_);
        return;
    }
    if (!recorded("draw")) {
        return;
    }
    if (recorder_->operation(index_).ended) {
        IPR_REPORT_ERROR("Renderer", "a draw was added to an ended render task; it is dropped");
        return;
    }
    for (size_t index = 0; index < inputs.size(); ++index) {
        recorder_->declareRead(index_, inputs[index]);
    }
    recorder_->appendCompositeRun(index_, run);
    appendBodyDraw(std::move(draw));
}

void RenderPassTask::draw(std::initializer_list<id<MTLTexture>> inputs, RenderTaskDraw draw) const {
    if (!encoder_ && recorded("draw")) {
        for (id<MTLTexture> input : inputs) {
            recorder_->declareRead(index_, input);
        }
    }
    this->draw(std::move(draw));
}

void RenderPassTask::drawReading(const id<MTLTexture> __strong *inputs, size_t count, RenderTaskDraw draw) const {
    if (!encoder_ && recorded("draw")) {
        for (size_t index = 0; index < count; ++index) {
            recorder_->declareRead(index_, inputs[index]);
        }
    }
    this->draw(std::move(draw));
}

void RenderPassTask::drawReading(const TaskInputs &inputs, RenderTaskDraw draw) const {
    if (!encoder_ && recorded("draw")) {
        for (size_t index = 0; index < inputs.size(); ++index) {
            recorder_->declareRead(index_, inputs[index]);
        }
    }
    this->draw(std::move(draw));
}

void RenderPassTask::end() const {
    if (encoder_) {
        [encoder_ endEncoding];
        return;
    }
    if (recorded("end")) {
        recorder_->operation(index_).ended = true;
    }
}

size_t TaskRecorder::appendTask(
    rendering::FrameOperationKind kind,
    id<MTLCommandBuffer> commandBuffer,
    RenderPassReason reason,
    uint64_t owner
) {
    const size_t index = frame_.append(kind, (__bridge const void *)commandBuffer, reason, owner);
    bodies_.emplace_back().commandBuffer = commandBuffer;
    return index;
}

size_t TaskRecorder::appendBlit(
    id<MTLCommandBuffer> commandBuffer,
    RenderPassReason reason,
    uint64_t owner,
    std::vector<rendering::BlitStep> steps
) {
    if (audits_) {
        for (const rendering::BlitStep &step : steps) {
            if (!rendering::isValidBlitStep(step)) {
                ++invalidBlitSteps_;
            }
        }
    }
    const size_t index = frame_.appendBlit((__bridge const void *)commandBuffer, reason, owner, std::move(steps));
    bodies_.emplace_back().commandBuffer = commandBuffer;
    return index;
}

void TaskRecorder::endGroup(size_t index) {
    if (index == rendering::FrameRecorder::kNoGroup) {
        return;
    }
    frame_.endGroup(index);
}

void encodeBlitStep(id<MTLBlitCommandEncoder> encoder, const rendering::BlitStep &step) {
    switch (step.kind) {
        case rendering::BlitStepKind::copy:
            [encoder copyFromTexture:texture(step.source)
                         sourceSlice:0
                         sourceLevel:0
                        sourceOrigin:MTLOriginMake(step.sourceX, step.sourceY, 0)
                          sourceSize:MTLSizeMake(step.width, step.height, 1)
                           toTexture:texture(step.destination)
                    destinationSlice:0
                    destinationLevel:0
                   destinationOrigin:MTLOriginMake(step.destinationX, step.destinationY, 0)];
            break;
        case rendering::BlitStepKind::generateMipmaps:
            [encoder generateMipmapsForTexture:texture(step.destination)];
            break;
    }
}

std::pair<size_t, bool> TaskRecorder::startComputeEncoder(
    id<MTLCommandBuffer> commandBuffer, RenderPassReason reason, uint64_t owner
) {
    const auto result = frame_.joinComputeOperation((__bridge const void *)commandBuffer, reason, owner);
    if (result.second) {
        bodies_.emplace_back().commandBuffer = commandBuffer;
    }
    return result;
}

void TaskRecorder::declareRead(size_t index, id<MTLTexture> texture) {
    if (texture) {
        frame_.operation(index).reads.append(surfaceTable().surface(texture));
    }
}

void TaskRecorder::declareWrite(size_t index, id<MTLTexture> texture) {
    if (texture) {
        frame_.operation(index).writes.append(surfaceTable().surface(texture));
    }
}

void TaskRecorder::encode() {
    // Metal opens one encoder per scheduled pass from Core and encodes its operation bodies in order.
    const auto [firstPass, endPass] = frame_.scheduleEncodable();
    for (size_t pass = firstPass; pass < endPass; ++pass) {
        encodePass(frame_.schedule().passes[pass]);
    }
    frame_.markEncoded(frame_.scheduler().scheduledOperations());
}

void TaskRecorder::encodePass(const rendering::ScheduledPass &pass) {
    const bool audits = audits_ && (pass.kind == rendering::FrameOperationKind::draw ||
        pass.kind == rendering::FrameOperationKind::blit || pass.kind == rendering::FrameOperationKind::compute);
    TaskAccessAudit audit;
    std::optional<TaskAccessAuditScope> auditScope;
    if (audits) {
        auditScope.emplace(&audit);
    }
    const size_t first = pass.firstOperation;
    const size_t end = pass.endOperation;
    switch (pass.kind) {
        case rendering::FrameOperationKind::draw: {
            if (audits) {
                for (size_t index = first; index < end; ++index) {
                    auditDrawSteps(index, bodies_[index]);
                }
            }
            const rendering::FrameOperation &operation = frame_.operation(first);
            id<MTLRenderCommandEncoder> encoder = openRecordedRenderEncoder(operation, bodies_[first]);
            if (encoder) {
                id<MTLTexture> output = texture(operation.output);
                const TaskPlacement placement{output, 0, 0, (uint32_t)output.width, (uint32_t)output.height};
                for (size_t index = first; index < end; ++index) {
                    TaskBody &body = bodies_[index];
                    if (body.draw) {
                        body.draw(encoder, placement);
                    }
                    for (const auto &draw : body.laterDraws) {
                        draw(encoder, placement);
                    }
                }
                [encoder endEncoding];
            }
            break;
        }
        case rendering::FrameOperationKind::blit: {
            id<MTLBlitCommandEncoder> encoder = openRecordedBlitEncoder(bodies_[first]);
            if (encoder) {
                for (size_t index = first; index < end; ++index) {
                    for (const rendering::BlitStep &step : frame_.operation(index).blitSteps) {
                        encodeBlitStep(encoder, step);
                    }
                    if (bodies_[index].blitDraw) {
                        bodies_[index].blitDraw(encoder);
                    }
                }
                [encoder endEncoding];
            }
            break;
        }
        case rendering::FrameOperationKind::compute: {
            id<MTLComputeCommandEncoder> encoder = openRecordedComputeEncoder(bodies_[first]);
            if (encoder) {
                for (size_t index = first; index < end; ++index) {
                    for (const auto &draw : bodies_[index].computeDraws) {
                        draw(encoder);
                    }
                }
                [encoder endEncoding];
            }
            break;
        }
        case rendering::FrameOperationKind::accessRecord:
            for (size_t index = first; index < end; ++index) {
                bodies_[index].accessRecord();
            }
            break;
    }
    auditScope.reset();
    if (audits) {
        auditDeclarations(pass, audit);
        auditTransitions(pass, audit);
    }
    for (size_t index = first; index < end; ++index) {
        // The command buffer retains what the encoder used; the body no longer needs to.
        bodies_[index] = TaskBody{};
    }
}

void TaskRecorder::auditTransitions(const rendering::ScheduledPass &pass, const TaskAccessAudit &audit) {
    // Every texture the pass touched has a transition in it, and every texture it wrote one whose
    // usage writes: a backend that turns transitions into barriers covers each access.
    const rendering::FrameSchedule &schedule = frame_.schedule();
    const auto covered = [&](const void *object, bool write) {
        const int64_t resource = frame_.scheduler().resourceIndex(object);
        if (resource < 0) {
            return false;
        }
        for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
            const rendering::ResourceTransition &transition = schedule.transitions[entry];
            if (transition.resource == static_cast<uint32_t>(resource) &&
                (!write || rendering::writesResource(transition.after))) {
                return true;
            }
        }
        return false;
    };
    for (const void *object : audit.reads) {
        ++auditedAccesses_;
        if (!covered(object, false)) {
            ++uncoveredAccesses_;
            IPR_REPORT_MISUSE("Renderer", "pass of operation ", pass.firstOperation, " read a texture without a transition");
        }
    }
    for (const void *object : audit.writes) {
        ++auditedAccesses_;
        if (!covered(object, true)) {
            ++uncoveredAccesses_;
            IPR_REPORT_MISUSE("Renderer", "pass of operation ", pass.firstOperation, " wrote a texture without a writing transition");
        }
    }
}

void TaskRecorder::finishFrame() {
    // The frame's groups, whoever opened them: the backend around a filter's passes, or Core around a blur it
    // builds (`FrameBuilder::renderFilterNodes`).
    for (const rendering::OperationGroup &group : frame_.description().groups) {
        if (group.kind == rendering::OperationGroupKind::filterApplication) {
            ++filterApplications_;
            filterApplicationOutputs_ += group.output ? 1 : 0;
        } else {
            ++contentRasterizations_;
        }
    }
    frame_.finishSchedule();
    const rendering::FrameSchedule &schedule = frame_.schedule();
    lastSchedule_.passes = schedule.passes.size();
    lastSchedule_.transitions = schedule.transitions.size();
    lastSchedule_.dependencies = schedule.dependencies.size();
    lastSchedule_.resources = schedule.resources.size();
    lastSchedule_.segments = schedule.segments.size();
    lastSchedule_.presents = schedule.presents;
}

void TaskRecorder::auditDrawSteps(size_t index, const TaskBody &body) {
    // Every draw of the body has its step, composite steps name the frame's runs in increasing
    // order and native steps count the body's other draws in order.
    const rendering::FrameOperation &operation = frame_.operation(index);
    const size_t draws = (body.draw ? 1 : 0) + body.laterDraws.size();
    const rendering::FrameDescription &description = frame_.description();
    uint32_t composite = 0;
    uint32_t native = 0;
    size_t steps = 0;
    size_t lastRun = 0;
    bool valid = true;
    for (const rendering::DrawStep &step : description.drawSteps) {
        if (step.operation != index) {
            continue;
        }
        ++steps;
        if (step.kind == rendering::DrawStepKind::composite) {
            valid = valid && step.index < description.compositeRuns.size() && (composite == 0 || step.index > lastRun);
            lastRun = step.index;
            ++composite;
        } else {
            valid = valid && step.index == native;
            ++native;
        }
    }
    valid = valid && steps == draws && steps == operation.drawStepCount && composite == operation.compositeRunCount;
    compositeRuns_ += composite;
    if (!valid) {
        ++invalidDrawSteps_;
        IPR_REPORT_MISUSE("Renderer", "a draw operation's steps do not match its draws");
    }
}

void TaskRecorder::auditDeclarations(const rendering::ScheduledPass &pass, const TaskAccessAudit &audit) {
    const size_t index = pass.firstOperation;
    const rendering::FrameOperation &operation = frame_.operation(index);
    auditedOperations_ += pass.endOperation - pass.firstOperation;
    // Declarations and accesses compare by root texture: a view stands for the texture it views.
    const auto root = [](const void *object) -> const void * {
        id<MTLTexture> texture = (__bridge id<MTLTexture>)object;
        while (texture.parentTexture) {
            texture = texture.parentTexture;
        }
        return (__bridge const void *)texture;
    };
    // A pass that holds several operations declares what any of them declares.
    const auto declaresIn = [&](const rendering::SurfaceList &list, const void *object) {
        for (size_t entry = 0; entry < list.size(); ++entry) {
            if (root(list[entry]->backendObject()) == object) {
                return true;
            }
        }
        return false;
    };
    const auto declares = [&](bool reads, const void *object) {
        for (size_t member = pass.firstOperation; member < pass.endOperation; ++member) {
            const rendering::FrameOperation &declared = frame_.operation(member);
            if ((reads && declaresIn(declared.reads, object)) || declaresIn(declared.writes, object)) {
                return true;
            }
        }
        return false;
    };
    const void *output = operation.output ? root(operation.output->backendObject()) : nullptr;
    const auto report = [&](const void *object, const char *access) {
        ++undeclaredAccesses_;
        id<MTLTexture> texture = (__bridge id<MTLTexture>)object;
        IPR_REPORT_MISUSE("Renderer", "task ", index, " (", description(operation.reason), ", layer ", operation.owner, ") ",
            access, " a texture it did not declare: ", texture.width, " x ", texture.height,
            texture.label ? " " : "", texture.label ? texture.label.UTF8String : "");
    };
    std::vector<const void *> reported;
    for (const void *object : audit.reads) {
        if (object == output || declares(true, object)) {
            continue;
        }
        if (std::find(reported.begin(), reported.end(), object) == reported.end()) {
            reported.push_back(object);
            report(object, "reads");
        }
    }
    for (const void *object : audit.writes) {
        if (object == output || declares(false, object)) {
            continue;
        }
        if (std::find(reported.begin(), reported.end(), object) == reported.end()) {
            reported.push_back(object);
            report(object, "writes");
        }
    }
}

bool TaskRecorder::encodeAll(const char *occasion) {
    encode();
    return frame_.requireAllEncoded(occasion);
}

void TaskRecorder::discard() {
    frame_.discard();
    // `clear` keeps the storage's capacity, so the next frame records without growing it.
    bodies_.clear();
}

TaskRecordingScope::TaskRecordingScope(TaskRecorder *recorder)
    : recorder_(recorder), previous_(currentRecorder), previousAttribution_(attributionRecorder()) {
    if (recorder_) {
        recorder_->discard();
        // The attribution in force when recording starts stays the base of the frame's own.
        recorder_->frameRecorder().setAttributionBase(currentAttribution());
        setAttributionRecorder(&recorder_->frameRecorder());
    }
    currentRecorder = recorder;
}

TaskRecordingScope::~TaskRecordingScope() {
    if (recorder_) {
        recorder_->discard();
        recorder_->frameRecorder().setAttributionBase({});
        setAttributionRecorder(previousAttribution_);
    }
    currentRecorder = previous_;
}

TaskRecorder *currentTaskRecorder() {
    return currentRecorder;
}

TaskRecordingSuspension::TaskRecordingSuspension() : recorder_(currentRecorder) {
    if (!recorder_) {
        return;
    }
    recorder_->encodeAll("before external code");
    currentRecorder = nullptr;
}

TaskRecordingSuspension::~TaskRecordingSuspension() {
    if (recorder_) {
        currentRecorder = recorder_;
    }
}

} // namespace ipr::metal
