//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/RenderContext.h"
#include "Metal/AuxiliaryAttachment.h"
#include "Metal/TaskRecorder.h"
#include "Diagnostics/Diagnostics.h"
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <tuple>
#include <utility>

namespace {

thread_local ipr::rendering::AttachmentAccessLog *currentAccessLog = nullptr;
thread_local ipr::metal::TaskAccessAudit *currentTaskAudit = nullptr;

} // namespace

/// The texture a declaration names for `texture`: a view's root texture, since an operation declares
/// the texture it reads or writes, not each view of it it binds.
static const void *auditedTexture(const void *texture) {
    id<MTLTexture> root = (__bridge id<MTLTexture>)texture;
    while (root.parentTexture) {
        root = root.parentTexture;
    }
    return (__bridge const void *)root;
}

/// Forwards every message to an encoder and records the textures the encoder reads into the
/// active attachment access log: every texture a render or compute encoder binds (a compute
/// kernel's written textures count as reads, conservatively), and a blit's sources. A blit's
/// destinations are partial writes.
@interface IPRAttachmentRecordingEncoder : NSProxy
- (instancetype)initWithEncoder:(id)encoder;
@end

@implementation IPRAttachmentRecordingEncoder {
    id _encoder;
}

- (instancetype)initWithEncoder:(id)encoder {
    _encoder = encoder;
    return self;
}

- (NSMethodSignature *)methodSignatureForSelector:(SEL)selector {
    return [_encoder methodSignatureForSelector:selector];
}

- (BOOL)respondsToSelector:(SEL)selector {
    return [_encoder respondsToSelector:selector];
}

- (BOOL)conformsToProtocol:(Protocol *)protocol {
    return [_encoder conformsToProtocol:protocol];
}

- (void)forwardInvocation:(NSInvocation *)invocation {
    auto *log = currentAccessLog;
    auto *audit = currentTaskAudit;
    if (log || audit) {
        const auto read = [log, audit](const void *texture, ipr::rendering::AttachmentRead kind) {
            if (log) {
                log->recordRead(texture, kind);
            }
            if (audit) {
                audit->reads.push_back(auditedTexture(texture));
            }
        };
        const auto write = [log, audit](const void *texture) {
            if (log) {
                log->recordPartialWrite(texture);
            }
            if (audit) {
                audit->writes.push_back(auditedTexture(texture));
            }
        };
        const char *name = sel_getName(invocation.selector);
        NSMethodSignature *signature = invocation.methodSignature;
        const bool binds = std::strncmp(name, "set", 3) == 0;
        const bool copiesTexture = std::strncmp(name, "copyFromTexture", 15) == 0;
        const bool generatesMipmaps = std::strcmp(name, "generateMipmapsForTexture:") == 0;
        bool first = true;
        for (NSUInteger index = 2; index < signature.numberOfArguments; ++index) {
            const char *type = [signature getArgumentTypeAtIndex:index];
            if (type[0] == '@') {
                __unsafe_unretained id argument = nil;
                [invocation getArgument:&argument atIndex:index];
                if (![argument conformsToProtocol:@protocol(MTLTexture)]) {
                    continue;
                }
                const void *texture = (__bridge const void *)argument;
                if (binds) {
                    read(texture, ipr::rendering::AttachmentRead::sample);
                } else if ((copiesTexture && first) || generatesMipmaps) {
                    read(texture, ipr::rendering::AttachmentRead::copy);
                    if (generatesMipmaps) {
                        write(texture);
                    }
                } else if (std::strncmp(name, "copy", 4) == 0) {
                    write(texture);
                } else {
                    read(texture, ipr::rendering::AttachmentRead::copy);
                }
                first = false;
            } else if (binds && std::strstr(name, "Textures:withRange:") && std::strncmp(type[0] == 'r' ? type + 1 : type, "^@", 2) == 0 &&
                index + 1 < signature.numberOfArguments &&
                std::strncmp([signature getArgumentTypeAtIndex:index + 1], "{_NSRange", 9) == 0) {
                // setFragmentTextures:withRange: and its vertex and compute forms.
                const id __unsafe_unretained *textures = nullptr;
                NSRange range{};
                [invocation getArgument:&textures atIndex:index];
                [invocation getArgument:&range atIndex:index + 1];
                for (NSUInteger slot = 0; textures && slot < range.length; ++slot) {
                    read((__bridge const void *)textures[slot], ipr::rendering::AttachmentRead::sample);
                }
            }
        }
    }
    [invocation invokeWithTarget:_encoder];
    if (log && invocation.selector == @selector(endEncoding)) {
        log->endEncoder();
    }
}

