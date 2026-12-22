//
//  Created by ktiays on 2026/11/23.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGL/FrameEncoder.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>

namespace ipr::webgl {

using rendering::FrameOperation;
using rendering::FrameOperationKind;
using rendering::ResourceUsage;
using rendering::ScheduledPass;

namespace {

constexpr const char *kCategory = "WebGL";

struct TransitionExpectation {
    const void *identity = nullptr;
    bool writes = false;
};

struct PassAuditExpectation {
    size_t firstOperation = 0;
    RenderPassReason reason = RenderPassReason::unattributed;
    uint64_t owner = 0;
    const void *output = nullptr;
    std::vector<const void *> declaredReads;
    std::vector<const void *> declaredWrites;
    std::vector<TransitionExpectation> transitions;

    static std::shared_ptr<const PassAuditExpectation> build(
        const rendering::FrameRecorder &frame,
        const ScheduledPass &pass
    ) {
        auto expectation = std::make_shared<PassAuditExpectation>();
        expectation->firstOperation = pass.firstOperation;
        const FrameOperation &first = frame.description().operations[pass.firstOperation];
        expectation->reason = first.reason;
        expectation->owner = first.owner;
        expectation->output = first.output ? first.output->resourceIdentity() : nullptr;

        for (size_t member = pass.firstOperation; member < pass.endOperation; ++member) {
            const FrameOperation &declared = frame.description().operations[member];
            for (size_t entry = 0; entry < declared.reads.size(); ++entry) {
                if (declared.reads[entry]) {
                    expectation->declaredReads.push_back(declared.reads[entry]->resourceIdentity());
                }
            }
            for (size_t entry = 0; entry < declared.writes.size(); ++entry) {
                if (declared.writes[entry]) {
                    const void *identity = declared.writes[entry]->resourceIdentity();
                    expectation->declaredWrites.push_back(identity);
                    expectation->declaredReads.push_back(identity);
                }
            }
        }

        const rendering::FrameSchedule &schedule = frame.schedule();
        expectation->transitions.reserve(pass.endTransition - pass.firstTransition);
        for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
            const rendering::ResourceTransition &transition = schedule.transitions[entry];
            if (transition.resource < schedule.resources.size()) {
                expectation->transitions.push_back({
                    schedule.resources[transition.resource].identity,
                    rendering::writesResource(transition.after),
                });
            }
        }
        return expectation;
    }

    bool declares(const std::vector<const void *> &list, const void *object) const {
        return std::find(list.begin(), list.end(), object) != list.end();
    }

    bool covered(const void *object, bool write) const {
        for (const TransitionExpectation &transition : transitions) {
            if (transition.identity == object && (!write || transition.writes)) {
                return true;
            }
        }
        return false;
    }

    void verify(
        const AuditRecord &audit,
        uint64_t &undeclaredAccesses,
        uint64_t &auditedAccesses,
        uint64_t &uncoveredAccesses
    ) const {
        const auto report = [&](const void *object, const char *access) {
            ++undeclaredAccesses;
            const auto *tex = static_cast<const Texture *>(object);
            IPR_REPORT_MISUSE(
                kCategory,
                "operation ",
                firstOperation,
                " (",
                description(reason),
                ", layer ",
                owner,
                ") ",
                access,
                " a texture it did not declare: ",
                tex ? tex->width() : 0,
                " x ",
                tex ? tex->height() : 0
            );
        };

        std::vector<const void *> reported;
        for (const void *object : audit.reads) {
            if (object == output || declares(declaredReads, object)) {
                continue;
            }
            if (std::find(reported.begin(), reported.end(), object) == reported.end()) {
                reported.push_back(object);
                report(object, "reads");
            }
        }
        for (const void *object : audit.writes) {
            if (object == output || declares(declaredWrites, object)) {
                continue;
            }
            if (std::find(reported.begin(), reported.end(), object) == reported.end()) {
                reported.push_back(object);
                report(object, "writes");
            }
        }

        for (const void *object : audit.reads) {
            ++auditedAccesses;
            if (!covered(object, false)) {
                ++uncoveredAccesses;
                IPR_REPORT_MISUSE(kCategory, "pass of operation ", firstOperation, " read a texture without a transition");
            }
        }
        for (const void *object : audit.writes) {
            ++auditedAccesses;
            if (!covered(object, true)) {
                ++uncoveredAccesses;
                IPR_REPORT_MISUSE(kCategory, "pass of operation ", firstOperation, " wrote a texture without a writing transition");
            }
        }
    }
};

} // namespace

