//
//  Created by ktiays on 2026/11/9.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "WebGPU/FrameEncoder.h"
#include "Diagnostics/Diagnostics.h"

namespace ipr::webgpu {

using rendering::FrameOperation;
using rendering::FrameOperationKind;
using rendering::ResourceUsage;
using rendering::ScheduledPass;

namespace {

constexpr const char *kCategory = "WebGPU";

WGPUColor color(const rendering::ClearColor &clear) {
    return {clear.red, clear.green, clear.blue, clear.alpha};
}

} // namespace

WGPUTextureUsage requiredTextureUsage(ResourceUsage usage) {
    WGPUTextureUsage result = WGPUTextureUsage_None;
    if (rendering::hasUsage(usage, ResourceUsage::sampled)) {
        result |= WGPUTextureUsage_TextureBinding;
    }
    if (rendering::hasUsage(usage, ResourceUsage::colorAttachment)) {
        result |= WGPUTextureUsage_RenderAttachment;
    }
    if (rendering::hasUsage(usage, ResourceUsage::storageWrite)) {
        result |= WGPUTextureUsage_StorageBinding;
    }
    if (rendering::hasUsage(usage, ResourceUsage::transferSource)) {
        result |= WGPUTextureUsage_CopySrc;
    }
    if (rendering::hasUsage(usage, ResourceUsage::transferDestination)) {
        result |= WGPUTextureUsage_CopyDst;
    }
    if (rendering::hasUsage(usage, ResourceUsage::mipmapGeneration)) {
        // Each level is a render pass sampling the level above (`MipmapGenerator`).
        result |= WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
    }
    return result;
}

FrameEncoder::FrameEncoder(Device &device, SurfaceTable &surfaces)
    : device_(device), surfaces_(surfaces), mipmaps_(device.device()) {}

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

size_t FrameEncoder::appendBlit(std::vector<rendering::BlitStep> steps) {
    const rendering::Attribution &attribution = frame_.attribution();
    const size_t index = frame_.appendBlit(commandStream(), attribution.reason, attribution.owner(), std::move(steps));
    bodies_.emplace_back();
    return index;
}

size_t FrameEncoder::appendNativeBlit(
    std::initializer_list<rendering::SurfaceRef> reads,
    std::initializer_list<rendering::SurfaceRef> writes,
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

size_t FrameEncoder::addComputeDispatch(
    std::initializer_list<rendering::SurfaceRef> reads,
    std::initializer_list<rendering::SurfaceRef> writes,
    ComputeDispatch dispatch
) {
    const rendering::Attribution &attribution = frame_.attribution();
    const auto [index, opened] = frame_.joinComputeOperation(commandStream(), attribution.reason, attribution.owner());
    if (opened) {
        bodies_.emplace_back();
    }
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
    bodies_[index].dispatches.push_back(std::move(dispatch));
    return index;
}

WGPUCommandEncoder FrameEncoder::commandEncoder() {
    if (!commandEncoder_) {
        WGPUCommandEncoderDescriptor descriptor = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
        descriptor.label = stringView("IPR frame");
        commandEncoder_ = CommandEncoderHandle(wgpuDeviceCreateCommandEncoder(device_.device(), &descriptor));
    }
    return commandEncoder_.get();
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
    // Presentation needs no transition on WebGPU: the surface presents its current texture after the
    // frame's commands are submitted.
    frame_.finishSchedule();
}

CommandBufferHandle FrameEncoder::finishCommands() {
    if (!commandEncoder_) {
        return {};
    }
    WGPUCommandBufferDescriptor descriptor = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
    descriptor.label = stringView("IPR frame");
    CommandBufferHandle result(wgpuCommandEncoderFinish(commandEncoder_.get(), &descriptor));
    commandEncoder_.reset();
    return result;
}

void FrameEncoder::discard() {
    frame_.discard();
    // `clear` keeps the storage's capacity, so the next frame records without growing it.
    bodies_.clear();
    commandEncoder_.reset();
}

void FrameEncoder::validateTransitions(const ScheduledPass &pass) {
    const rendering::FrameSchedule &schedule = frame_.schedule();
    for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
        const rendering::ResourceTransition &transition = schedule.transitions[entry];
        const Texture *resource = texture(schedule.resources[transition.resource].surface);
        if (!resource) {
            continue;
        }
        const WGPUTextureUsage required = requiredTextureUsage(transition.after);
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
        const bool storageAndRead = pass.kind == FrameOperationKind::compute &&
            rendering::hasUsage(transition.after, ResourceUsage::storageWrite) &&
            rendering::hasUsage(transition.after, ResourceUsage::sampled);
        if (attachedAndSampled || storageAndRead) {
            ++usageConflicts_;
            IPR_REPORT_MISUSE(
                kCategory,
                "operation ",
                transition.operation,
                attachedAndSampled ? " samples its own render attachment" : " reads a texture it writes as storage",
                "; WebGPU's usage scopes forbid it"
            );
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

void FrameEncoder::encodePass(const ScheduledPass &pass) {
    if (validatesUsages_) {
        validateTransitions(pass);
    }
    switch (pass.kind) {
        case FrameOperationKind::draw:
            encodeDraw(pass);
            break;
        case FrameOperationKind::blit:
            for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                encodeBlit(index);
                if (bodies_[index].blit) {
                    bodies_[index].blit(commandEncoder());
                }
            }
            break;
        case FrameOperationKind::compute: {
            WGPUComputePassDescriptor descriptor = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
            WGPUComputePassEncoder encoder = wgpuCommandEncoderBeginComputePass(commandEncoder(), &descriptor);
            for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                for (const ComputeDispatch &dispatch : bodies_[index].dispatches) {
                    dispatch(encoder);
                }
            }
            wgpuComputePassEncoderEnd(encoder);
            wgpuComputePassEncoderRelease(encoder);
            break;
        }
        case FrameOperationKind::accessRecord:
            for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                if (bodies_[index].accessRecord) {
                    bodies_[index].accessRecord();
                }
            }
            break;
    }
    ++encodedPasses_;
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        // The command encoder references what the pass used; the body no longer needs to.
        bodies_[index] = OperationBody{};
    }
}