@end

namespace ipr::metal {

namespace {

/// The attribution of encoders opened outside a frame's recording; within one the recorder's
/// (`rendering::FrameRecorder::attribution`) applies.
thread_local rendering::Attribution fallbackAttribution;
thread_local rendering::FrameRecorder *attributionRecorderOnThread = nullptr;

const rendering::Attribution &attribution() {
    return attributionRecorderOnThread ? attributionRecorderOnThread->attribution() : fallbackAttribution;
}
std::atomic<bool> encoderLabels{false};

template <typename Encoder>
Encoder recordingEncoder(Encoder encoder) {
    if (!encoder || (!currentAccessLog && !currentTaskAudit)) {
        return encoder;
    }
    if (currentAccessLog) {
        currentAccessLog->beginEncoder();
    }
    return (Encoder)[[IPRAttachmentRecordingEncoder alloc] initWithEncoder:encoder];
}

ipr::rendering::AttachmentStore attachmentStore(MTLRenderPassColorAttachmentDescriptor *attachment) {
    if (attachment.texture.storageMode == MTLStorageModeMemoryless) {
        return ipr::rendering::AttachmentStore::memoryless;
    }
    return attachment.storeAction == MTLStoreActionDontCare ? ipr::rendering::AttachmentStore::discard
                                                            : ipr::rendering::AttachmentStore::store;
}

std::string layerLabel(const Layer &layer) {
    std::string name = layer.name().value_or("");
    for (auto &character : name) {
        if (character == ' ' || character == '=' || character == ',') {
            character = '_';
        }
    }
    return name;
}

void rememberLayerName(FrameMetrics &metrics, const Layer *layer) {
    if (!layer || !layer->name() || metrics.layerNames.contains(layer->renderID())) {
        return;
    }
    metrics.layerNames.emplace(layer->renderID(), layerLabel(*layer));
}

uintptr_t textureIdentity(id<MTLTexture> texture) {
    return reinterpret_cast<uintptr_t>((__bridge const void *)texture);
}

/// The extent requested for `texture` this frame, or its size when it was not requested.
std::pair<uint32_t, uint32_t> validExtent(const FrameMetrics &metrics, id<MTLTexture> texture) {
    const auto requested = metrics.requestedExtents.find(textureIdentity(texture));
    if (requested != metrics.requestedExtents.end()) {
        return requested->second;
    }
    return {static_cast<uint32_t>(texture.width), static_cast<uint32_t>(texture.height)};
}

/// Adds an encoder to the current reason's totals, with a render pass's attachment extents and
/// whether it is a segment of the frame target.
void countPass(FrameMetrics &metrics, MTLRenderPassColorAttachmentDescriptor *attachment) {
    auto &totals = metrics.reasons[static_cast<size_t>(attribution().reason)];
    ++totals.passes;
    if (!attachment || !attachment.texture) {
        return;
    }
    id<MTLTexture> texture = attachment.texture;
    const auto [width, height] = validExtent(metrics, texture);
    totals.validPixels += static_cast<uint64_t>(width) * height;
    totals.allocatedPixels += static_cast<uint64_t>(texture.width) * texture.height;
    if (metrics.frameTarget != 0 && textureIdentity(texture) == metrics.frameTarget) {
        ++metrics.frameTargetSegments;
    }
}

/// Counts a surface acquired under the current reason and remembers its requested extent.
void countSurface(FrameMetrics *metrics, id<MTLTexture> texture, size_t width, size_t height) {
    if (!metrics || !texture) {
        return;
    }
    ++metrics->reasons[static_cast<size_t>(attribution().reason)].surfaces;
    metrics->requestedExtents[textureIdentity(texture)] = {static_cast<uint32_t>(width), static_cast<uint32_t>(height)};
}

void recordPass(FrameMetrics *metrics, EncoderKind kind, MTLRenderPassColorAttachmentDescriptor *attachment) {
    if (!metrics) {
        return;
    }
    countPass(*metrics, attachment);
    if (!metrics->recordsPasses) {
        return;
    }
    RenderPassRecord record;
    record.kind = kind;
    record.reason = attribution().reason;
    record.layer = attribution().layer ? attribution().layer->renderID() : 0;
    if (attachment && attachment.texture) {
        record.width = static_cast<uint32_t>(attachment.texture.width);
        record.height = static_cast<uint32_t>(attachment.texture.height);
        std::tie(record.validWidth, record.validHeight) = validExtent(*metrics, attachment.texture);
        record.pixelFormat = static_cast<uint32_t>(attachment.texture.pixelFormat);
        record.loadAction = static_cast<uint8_t>(attachment.loadAction);
        record.storeAction = static_cast<uint8_t>(attachment.storeAction);
        const auto identity = textureIdentity(attachment.texture);
        record.target = metrics->passTargets.try_emplace(identity, static_cast<uint32_t>(metrics->passTargets.size() + 1)).first->second;
        if (attachment.loadAction == MTLLoadActionLoad && !metrics->passes.empty() &&
            metrics->passes.back().kind == EncoderKind::render && metrics->passes.back().target == record.target) {
            ++metrics->reopenedPasses;
        }
    }
    record.firstDraw = static_cast<uint32_t>(metrics->draws.size());
    rememberLayerName(*metrics, attribution().layer);
    metrics->passes.push_back(record);
}

/// The label of the encoder opened now (`IPR_PASS_LABELS`), or nil.
NSString *encoderLabel(const FrameMetrics *metrics) {
    if (!encoderLabels.load(std::memory_order_relaxed)) {
        return nil;
    }
    std::string label = description(attribution().reason);
    if (attribution().layer) {
        label += " #" + std::to_string(attribution().layer->renderID());
        if (attribution().layer->name()) {
            label += " " + *attribution().layer->name();
        }
    }
    // The command buffer identifies the frame; this index identifies the pass even when
    // equal labels repeat or GPU execution differs from encoding order.
    if (metrics && metrics->recordsPasses && !metrics->passes.empty()) {
        label += " [pass=" + std::to_string(metrics->passes.size() - 1) + "]";
    }
    return [NSString stringWithUTF8String:label.c_str()];
}

} // namespace

PassAttributionScope::PassAttributionScope(RenderPassReason reason, const Layer *layer)
    : recorder_(attributionRecorderOnThread), previous_(fallbackAttribution) {
    if (recorder_) {
        previous_ = recorder_->pushAttribution(reason, layer);
        return;
    }
    if (reason != RenderPassReason::unattributed) {
        fallbackAttribution.reason = reason;
    }
    if (layer) {
        fallbackAttribution.layer = layer;
    }
}

PassAttributionScope::~PassAttributionScope() {
    if (recorder_) {
        recorder_->restoreAttribution(previous_);
        return;
    }
    fallbackAttribution = previous_;
}

rendering::Attribution currentAttribution() {
    return attribution();
}

rendering::FrameRecorder *attributionRecorder() {
    return attributionRecorderOnThread;
}

void setAttributionRecorder(rendering::FrameRecorder *recorder) {
    attributionRecorderOnThread = recorder;
}

void setLabelsEncoders(bool labels) {
    encoderLabels.store(labels, std::memory_order_relaxed);
}

bool labelsEncoders() {
    return encoderLabels.load(std::memory_order_relaxed);
}

DrawRecord *beginDrawRecord(FrameMetrics *metrics, id<MTLRenderPipelineState> pipeline) {
    if (!metrics || !metrics->recordsPasses || metrics->passes.empty()) {
        return nullptr;
    }
    DrawRecord draw;
    draw.pass = static_cast<uint32_t>(metrics->passes.size() - 1);
    if (pipeline.label) {
        draw.pipeline = pipeline.label.UTF8String;
    }
    draw.firstLayer = static_cast<uint32_t>(metrics->drawLayers.size());
    metrics->draws.push_back(std::move(draw));
    metrics->passes.back().drawCount += 1;
    return &metrics->draws.back();
}

void appendDrawLayer(FrameMetrics &metrics, DrawRecord &draw, const Layer *layer) {
    if (!layer) {
        return;
    }
    const uint64_t identity = layer->renderID();
    if (draw.layerCount > 0 && metrics.drawLayers.back() == identity) {
        return;
    }
    metrics.drawLayers.push_back(identity);
    draw.layerCount += 1;
    rememberLayerName(metrics, layer);
}

void recordDraw(FrameMetrics *metrics, id<MTLRenderPipelineState> pipeline, uint32_t instances, uint64_t shadedPixels, const Layer *layer) {
    DrawRecord *draw = beginDrawRecord(metrics, pipeline);
    if (!draw) {
        return;
    }
    draw->instances = instances;
    draw->shadedPixels = shadedPixels;
    draw->unclippedInstances = instances;
    appendDrawLayer(*metrics, *draw, layer ? layer : attribution().layer);
}

id<MTLTexture> RenderContext::acquireTemporaryTexture(size_t width, size_t height, ipr::TextureDescriptor descriptor) {
    return acquireTemporaryTexture(width, height, descriptor, {});
}

id<MTLTexture> RenderContext::acquireTemporaryTexture(size_t width, size_t height, ipr::TextureDescriptor descriptor, TexturePoolFlags flags) {
    const auto format = pixelFormat(descriptor.pixelFormat);
    if (format == MTLPixelFormatInvalid) {
        return nil;
    }
    return acquireTemporaryTexture(width, height, format, textureUsage(descriptor.usage), flags);
}

id<MTLTexture> RenderContext::acquireTemporaryTexture(
    size_t width,
    size_t height,
    MTLPixelFormat pixelFormat,
    MTLTextureUsage usage
) {
    return acquireTemporaryTexture(width, height, pixelFormat, usage, {});
}

id<MTLTexture> RenderContext::acquireTemporaryTexture(
    size_t width,
    size_t height,
    MTLPixelFormat pixelFormat,
    MTLTextureUsage usage,
    TexturePoolFlags flags
) {
    if (width <= 0 || height <= 0) {
        return nil;
    }

    if (flags.cpuWritable) {
        // Host-written contents, not a surface a pass renders.
        if (texturePool) {
            return texturePool->acquireTexture(width, height, pixelFormat, usage, flags);
        }
        return acquireStagingTexture(width, height, pixelFormat);
    }
    id<MTLTexture> texture;
    if (texturePool) {
        texture = texturePool->acquireTexture(width, height, pixelFormat, usage, flags);
    } else {
        auto textureDescriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat width:width height:height mipmapped:NO];
        textureDescriptor.usage = usage;
        textureDescriptor.storageMode = MTLStorageModePrivate;
        countTextureAllocation(frameMetrics.get());
        texture = [device newTextureWithDescriptor:textureDescriptor];
    }
    countSurface(frameMetrics.get(), texture, width, height);
    if (surfaces) {
        surfaces->checkOut(texture, width, height);
    }
    return texture;
}