void CommandList::execute() {
    for (const auto &command : commands_) {
        command();
    }
    commands_.clear();
}

uint8_t requiredTextureUsage(ResourceUsage usage) {
    uint8_t result = kTextureUsageNone;
    if (rendering::hasUsage(usage, ResourceUsage::sampled)) {
        result |= kTextureUsageSampled;
    }
    if (rendering::hasUsage(usage, ResourceUsage::colorAttachment)) {
        result |= kTextureUsageRenderAttachment;
    }
    if (rendering::hasUsage(usage, ResourceUsage::transferSource)) {
        result |= kTextureUsageCopySource;
    }
    if (rendering::hasUsage(usage, ResourceUsage::transferDestination)) {
        result |= kTextureUsageCopyDestination;
    }
    if (rendering::hasUsage(usage, ResourceUsage::mipmapGeneration)) {
        // Each level is a pass sampling the level above (`MipmapGenerator`).
        result |= kTextureUsageSampled | kTextureUsageRenderAttachment;
    }
    return result;
}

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
) {
    source.recordRead();
    destination.recordWrite();
    state.setScissorTest(false);
    state.bindReadFramebuffer(source.framebuffer(0));
    state.bindDrawFramebuffer(destination.framebuffer(0));
    const GLint x0 = static_cast<GLint>(sourceX);
    const GLint y0 = static_cast<GLint>(sourceY);
    const GLint x1 = static_cast<GLint>(sourceX + width);
    const GLint y1 = static_cast<GLint>(sourceY + height);
    const GLint dx0 = static_cast<GLint>(destinationX);
    const GLint dx1 = static_cast<GLint>(destinationX + width);
    if (destination.isDefaultFramebuffer()) {
        // The drawing buffer is bottom-up: IPR's row y is its row height − 1 − y.
        const GLint top = static_cast<GLint>(destination.height()) - static_cast<GLint>(destinationY);
        glBlitFramebuffer(x0, y0, x1, y1, dx0, top, dx1, top - static_cast<GLint>(height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    } else {
        const GLint dy0 = static_cast<GLint>(destinationY);
        glBlitFramebuffer(x0, y0, x1, y1, dx0, dy0, dx1, dy0 + static_cast<GLint>(height), GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
}

FrameEncoder::FrameEncoder(Device &device, SurfaceTable &surfaces) : device_(device), surfaces_(surfaces), mipmaps_(device) {}

size_t FrameEncoder::append(FrameOperationKind kind) {
    const rendering::Attribution &attribution = frame_.attribution();
    const size_t index = frame_.append(kind, commandStream(), attribution.reason, attribution.owner());
    bodies_.emplace_back();
    return index;
}

size_t FrameEncoder::beginDraw(const DrawPassDescriptor &descriptor) {
    const size_t index = append(FrameOperationKind::draw);
    FrameOperation &operation = frame_.operation(index);
    const Texture *output = texture(descriptor.output);
    operation.output = descriptor.output;
    operation.load = descriptor.load;
    operation.store = descriptor.store;
    operation.clearColor = descriptor.clearColor;
    operation.clears = descriptor.load == rendering::LoadAction::clear;
    operation.outputWidth = descriptor.width ? descriptor.width : (output ? output->width() : 0);
    operation.outputHeight = descriptor.height ? descriptor.height : (output ? output->height() : 0);
    operation.mipmapped = output && output->mipLevelCount() > 1;
    return index;
}

void FrameEncoder::addDraw(size_t operation, std::initializer_list<rendering::SurfaceRef> reads, RenderDraw draw) {
    FrameOperation &recorded = frame_.operation(operation);
    if (recorded.kind != FrameOperationKind::draw || recorded.ended) {
        IPR_REPORT_MISUSE(kCategory, "a draw was added to operation ", operation, ", which is not an open draw operation");
        return;
    }
    for (const rendering::SurfaceRef &surface : reads) {
        if (surface) {
            recorded.reads.append(surface);
        }
    }
    bodies_[operation].draws.push_back(std::move(draw));
    frame_.appendNativeDrawStep(operation);
}

void FrameEncoder::addDraw(size_t operation, const std::vector<rendering::SurfaceRef> &reads, RenderDraw draw) {
    FrameOperation &recorded = frame_.operation(operation);
    if (recorded.kind != FrameOperationKind::draw || recorded.ended) {
        IPR_REPORT_MISUSE(kCategory, "a draw was added to operation ", operation, ", which is not an open draw operation");
        return;
    }
    for (const rendering::SurfaceRef &surface : reads) {
        if (surface) {
            recorded.reads.append(surface);
        }
    }
    bodies_[operation].draws.push_back(std::move(draw));
    frame_.appendNativeDrawStep(operation);
}

void FrameEncoder::addCompositeRun(
    size_t operation,
    const rendering::CompositeRun &run,
    const std::vector<rendering::SurfaceRef> &reads,
    RenderDraw draw
) {
    FrameOperation &recorded = frame_.operation(operation);
    if (recorded.kind != FrameOperationKind::draw || recorded.ended) {
        IPR_REPORT_MISUSE(kCategory, "a composite run was added to operation ", operation, ", which is not an open draw operation");
        return;
    }
    for (const rendering::SurfaceRef &surface : reads) {
        if (surface) {
            recorded.reads.append(surface);
        }
    }
    bodies_[operation].draws.push_back(std::move(draw));
    frame_.appendCompositeRun(operation, run);
}

void FrameEncoder::endDraw(size_t operation) {
    frame_.operation(operation).ended = true;
}

size_t FrameEncoder::appendDraw(const DrawPassDescriptor &descriptor, std::initializer_list<rendering::SurfaceRef> reads, RenderDraw draw) {
    const size_t operation = beginDraw(descriptor);
    addDraw(operation, reads, std::move(draw));
    endDraw(operation);
    return operation;
}

size_t FrameEncoder::appendBlit(std::vector<rendering::BlitStep> steps) {
    if (auditsDeclarations_) {
        for (const rendering::BlitStep &step : steps) {
            if (!rendering::isValidBlitStep(step)) {
                ++invalidBlitSteps_;
            }
        }
    }
    const rendering::Attribution &attribution = frame_.attribution();
    const size_t index = frame_.appendBlit(commandStream(), attribution.reason, attribution.owner(), std::move(steps));
    bodies_.emplace_back();
    return index;
}

size_t FrameEncoder::appendNativeBlit(
    std::span<const rendering::SurfaceRef> reads,
    std::span<const rendering::SurfaceRef> writes,
    NativeBlit blit
) {
    const size_t index = appendBlit({});
    FrameOperation &operation = frame_.operation(index);
    for (const rendering::SurfaceRef &surface : reads) {
        if (surface) {
            operation.reads.append(surface);
        }
    }
    for (const rendering::SurfaceRef &surface : writes) {
        if (surface) {
            operation.writes.append(surface);
        }
    }
    bodies_[index].blit = std::move(blit);
    return index;
}

size_t FrameEncoder::appendAccessRecord(std::function<void()> callback) {
    const size_t index = append(FrameOperationKind::accessRecord);
    bodies_[index].accessRecord = std::move(callback);
    return index;
}

void FrameEncoder::encode() {
    const auto [firstPass, endPass] = frame_.scheduleEncodable();
    for (size_t pass = firstPass; pass < endPass; ++pass) {
        encodePass(frame_.schedule().passes[pass]);
    }
    frame_.markEncoded(frame_.scheduler().scheduledOperations());
}

bool FrameEncoder::encodeAll(const char *occasion) {
    encode();
    return frame_.requireAllEncoded(occasion);
}

void FrameEncoder::finishFrame() {
    for (const rendering::OperationGroup &group : frame_.description().groups) {
        if (group.kind == rendering::OperationGroupKind::filterApplication) {
            ++filterApplications_;
            filterApplicationOutputs_ += group.output ? 1 : 0;
        } else {
            contentRasterizations_ += group.rasterizations.empty() ? 1 : group.rasterizations.size();
        }
    }
    // Presentation needs no transition on WebGL: the browser presents the drawing buffer when the task that
    // drew it returns.
    frame_.finishSchedule();
    const rendering::FrameSchedule &schedule = frame_.schedule();
    lastSchedule_.passes = schedule.passes.size();
    lastSchedule_.transitions = schedule.transitions.size();
    lastSchedule_.dependencies = schedule.dependencies.size();
    lastSchedule_.resources = schedule.resources.size();
    lastSchedule_.segments = schedule.segments.size();
    lastSchedule_.presents = schedule.presents;
}

CommandList FrameEncoder::finishCommands() {
    CommandList result = std::move(commands_);
    commands_ = CommandList();
    return result;
}

void FrameEncoder::discard() {
    frame_.discard();
    bodies_.clear();
    commands_ = CommandList();
}

void FrameEncoder::validateTransitions(const ScheduledPass &pass) {
    const rendering::FrameSchedule &schedule = frame_.schedule();
    for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
        const rendering::ResourceTransition &transition = schedule.transitions[entry];
        const Texture *resource = texture(schedule.resources[transition.resource].surface);
        if (!resource) {
            continue;
        }
        const uint8_t required = requiredTextureUsage(transition.after);
        if ((resource->usage() & required) != required) {
            ++usageDefects_;
            IPR_REPORT_MISUSE(
                kCategory,
                "operation ",
                transition.operation,
                " uses a ",
                resource->width(),
                " x ",
                resource->height(),
                " texture as usage ",
                static_cast<unsigned>(transition.after),
                ", which it was not created with"
            );
        }
        const bool attachedAndSampled = pass.kind == FrameOperationKind::draw &&
            rendering::hasUsage(transition.after, ResourceUsage::colorAttachment) &&
            rendering::hasUsage(transition.after, ResourceUsage::sampled);
        if (attachedAndSampled) {
            ++usageConflicts_;
            IPR_REPORT_MISUSE(kCategory, "operation ", transition.operation, " samples its own render attachment; GL leaves the feedback loop undefined");
        }
    }
}

bool FrameEncoder::outputPreservesContents(const ScheduledPass &pass, const rendering::SurfaceRef &output) const {
    const rendering::FrameSchedule &schedule = frame_.schedule();
    const int64_t resource = frame_.scheduler().resourceIndex(output->resourceIdentity());
    for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
        const rendering::ResourceTransition &transition = schedule.transitions[entry];
        if (static_cast<int64_t>(transition.resource) == resource) {
            return transition.preservesContents;
        }
    }
    return true;
}

void FrameEncoder::auditDrawSteps(size_t index, const OperationBody &body) {
    const FrameOperation &operation = frame_.operation(index);
    const size_t draws = body.draws.size();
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
        IPR_REPORT_MISUSE(kCategory, "a draw operation's steps do not match its draws");
    }
}

void FrameEncoder::encodePass(const ScheduledPass &pass) {
    if (pass.kind == FrameOperationKind::accessRecord) {
        for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
            if (bodies_[index].accessRecord) {
                bodies_[index].accessRecord();
            }
            bodies_[index] = OperationBody{};
        }
        return;
    }

    if (validatesUsages_) {
        validateTransitions(pass);
    }

    if (auditsDeclarations_) {
        auditedOperations_ += pass.endOperation - pass.firstOperation;
    }

    switch (pass.kind) {
        case FrameOperationKind::draw:
            if (auditsDeclarations_) {
                for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                    auditDrawSteps(index, bodies_[index]);
                }
            }
            encodeDraw(pass);
            break;
        case FrameOperationKind::blit:
            encodeBlit(pass);
            break;
        case FrameOperationKind::compute:
            ++counters_->failedOperations;
            IPR_REPORT_ERROR(kCategory, "compute operation ", pass.firstOperation, " was recorded; WebGL 2 has no compute passes");
            break;
        case FrameOperationKind::accessRecord:
            break;
    }
    ++encodedPasses_;
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        // The command list owns what the pass uses; the body no longer needs to.
        bodies_[index] = OperationBody{};
    }
}