void FrameEncoder::encodeDraw(const ScheduledPass &pass) {
    // One render pass per scheduled pass, its operations' bodies in order inside it. The pass's
    // output, load and store actions are its first operation's (passes hold one operation today).
    const FrameOperation &operation = frame_.operation(pass.firstOperation);
    Texture *output = texture(operation.output);
    WGPUTextureView view = output ? output->levelView(0) : nullptr;
    if (!view) {
        ++failedOperations_;
        IPR_REPORT_ERROR(kCategory, "draw operation ", pass.firstOperation, " has no output to render into; its draws were not encoded");
        return;
    }
    WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.view = view;
    // WebGPU has no "don't care" load: a pass that does not need the old contents clears.
    const bool loads = operation.load == rendering::LoadAction::load && outputPreservesContents(pass, operation.output);
    attachment.loadOp = loads ? WGPULoadOp_Load : WGPULoadOp_Clear;
    attachment.clearValue = color(operation.clearColor);
    attachment.storeOp = operation.store == rendering::StoreAction::store ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
    WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    descriptor.colorAttachmentCount = 1;
    descriptor.colorAttachments = &attachment;
    WGPURenderPassEncoder encoder = wgpuCommandEncoderBeginRenderPass(commandEncoder(), &descriptor);
    const DrawTarget target{
        output,
        operation.outputWidth ? operation.outputWidth : output->width(),
        operation.outputHeight ? operation.outputHeight : output->height()
    };
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        for (const RenderDraw &draw : bodies_[index].draws) {
            draw(encoder, target);
        }
    }
    wgpuRenderPassEncoderEnd(encoder);
    wgpuRenderPassEncoderRelease(encoder);
}

void FrameEncoder::encodeBlit(size_t index) {
    for (const rendering::BlitStep &step : frame_.operation(index).blitSteps) {
        if (!rendering::isValidBlitStep(step)) {
            ++invalidBlitSteps_;
            IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " has an invalid step; it was not encoded");
            continue;
        }
        Texture *destination = texture(step.destination);
        switch (step.kind) {
            case rendering::BlitStepKind::copy: {
                Texture *source = texture(step.source);
                // `copyTextureToTexture` needs matching formats; Core copies within one format class.
                if (source->format() != destination->format()) {
                    ++invalidBlitSteps_;
                    IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " copies between formats ", static_cast<int>(source->format()),
                        " and ", static_cast<int>(destination->format()));
                    continue;
                }
                WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                from.texture = source->texture();
                from.origin = {step.sourceX, step.sourceY, 0};
                WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
                to.texture = destination->texture();
                to.origin = {step.destinationX, step.destinationY, 0};
                const WGPUExtent3D size = {step.width, step.height, 1};
                wgpuCommandEncoderCopyTextureToTexture(commandEncoder(), &from, &to, &size);
                break;
            }
            case rendering::BlitStepKind::generateMipmaps:
                if (!mipmaps_.encode(commandEncoder(), *destination)) {
                    ++failedOperations_;
                    IPR_REPORT_ERROR(kCategory, "could not generate the mipmaps of a ", destination->width(), " x ", destination->height(),
                        " texture of format ", static_cast<int>(destination->format()));
                }
                break;
        }
    }
}

} // namespace ipr::webgpu