void RenderContext::countOwnedSurface(id<MTLTexture> texture, size_t width, size_t height) {
    countSurface(frameMetrics.get(), texture, width, height);
}

id<MTLTexture> RenderContext::acquireStagingTexture(size_t width, size_t height, MTLPixelFormat pixelFormat) {
    if (width == 0 || height == 0) {
        return nil;
    }
    auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat width:width height:height mipmapped:NO];
    descriptor.usage = MTLTextureUsageShaderRead;
    #if TARGET_OS_IPHONE
    descriptor.storageMode = MTLStorageModeShared;
    #elif TARGET_OS_OSX
    descriptor.storageMode = MTLStorageModeManaged;
    #endif
    countTextureAllocation(frameMetrics.get());
    return [device newTextureWithDescriptor:descriptor];
}

id<MTLTexture> RenderContext::acquireMipmappedTexture(size_t width, size_t height, MTLPixelFormat pixelFormat, MTLTextureUsage usage) {
    if (width == 0 || height == 0) {
        return nil;
    }
    id<MTLTexture> texture;
    if (texturePool) {
        texture = texturePool->acquireTexture(width, height, pixelFormat, usage, {.mipmapped = true});
    } else {
        auto descriptor = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:pixelFormat width:width height:height mipmapped:YES];
        descriptor.usage = usage;
        descriptor.storageMode = MTLStorageModePrivate;
        countTextureAllocation(frameMetrics.get());
        texture = [device newTextureWithDescriptor:descriptor];
    }
    countSurface(frameMetrics.get(), texture, width, height);
    if (surfaces) {
        surfaces->checkOut(texture, width, height);
    }
    return texture;
}