void FrameEncoder::encodeDraw(const ScheduledPass &pass) {
    // One pass per scheduled pass, its operations' bodies in order inside it. The pass's output, load and store
    // actions are its first operation's.
    const FrameOperation &operation = frame_.operation(pass.firstOperation);
    Texture *output = texture(operation.output);
    if (!output) {
        ++counters_->failedOperations;
        IPR_REPORT_ERROR(kCategory, "draw operation ", pass.firstOperation, " has no output to render into; its draws were not encoded");
        return;
    }
    if (output->isDefaultFramebuffer()) {
        // The drawing buffer is bottom-up; IPR draws frames into its frame target and copies them there.
        IPR_REPORT_MISUSE(kCategory, "draw operation ", pass.firstOperation, " renders into the drawing buffer directly; it is drawn upside down");
    }
    // WebGPU has no "don't care" load: a pass that does not need the old contents clears, here too.
    const bool loads = operation.load == rendering::LoadAction::load && outputPreservesContents(pass, operation.output);
    const rendering::ClearColor clear = operation.clearColor;
    const bool discards = operation.store == rendering::StoreAction::dontCare && !output->isDefaultFramebuffer();
    const rendering::SurfaceRef outputSurface = operation.output;
    const uint32_t width = operation.outputWidth ? operation.outputWidth : output->width();
    const uint32_t height = operation.outputHeight ? operation.outputHeight : output->height();
    std::vector<RenderDraw> draws;
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        for (RenderDraw &draw : bodies_[index].draws) {
            draws.push_back(std::move(draw));
        }
    }
    const std::shared_ptr<const PassAuditExpectation> expectation =
        auditsDeclarations_ ? PassAuditExpectation::build(frame_, pass) : nullptr;
    const std::shared_ptr<AuditCounters> counters = counters_;
    Device *device = &device_;
    const size_t first = pass.firstOperation;
    commands_.append([device, outputSurface, loads, clear, discards, width, height, draws = std::move(draws), first, expectation, counters]() {
        StateCache &state = device->state();
        AuditRecord audit;
        if (expectation) {
            state.setAudit(&audit);
        }
        Texture *target = texture(outputSurface);
        target->recordWrite();
        const GLsizei attachmentWidth = static_cast<GLsizei>(target->width());
        const GLsizei attachmentHeight = static_cast<GLsizei>(target->height());
        state.bindDrawFramebuffer(target->framebuffer(0));
        // A pass starts as WebGPU's does: the viewport and scissor cover the attachment.
        state.setViewport(0, 0, attachmentWidth, attachmentHeight);
        state.setScissorTest(true);
        state.setScissor(0, 0, attachmentWidth, attachmentHeight);
        state.setColorMask(true, true, true, true);
        if (!loads) {
            glClearColor(static_cast<GLfloat>(clear.red), static_cast<GLfloat>(clear.green), static_cast<GLfloat>(clear.blue),
                static_cast<GLfloat>(clear.alpha));
            glClear(GL_COLOR_BUFFER_BIT);
        }
        const DrawTarget drawTarget{target, width, height};
        for (const RenderDraw &draw : draws) {
            draw(state, drawTarget);
        }
        if (discards) {
            const GLenum attachment = GL_COLOR_ATTACHMENT0;
            glInvalidateFramebuffer(GL_DRAW_FRAMEBUFFER, 1, &attachment);
        }
        if (expectation) {
            state.setAudit(nullptr);
            expectation->verify(audit, counters->undeclaredAccesses, counters->auditedAccesses, counters->uncoveredAccesses);
        }
        #if defined(IPR_DEBUG)
        if (!device->checkErrors("in a draw pass")) {
            IPR_REPORT_ERROR(kCategory, "draw operation ", first, " raised a GL error");
        }
        #else
        (void)first;
        #endif
    });
}