rendering::SurfaceRef RenderContext::acquireSurface(
    size_t width,
    size_t height,
    MTLPixelFormat pixelFormat,
    MTLTextureUsage usage,
    TexturePoolFlags flags
) {
    id<MTLTexture> texture = acquireTemporaryTexture(width, height, pixelFormat, usage, flags);
    return surfaceTable().surface(texture);
}

void RenderContext::releaseTemporaryTexture(id<MTLTexture> texture) {
    if (!texturePool || !texture) {
        return;
    }
    // Only a texture the pool actually released can be reissued; a persistent raster or an
    // output handed here is left alone.
    if (!texturePool->releaseTexture(texture)) {
        return;
    }
    if (surfaces) {
        surfaces->checkIn(texture);
    }
    if (texturePool->poisonsReleasedTextures() && currentCommandBuffer && !currentRenderTask &&
        (texture.usage & MTLTextureUsageRenderTarget)) {
        // A read encoded after this point sees magenta instead of the released contents.
        const PassAttributionScope attribution(RenderPassReason::poison);
        MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(frameMetrics.get());
        pass.colorAttachments[0].texture = texture;
        pass.colorAttachments[0].loadAction = MTLLoadActionClear;
        pass.colorAttachments[0].clearColor = MTLClearColorMake(1.0, 0.0, 1.0, 1.0);
        pass.colorAttachments[0].storeAction = MTLStoreActionStore;
        beginRenderPass(currentCommandBuffer, pass, frameMetrics.get()).end();
    }
}

MTLRenderPassDescriptor *makeRenderPassDescriptor(FrameMetrics *metrics) {
    if (metrics) {
        ++metrics->passDescriptors;
    }
    // One descriptor serves every pass: an encoder copies its state at creation, every caller
    // sets color attachment 0 before encoding, and encoding is single-threaded. The attachment is
    // reset here so no caller inherits another's texture, actions or clear color.
    static MTLRenderPassDescriptor *shared = nil;
    if (!shared) {
        shared = [MTLRenderPassDescriptor renderPassDescriptor];
    }
    MTLRenderPassColorAttachmentDescriptor *attachment = shared.colorAttachments[0];
    attachment.texture = nil;
    attachment.loadAction = MTLLoadActionDontCare;
    attachment.storeAction = MTLStoreActionStore;
    attachment.clearColor = MTLClearColorMake(0, 0, 0, 0);
    return shared;
}

namespace {

uint64_t currentOwner() {
    return attribution().layer ? attribution().layer->renderID() : 0;
}

/// Opens a native render encoder for `pass` and records it in the attachment access log.
id<MTLRenderCommandEncoder> openRenderEncoder(
    id<MTLCommandBuffer> commandBuffer,
    MTLRenderPassDescriptor *pass,
    NSString *label,
    const char *reason,
    RenderPassAttachments attachments
) {
    // Every IPR pass carries the auxiliary attachment its pipelines declare; a client's pass does not.
    if (attachments == RenderPassAttachments::withAuxiliary) {
        attachAuxiliaryAttachment(pass);
    } else {
        pass.colorAttachments[1].texture = nil;
    }
    id<MTLRenderCommandEncoder> encoder = [commandBuffer renderCommandEncoderWithDescriptor:pass];
    pass.colorAttachments[1].texture = nil;
    if (encoder && label) {
        encoder.label = label;
    }
    encoder = recordingEncoder(encoder);
    if (encoder && currentAccessLog) {
        auto *attachment = pass.colorAttachments[0];
        currentAccessLog->recordAttachment((__bridge const void *)attachment.texture, attachment.loadAction == MTLLoadActionLoad,
            attachmentStore(attachment), reason);
    }
    return encoder;
}

/// Records an access log event in order with the frame's tasks while a frame records them.
void recordAccess(std::function<void()> event) {
    if (TaskRecorder *recorder = currentTaskRecorder()) {
        const size_t index = recorder->appendTask(rendering::FrameOperationKind::accessRecord, nil, attribution().reason, currentOwner());
        recorder->body(index).accessRecord = std::move(event);
        return;
    }
    event();
}

} // namespace