void FrameEncoder::encodeBlit(const ScheduledPass &pass) {
    std::vector<rendering::BlitStep> steps;
    std::vector<NativeBlit> nativeBlits;
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        for (const rendering::BlitStep &step : frame_.operation(index).blitSteps) {
            if (!rendering::isValidBlitStep(step)) {
                if (!auditsDeclarations_) {
                    ++invalidBlitSteps_;
                }
                IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " has an invalid step; it was not encoded");
                continue;
            }
            Texture *destination = texture(step.destination);
            if (step.kind == rendering::BlitStepKind::copy) {
                Texture *source = texture(step.source);
                // Core copies within one format class, as WebGPU's `copyTextureToTexture` requires.
                if (source->format() != destination->format()) {
                    ++invalidBlitSteps_;
                    IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " copies between formats ", static_cast<int>(source->format()), " and ",
                        static_cast<int>(destination->format()));
                    continue;
                }
                if (source->texture() == destination->texture() && !source->isDefaultFramebuffer()) {
                    // GL forbids a blit within one image; Core moves pixels within a texture through a copy.
                    ++invalidBlitSteps_;
                    IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " copies within one texture");
                    continue;
                }
                if ((source->usage() & kTextureUsageCopySource) == 0) {
                    ++invalidBlitSteps_;
                    IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " copies from a texture that cannot be read");
                    continue;
                }
            }
            steps.push_back(step);
        }
        if (bodies_[index].blit) {
            nativeBlits.push_back(std::move(bodies_[index].blit));
        }
    }
    if (steps.empty() && nativeBlits.empty()) {
        return;
    }
    const std::shared_ptr<const PassAuditExpectation> expectation =
        auditsDeclarations_ ? PassAuditExpectation::build(frame_, pass) : nullptr;
    const std::shared_ptr<AuditCounters> counters = counters_;
    Device *device = &device_;
    MipmapGenerator *mipmaps = &mipmaps_;
    commands_.append([device, mipmaps, counters, expectation, steps = std::move(steps), nativeBlits = std::move(nativeBlits)]() {
        StateCache &state = device->state();
        AuditRecord audit;
        if (expectation) {
            state.setAudit(&audit);
        }
        for (const rendering::BlitStep &step : steps) {
            Texture *destination = texture(step.destination);
            switch (step.kind) {
                case rendering::BlitStepKind::copy:
                    blitRegion(state, *texture(step.source), step.sourceX, step.sourceY, step.width, step.height, *destination,
                        step.destinationX, step.destinationY);
                    break;
                case rendering::BlitStepKind::generateMipmaps:
                    if (!mipmaps->encode(state, *destination)) {
                        ++counters->failedOperations;
                        IPR_REPORT_ERROR(kCategory, "could not generate the mipmaps of a ", destination->width(), " x ", destination->height(),
                            " texture of format ", static_cast<int>(destination->format()));
                    }
                    break;
            }
        }
        if (!steps.empty()) {
            state.setScissorTest(true);
        }
        for (const NativeBlit &blit : nativeBlits) {
            blit(state);
        }
        if (expectation) {
            state.setAudit(nullptr);
            expectation->verify(audit, counters->undeclaredAccesses, counters->auditedAccesses, counters->uncoveredAccesses);
        }
        #if defined(IPR_DEBUG)
        device->checkErrors("in a blit");
        #endif
    });
}

} // namespace ipr::webgl