RenderPassTask beginRenderPass(
    id<MTLCommandBuffer> commandBuffer,
    MTLRenderPassDescriptor *pass,
    FrameMetrics *metrics,
    RenderPassAttachments attachments
) {
    MTLRenderPassColorAttachmentDescriptor *attachment = pass.colorAttachments[0];
    id<MTLTexture> output = attachment.texture;
    if (metrics) {
        ++metrics->renderEncoders;
        recordPass(metrics, EncoderKind::render, attachment);
    }
    NSString *label = encoderLabel(metrics);
    const TaskPlacement placement{output, 0, 0, (uint32_t)output.width, (uint32_t)output.height};
    RenderPassTask task;
    if (TaskRecorder *recorder = currentTaskRecorder()) {
        // While a frame records its tasks the pass is a recorded task, encoded later in this order.
        const size_t index = recorder->appendTask(rendering::FrameOperationKind::draw, commandBuffer, attribution().reason, currentOwner());
        rendering::FrameOperation &recorded = recorder->operation(index);
        recorded.output = recorder->surfaceTable().surface(output);
        recorded.load = attachment.loadAction == MTLLoadActionLoad
            ? rendering::LoadAction::load
            : (attachment.loadAction == MTLLoadActionClear ? rendering::LoadAction::clear : rendering::LoadAction::dontCare);
        recorded.store = attachment.storeAction == MTLStoreActionDontCare ? rendering::StoreAction::dontCare
                                                                          : rendering::StoreAction::store;
        const MTLClearColor clearColor = attachment.clearColor;
        recorded.clearColor = {clearColor.red, clearColor.green, clearColor.blue, clearColor.alpha};
        const auto [width, height] = metrics && output
            ? validExtent(*metrics, output)
            : std::pair<uint32_t, uint32_t>{static_cast<uint32_t>(output.width), static_cast<uint32_t>(output.height)};
        recorded.outputWidth = width;
        recorded.outputHeight = height;
        recorded.clears = attachment.loadAction == MTLLoadActionClear;
        recorded.mipmapped = output && output.mipmapLevelCount > 1;
        recorder->body(index).label = label;
        recorder->body(index).attachments = attachments;
        task = RenderPassTask::recorded(recorder, index, recorder->generation(), placement);
    } else {
        task = RenderPassTask::immediate(
            openRenderEncoder(commandBuffer, pass, label, description(attribution().reason), attachments), placement
        );
    }
    // The shared descriptor must not keep the target alive past its pass (outputs are released
    // when replaced); the task holds its own reference.
    attachment.texture = nil;
    return task;
}

void encodeBlitPass(id<MTLCommandBuffer> commandBuffer, FrameMetrics *metrics, std::initializer_list<id<MTLTexture>> inputs, BlitTaskDraw draw) {
    if (metrics) {
        ++metrics->blitEncoders;
        recordPass(metrics, EncoderKind::blit, nil);
    }
    NSString *label = encoderLabel(metrics);
    if (TaskRecorder *recorder = currentTaskRecorder()) {
        const size_t index = recorder->appendTask(rendering::FrameOperationKind::blit, commandBuffer, attribution().reason, currentOwner());
        for (id<MTLTexture> input : inputs) {
            recorder->declareRead(index, input);
        }
        TaskBody &body = recorder->body(index);
        body.label = label;
        body.blitDraw = std::move(draw);
        return;
    }
    id<MTLBlitCommandEncoder> encoder = [commandBuffer blitCommandEncoder];
    if (encoder && label) {
        encoder.label = label;
    }
    encoder = recordingEncoder(encoder);
    if (encoder) {
        draw(encoder);
        [encoder endEncoding];
    }
}

void encodeComputePass(id<MTLCommandBuffer> commandBuffer, FrameMetrics *metrics, std::initializer_list<id<MTLTexture>> inputs, ComputeTaskDraw draw) {
    encodeComputePass(commandBuffer, metrics, inputs, {}, std::move(draw));
}

void encodeComputePass(
    id<MTLCommandBuffer> commandBuffer,
    FrameMetrics *metrics,
    std::initializer_list<id<MTLTexture>> inputs,
    std::initializer_list<id<MTLTexture>> outputs,
    ComputeTaskDraw draw
) {
    TaskInputs declaredInputs;
    for (id<MTLTexture> input : inputs) {
        declaredInputs.append(input);
    }
    TaskInputs declaredOutputs;
    for (id<MTLTexture> output : outputs) {
        declaredOutputs.append(output);
    }
    encodeComputePass(commandBuffer, metrics, declaredInputs, declaredOutputs, std::move(draw));
}

void encodeComputePass(
    id<MTLCommandBuffer> commandBuffer,
    FrameMetrics *metrics,
    const TaskInputs &inputs,
    const TaskInputs &outputs,
    ComputeTaskDraw draw
) {
    if (TaskRecorder *recorder = currentTaskRecorder()) {
        const auto [index, opened] =
            recorder->startComputeEncoder(commandBuffer, attribution().reason, currentOwner());
        TaskBody &body = recorder->body(index);
        if (opened) {
            if (metrics) {
                ++metrics->computeEncoders;
                recordPass(metrics, EncoderKind::compute, nil);
            }
            body.label = encoderLabel(metrics);
        }
        for (size_t input = 0; input < inputs.size(); ++input) {
            recorder->declareRead(index, inputs[input]);
        }
        for (size_t output = 0; output < outputs.size(); ++output) {
            recorder->declareWrite(index, outputs[output]);
        }
        body.computeDraws.push_back(std::move(draw));
        return;
    }
    if (metrics) {
        ++metrics->computeEncoders;
        recordPass(metrics, EncoderKind::compute, nil);
    }
    NSString *label = encoderLabel(metrics);
    id<MTLComputeCommandEncoder> encoder = [commandBuffer computeCommandEncoder];
    if (encoder && label) {
        encoder.label = label;
    }
    encoder = recordingEncoder(encoder);
    if (encoder) {
        draw(encoder);
        [encoder endEncoding];
    }
}

void encodeBlitSteps(id<MTLCommandBuffer> commandBuffer, FrameMetrics *metrics, std::vector<rendering::BlitStep> steps) {
    if (metrics) {
        ++metrics->blitEncoders;
        recordPass(metrics, EncoderKind::blit, nil);
    }
    #if defined(IPR_DEBUG)
    for (const rendering::BlitStep &step : steps) {
        if (!rendering::isValidBlitStep(step)) {
            IPR_REPORT_MISUSE("Renderer", "a blit step names a missing surface or a region outside it");
        }
    }
    #endif
    NSString *label = encoderLabel(metrics);
    if (TaskRecorder *recorder = currentTaskRecorder()) {
        const size_t index = recorder->appendBlit(commandBuffer, attribution().reason, currentOwner(), std::move(steps));
        recorder->body(index).label = label;
        return;
    }
    id<MTLBlitCommandEncoder> encoder = [commandBuffer blitCommandEncoder];
    if (encoder && label) {
        encoder.label = label;
    }
    encoder = recordingEncoder(encoder);
    if (encoder) {
        for (const rendering::BlitStep &step : steps) {
            encodeBlitStep(encoder, step);
        }
        [encoder endEncoding];
    }
}

void encodeCopyPass(
    id<MTLCommandBuffer> commandBuffer,
    FrameMetrics *metrics,
    id<MTLTexture> source,
    MTLOrigin sourceOrigin,
    MTLSize size,
    id<MTLTexture> destination,
    MTLOrigin destinationOrigin
) {
    TaskRecorder *recorder = currentTaskRecorder();
    SurfaceTable &surfaces = recorder ? recorder->surfaceTable() : SurfaceTable::fallback();
    std::vector<rendering::BlitStep> steps;
    steps.push_back(rendering::BlitStep::copy(
        surfaces.surface(source),
        (uint32_t)sourceOrigin.x,
        (uint32_t)sourceOrigin.y,
        (uint32_t)size.width,
        (uint32_t)size.height,
        surfaces.surface(destination),
        (uint32_t)destinationOrigin.x,
        (uint32_t)destinationOrigin.y
    ));
    encodeBlitSteps(commandBuffer, metrics, std::move(steps));
}

id<MTLRenderCommandEncoder> openRecordedRenderEncoder(const rendering::FrameOperation &operation, const TaskBody &body) {
    MTLRenderPassDescriptor *pass = makeRenderPassDescriptor(nullptr);
    MTLRenderPassColorAttachmentDescriptor *attachment = pass.colorAttachments[0];
    attachment.texture = texture(operation.output);
    attachment.loadAction = operation.load == rendering::LoadAction::load
        ? MTLLoadActionLoad
        : (operation.load == rendering::LoadAction::clear ? MTLLoadActionClear : MTLLoadActionDontCare);
    attachment.storeAction = operation.store == rendering::StoreAction::dontCare ? MTLStoreActionDontCare : MTLStoreActionStore;
    attachment.clearColor = MTLClearColorMake(
        operation.clearColor.red, operation.clearColor.green, operation.clearColor.blue, operation.clearColor.alpha
    );
    id<MTLRenderCommandEncoder> encoder =
        openRenderEncoder(body.commandBuffer, pass, body.label, description(operation.reason), body.attachments);
    attachment.texture = nil;
    return encoder;
}

id<MTLBlitCommandEncoder> openRecordedBlitEncoder(const TaskBody &body) {
    id<MTLBlitCommandEncoder> encoder = [body.commandBuffer blitCommandEncoder];
    if (encoder && body.label) {
        encoder.label = body.label;
    }
    return recordingEncoder(encoder);
}

id<MTLComputeCommandEncoder> openRecordedComputeEncoder(const TaskBody &body) {
    id<MTLComputeCommandEncoder> encoder = [body.commandBuffer computeCommandEncoder];
    if (encoder && body.label) {
        encoder.label = body.label;
    }
    return recordingEncoder(encoder);
}

bool endRenderPassLeftOpenByCallback(
    RenderContext &context,
    const RenderPassTask &openOnEntry,
    const char *callback,
    DiagnosticGate &gate
) {
    if (!context.currentRenderTask || context.currentRenderTask == openOnEntry) {
        gate.reset();
        return false;
    }
    // Before passes were recorded, the open encoder reached the renderer's context: its next draw
    // list would have continued the callback's pass on the callback's target, or a new encoder
    // would have been made while it was open. The pass ends where the callback left it.
    gate.report(DiagnosticLevel::Error, "Renderer", diagnostics::message(
        callback, " returned with a render pass open on its context; the pass was ended and the frame continues"
    ));
    context.endRenderEncoding();
    return true;
}

bool attachmentVerificationRequested() {
    static const bool requested = [] {
        const char *value = std::getenv("IPR_ATTACHMENT_VERIFY");
        return value && std::strcmp(value, "1") == 0;
    }();
    return requested;
}

bool frameDigestRequested() {
    static const bool requested = [] {
        const char *value = std::getenv("IPR_FRAME_DIGEST");
        return value && std::strcmp(value, "1") == 0;
    }();
    return requested;
}

TaskAccessAuditScope::TaskAccessAuditScope(TaskAccessAudit *audit) : previous_(currentTaskAudit) {
    currentTaskAudit = audit;
}

TaskAccessAuditScope::~TaskAccessAuditScope() {
    currentTaskAudit = previous_;
}

AttachmentAccessScope::AttachmentAccessScope(ipr::rendering::AttachmentAccessLog *log) : previous_(currentAccessLog) {
    currentAccessLog = log;
}

AttachmentAccessScope::~AttachmentAccessScope() {
    currentAccessLog = previous_;
}

void recordTextureRead(id<MTLTexture> texture, ipr::rendering::AttachmentRead read) {
    if (auto *log = currentAccessLog) {
        recordAccess([log, texture, read] {
            log->recordRead((__bridge const void *)texture, read);
        });
    }
}

} // namespace ipr::metal
