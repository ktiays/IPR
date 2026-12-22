//
//  Created by ktiays on 2026/11/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Vulkan/FrameEncoder.h"
#include "Diagnostics/Diagnostics.h"
#include <algorithm>

namespace ipr::vulkan {

using rendering::FrameOperation;
using rendering::FrameOperationKind;
using rendering::ResourceUsage;
using rendering::ScheduledPass;

namespace {

constexpr const char *kCategory = "VulkanEncoder";

constexpr VkAccessFlags kWriteAccessMask =
    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
    VK_ACCESS_SHADER_WRITE_BIT |
    VK_ACCESS_TRANSFER_WRITE_BIT;

VkClearValue clearColorValue(const rendering::ClearColor &clear) {
    VkClearValue value{};
    value.color.float32[0] = static_cast<float>(clear.red);
    value.color.float32[1] = static_cast<float>(clear.green);
    value.color.float32[2] = static_cast<float>(clear.blue);
    value.color.float32[3] = static_cast<float>(clear.alpha);
    return value;
}

} // namespace

VkImageUsageFlags requiredImageUsage(ResourceUsage usage) {
    VkImageUsageFlags flags = 0;
    if (rendering::hasUsage(usage, ResourceUsage::sampled)) {
        flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    if (rendering::hasUsage(usage, ResourceUsage::colorAttachment)) {
        flags |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    }
    if (rendering::hasUsage(usage, ResourceUsage::storageWrite)) {
        flags |= VK_IMAGE_USAGE_STORAGE_BIT;
    }
    if (rendering::hasUsage(usage, ResourceUsage::transferSource)) {
        flags |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    if (rendering::hasUsage(usage, ResourceUsage::transferDestination)) {
        flags |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    }
    if (rendering::hasUsage(usage, ResourceUsage::mipmapGeneration)) {
        flags |= VK_IMAGE_USAGE_SAMPLED_BIT;
    }
    return flags;
}

FrameEncoder::FrameEncoder(Device &device, SurfaceTable &surfaces, DescriptorArena &descriptors)
    : device_(device),
      surfaces_(surfaces),
      descriptors_(descriptors),
      mipmaps_(device) {}

FrameEncoder::~FrameEncoder() {
    if (commandBuffer_ != VK_NULL_HANDLE) {
        device_.discardCommands(commandBuffer_);
        commandBuffer_ = VK_NULL_HANDLE;
    }
    auxiliaryAttachments_.clear();
    VkDevice vkDevice = device_.device();
    for (auto &[key, pass] : renderPasses_) {
        if (pass != VK_NULL_HANDLE) {
            vkDestroyRenderPass(vkDevice, pass, nullptr);
        }
    }
}

VkRenderPass FrameEncoder::compatibleRenderPass(VkFormat format, RenderPassMode mode) {
    return renderPass(format, VK_ATTACHMENT_LOAD_OP_LOAD, VK_ATTACHMENT_STORE_OP_STORE, mode);
}

VkRenderPass FrameEncoder::renderPass(
    VkFormat format,
    VkAttachmentLoadOp loadOp,
    VkAttachmentStoreOp storeOp,
    RenderPassMode mode
) {
    if (mode != RenderPassMode::standard && !device_.capabilities().supportsRasterizationOrderColorAttachmentAccess) {
        return VK_NULL_HANDLE;
    }
    const RenderPassKey key{format, loadOp, storeOp, mode};
    const auto found = renderPasses_.find(key);
    if (found != renderPasses_.end()) {
        return found->second;
    }

    const bool programmable = mode != RenderPassMode::standard;
    const bool dualAttachment = mode == RenderPassMode::cornerMaskAttachment;
    const VkImageLayout colorLayout = programmable
        ? VK_IMAGE_LAYOUT_GENERAL
        : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentDescription attachments[2]{};
    attachments[0].format = format;
    attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
    attachments[0].loadOp = loadOp;
    attachments[0].storeOp = storeOp;
    attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[0].initialLayout = colorLayout;
    attachments[0].finalLayout = colorLayout;

    if (dualAttachment) {
        attachments[1].format = format;
        attachments[1].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[1].initialLayout = VK_IMAGE_LAYOUT_GENERAL;
        attachments[1].finalLayout = VK_IMAGE_LAYOUT_GENERAL;
    }

    VkAttachmentReference colorRefs[2]{};
    colorRefs[0] = {0, colorLayout};
    colorRefs[1] = {1, VK_IMAGE_LAYOUT_GENERAL};

    VkAttachmentReference inputRefs[2]{};
    inputRefs[0] = {0, VK_IMAGE_LAYOUT_GENERAL};
    inputRefs[1] = {1, VK_IMAGE_LAYOUT_GENERAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = dualAttachment ? 2u : 1u;
    subpass.pColorAttachments = colorRefs;
    if (programmable) {
        #if defined( VK_EXT_rasterization_order_attachment_access )
        subpass.flags = VK_SUBPASS_DESCRIPTION_RASTERIZATION_ORDER_ATTACHMENT_COLOR_ACCESS_BIT_EXT;
        #endif
        subpass.inputAttachmentCount = dualAttachment ? 2u : 1u;
        subpass.pInputAttachments = inputRefs;
    }

    VkRenderPassCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    info.attachmentCount = dualAttachment ? 2u : 1u;
    info.pAttachments = attachments;
    info.subpassCount = 1;
    info.pSubpasses = &subpass;

    VkRenderPass created = VK_NULL_HANDLE;
    if (vkCreateRenderPass(device_.device(), &info, nullptr, &created) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    renderPasses_.emplace(key, created);
    return created;
}

std::shared_ptr<Image> FrameEncoder::auxiliaryAttachment(uint32_t width, uint32_t height, VkFormat format) {
    for (const std::shared_ptr<Image> &cached : auxiliaryAttachments_) {
        if (cached && cached->width() == width && cached->height() == height && cached->format() == format) {
            return cached;
        }
    }
    Image::Descriptor descriptor;
    descriptor.width = width;
    descriptor.height = height;
    descriptor.format = format;
    descriptor.usage =
        VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT;
    descriptor.mipLevelCount = 1;
    descriptor.lazilyAllocated = true;
    auto created = Image::create(device_, descriptor);
    if (!created) {
        return nullptr;
    }
    constexpr size_t kMaxCachedAuxiliaries = 8;
    if (auxiliaryAttachments_.size() >= kMaxCachedAuxiliaries) {
        auxiliaryAttachments_.erase(auxiliaryAttachments_.begin());
    }
    auxiliaryAttachments_.push_back(created);
    return created;
}

size_t FrameEncoder::append(FrameOperationKind kind) {
    const rendering::Attribution &attribution = frame_.attribution();
    const size_t index = frame_.append(kind, commandStream(), attribution.reason, attribution.owner());
    bodies_.emplace_back();
    return index;
}

size_t FrameEncoder::beginDraw(const DrawPassDescriptor &descriptor) {
    const size_t index = append(FrameOperationKind::draw);
    FrameOperation &operation = frame_.operation(index);
    const Image *output = image(descriptor.output);
    operation.output = descriptor.output;
    operation.load = descriptor.load;
    operation.store = descriptor.store;
    operation.clearColor = descriptor.clearColor;
    operation.clears = descriptor.load == rendering::LoadAction::clear;
    operation.outputWidth = descriptor.width ? descriptor.width : (output ? output->width() : 0);
    operation.outputHeight = descriptor.height ? descriptor.height : (output ? output->height() : 0);
    operation.mipmapped = output && output->mipLevelCount() > 1;
    bodies_[index].restrictsClearArea = descriptor.restrictsClearArea;
    bodies_[index].clearAreaWidth = descriptor.clearAreaWidth;
    bodies_[index].clearAreaHeight = descriptor.clearAreaHeight;
    bodies_[index].clearAreaMargin = descriptor.clearAreaMargin;
    return index;
}

void FrameEncoder::markUsesProgrammableBlend(size_t operation) {
    if (operation < bodies_.size() && bodies_[operation].passMode == RenderPassMode::standard) {
        bodies_[operation].passMode = RenderPassMode::programmableBlend;
    }
}

void FrameEncoder::markUsesCornerMaskAttachment(size_t operation) {
    if (operation < bodies_.size()) {
        bodies_[operation].passMode = RenderPassMode::cornerMaskAttachment;
    }
}

void FrameEncoder::addDraw(
    size_t operation,
    std::span<const rendering::SurfaceRef> reads,
    RenderDraw draw
) {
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
    std::span<const rendering::SurfaceRef> reads,
    RenderDraw draw
) {
    FrameOperation &recorded = frame_.operation(operation);
    if (recorded.kind != FrameOperationKind::draw || recorded.ended) {
        IPR_REPORT_MISUSE(
            kCategory,
            "a composite run was added to operation ",
            operation,
            ", which is not an open draw operation"
        );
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

size_t FrameEncoder::addComputeDispatch(
    std::span<const rendering::SurfaceRef> reads,
    std::span<const rendering::SurfaceRef> writes,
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

size_t FrameEncoder::appendAccessRecord(std::function<void()> callback) {
    const size_t index = append(FrameOperationKind::accessRecord);
    bodies_[index].accessRecord = std::move(callback);
    return index;
}

VkCommandBuffer FrameEncoder::commandBuffer() {
    if (commandBuffer_ == VK_NULL_HANDLE) {
        commandBuffer_ = device_.beginCommands();
    }
    return commandBuffer_;
}

VkCommandBuffer FrameEncoder::takeCommandBuffer() {
    VkCommandBuffer cmd = commandBuffer_;
    commandBuffer_ = VK_NULL_HANDLE;
    return cmd;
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

void FrameEncoder::finishFrame(bool transitionToPresentLayout) {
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

    if (transitionToPresentLayout && schedule.presents) {
        VkCommandBuffer cmd = commandBuffer();
        if (cmd != VK_NULL_HANDLE) {
            applyTransition(cmd, schedule.presentation);
        }
    }
}

void FrameEncoder::discard() {
    frame_.discard();
    bodies_.clear();
    blitPixels_ = 0;
    if (commandBuffer_ != VK_NULL_HANDLE) {
        device_.discardCommands(commandBuffer_);
        commandBuffer_ = VK_NULL_HANDLE;
    }
}

namespace {

void collectImageLevelBarriers(
    Image &img,
    uint32_t baseLevel,
    uint32_t levelCount,
    VkImageLayout newLayout,
    VkPipelineStageFlags dstStage,
    VkAccessFlags dstAccess,
    bool preservesContents,
    std::vector<VkImageMemoryBarrier> &barriers,
    VkPipelineStageFlags &srcStageMask,
    VkPipelineStageFlags &dstStageMask
) {
    const uint32_t endLevel = std::min(baseLevel + levelCount, img.totalMipLevelCount());
    uint32_t level = baseLevel;
    while (level < endLevel) {
        const Image::MipState current = img.mipState(level);
        uint32_t runEnd = level + 1;
        while (runEnd < endLevel) {
            const Image::MipState next = img.mipState(runEnd);
            if (next.layout != current.layout || next.stage != current.stage || next.access != current.access) {
                break;
            }
            ++runEnd;
        }
        if (preservesContents && current.layout == newLayout &&
            (current.access & kWriteAccessMask) == 0 &&
            (dstAccess & kWriteAccessMask) == 0) {
            const Image::MipState merged{newLayout, current.stage | dstStage, current.access | dstAccess};
            for (uint32_t mip = level; mip < runEnd; ++mip) {
                img.setMipState(mip, merged);
            }
            level = runEnd;
            continue;
        }
        const VkImageLayout oldLayout = preservesContents ? current.layout : VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcAccessMask = current.access;
        barrier.dstAccessMask = dstAccess;
        barrier.oldLayout = oldLayout;
        barrier.newLayout = newLayout;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = img.image();
        barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        barrier.subresourceRange.baseMipLevel = level;
        barrier.subresourceRange.levelCount = runEnd - level;
        barrier.subresourceRange.baseArrayLayer = 0;
        barrier.subresourceRange.layerCount = 1;
        barriers.push_back(barrier);
        srcStageMask |= current.stage ? current.stage : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
        dstStageMask |= dstStage;
        const Image::MipState updated{newLayout, dstStage, dstAccess};
        for (uint32_t mip = level; mip < runEnd; ++mip) {
            img.setMipState(mip, updated);
        }
        level = runEnd;
    }
}

} // namespace

void FrameEncoder::transitionImageLevels(
    VkCommandBuffer cmd,
    Image &img,
    uint32_t baseLevel,
    uint32_t levelCount,
    VkImageLayout newLayout,
    VkPipelineStageFlags dstStage,
    VkAccessFlags dstAccess,
    bool preservesContents
) {
    std::vector<VkImageMemoryBarrier> barriers;
    VkPipelineStageFlags srcStageMask = 0;
    VkPipelineStageFlags dstStageMask = 0;
    collectImageLevelBarriers(
        img,
        baseLevel,
        levelCount,
        newLayout,
        dstStage,
        dstAccess,
        preservesContents,
        barriers,
        srcStageMask,
        dstStageMask
    );
    if (!barriers.empty()) {
        vkCmdPipelineBarrier(
            cmd,
            srcStageMask,
            dstStageMask,
            0,
            0,
            nullptr,
            0,
            nullptr,
            static_cast<uint32_t>(barriers.size()),
            barriers.data()
        );
    }
}

void FrameEncoder::validateTransitions(const ScheduledPass &pass) {
    const rendering::FrameSchedule &schedule = frame_.schedule();
    for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
        const rendering::ResourceTransition &transition = schedule.transitions[entry];
        const Image *resource = image(schedule.resources[transition.resource].surface);
        if (!resource) {
            continue;
        }
        const VkImageUsageFlags required = requiredImageUsage(transition.after);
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
                " image as usage ",
                static_cast<unsigned>(transition.after),
                ", which it was not created with"
            );
        }
        const bool attachedAndSampled = pass.kind == FrameOperationKind::draw &&
            rendering::hasUsage(transition.after, ResourceUsage::colorAttachment) &&
            rendering::hasUsage(transition.after, ResourceUsage::sampled);
        if (attachedAndSampled) {
            ++usageConflicts_;
            IPR_REPORT_MISUSE(
                kCategory,
                "operation ",
                transition.operation,
                " samples its own render attachment"
            );
        }
    }
}

void FrameEncoder::applyTransitions(VkCommandBuffer cmd, const ScheduledPass &pass, RenderPassMode passMode) {
    const rendering::FrameSchedule &schedule = frame_.schedule();
    std::vector<VkImageMemoryBarrier> barriers;
    barriers.reserve(pass.endTransition - pass.firstTransition);
    VkPipelineStageFlags srcStageMask = 0;
    VkPipelineStageFlags dstStageMask = 0;
    for (uint32_t entry = pass.firstTransition; entry < pass.endTransition; ++entry) {
        collectTransition(schedule.transitions[entry], pass.kind, passMode, barriers, srcStageMask, dstStageMask);
    }
    if (!barriers.empty()) {
        vkCmdPipelineBarrier(
            cmd,
            srcStageMask,
            dstStageMask,
            0,
            0,
            nullptr,
            0,
            nullptr,
            static_cast<uint32_t>(barriers.size()),
            barriers.data()
        );
    }
}

void FrameEncoder::collectTransition(
    const rendering::ResourceTransition &transition,
    FrameOperationKind passKind,
    RenderPassMode passMode,
    std::vector<VkImageMemoryBarrier> &barriers,
    VkPipelineStageFlags &srcStageMask,
    VkPipelineStageFlags &dstStageMask
) {
    const rendering::FrameSchedule &schedule = frame_.schedule();
    if (transition.resource >= schedule.resources.size()) {
        return;
    }
    Image *resource = image(schedule.resources[transition.resource].surface);
    if (!resource) {
        return;
    }
    Image &root = *resource->root();
    const ResourceUsage after = transition.after;

    if (rendering::hasUsage(after, ResourceUsage::present)) {
        collectImageLevelBarriers(
            root,
            0,
            1,
            VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
            0,
            true,
            barriers,
            srcStageMask,
            dstStageMask
        );
        return;
    }
    if (rendering::hasUsage(after, ResourceUsage::colorAttachment)) {
        const bool programmable = passMode != RenderPassMode::standard;
        collectImageLevelBarriers(
            root,
            0,
            1,
            programmable ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
            programmable
                ? (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
                : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            programmable
                ? (VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)
                : (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
            transition.preservesContents,
            barriers,
            srcStageMask,
            dstStageMask
        );
        return;
    }
    if (rendering::hasUsage(after, ResourceUsage::storageWrite)) {
        collectImageLevelBarriers(
            root,
            0,
            root.totalMipLevelCount(),
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            transition.preservesContents,
            barriers,
            srcStageMask,
            dstStageMask
        );
        return;
    }
    if (rendering::hasUsage(after, ResourceUsage::transferDestination)) {
        collectImageLevelBarriers(
            root,
            0,
            1,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            transition.preservesContents,
            barriers,
            srcStageMask,
            dstStageMask
        );
        return;
    }
    if (rendering::hasUsage(after, ResourceUsage::mipmapGeneration)) {
        // Per-mip transitions are emitted inside `MipmapGenerator::encode`.
        return;
    }
    if (rendering::hasUsage(after, ResourceUsage::transferSource)) {
        collectImageLevelBarriers(
            root,
            0,
            1,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_TRANSFER_READ_BIT,
            true,
            barriers,
            srcStageMask,
            dstStageMask
        );
        return;
    }
    if (rendering::hasUsage(after, ResourceUsage::sampled)) {
        // No Vulkan vertex shader samples textures; keep dstStage off VERTEX_SHADER_BIT so tile-based
        // GPUs can overlap geometry/binning of subsequent passes with preceding fragment work.
        VkPipelineStageFlags sampledStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        if (passKind == FrameOperationKind::compute) {
            sampledStage = VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        } else if (passKind != FrameOperationKind::draw) {
            sampledStage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        }
        collectImageLevelBarriers(
            root,
            0,
            root.totalMipLevelCount(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            sampledStage,
            VK_ACCESS_SHADER_READ_BIT,
            true,
            barriers,
            srcStageMask,
            dstStageMask
        );
    }
}

void FrameEncoder::applyTransition(
    VkCommandBuffer cmd,
    const rendering::ResourceTransition &transition,
    FrameOperationKind passKind
) {
    std::vector<VkImageMemoryBarrier> barriers;
    VkPipelineStageFlags srcStageMask = 0;
    VkPipelineStageFlags dstStageMask = 0;
    collectTransition(transition, passKind, RenderPassMode::standard, barriers, srcStageMask, dstStageMask);
    if (!barriers.empty()) {
        vkCmdPipelineBarrier(
            cmd,
            srcStageMask,
            dstStageMask,
            0,
            0,
            nullptr,
            0,
            nullptr,
            static_cast<uint32_t>(barriers.size()),
            barriers.data()
        );
    }
}

bool FrameEncoder::outputPreservesContents(
    const ScheduledPass &pass,
    const rendering::SurfaceRef &output
) const {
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

    VkCommandBuffer cmd = commandBuffer();
    if (cmd == VK_NULL_HANDLE) {
        ++failedOperations_;
        return;
    }

    RenderPassMode passMode = RenderPassMode::standard;
    if (pass.kind == FrameOperationKind::draw) {
        for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
            if (bodies_[index].passMode == RenderPassMode::cornerMaskAttachment) {
                passMode = RenderPassMode::cornerMaskAttachment;
                break;
            }
            if (bodies_[index].passMode == RenderPassMode::programmableBlend) {
                passMode = RenderPassMode::programmableBlend;
            }
        }
    }

    applyTransitions(cmd, pass, passMode);

    AuditRecord audit;
    AuditRecord *auditPtr = auditsDeclarations_ ? &audit : nullptr;

    switch (pass.kind) {
        case FrameOperationKind::draw:
            if (auditsDeclarations_) {
                for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                    auditDrawSteps(index, bodies_[index]);
                }
            }
            encodeDraw(pass, passMode, auditPtr);
            break;
        case FrameOperationKind::blit:
            for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                encodeBlit(index, auditPtr);
                if (bodies_[index].blit) {
                    bodies_[index].blit(cmd, auditPtr);
                }
            }
            break;
        case FrameOperationKind::compute:
            for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
                for (const ComputeDispatch &dispatch : bodies_[index].dispatches) {
                    dispatch(cmd, auditPtr);
                }
            }
            break;
        case FrameOperationKind::accessRecord:
            break;
    }

    if (auditsDeclarations_) {
        auditDeclarations(pass, audit);
        auditTransitions(pass, audit);
    }

    ++encodedPasses_;
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        bodies_[index] = OperationBody{};
    }
}

void FrameEncoder::encodeDraw(const ScheduledPass &pass, RenderPassMode passMode, AuditRecord *audit) {
    const FrameOperation &operation = frame_.operation(pass.firstOperation);
    Image *output = image(operation.output);
    const VkImageView view = output ? output->mipView(0) : VK_NULL_HANDLE;
    if (view == VK_NULL_HANDLE) {
        ++failedOperations_;
        IPR_REPORT_ERROR(
            kCategory,
            "draw operation ",
            pass.firstOperation,
            " has no output image view; its draws were not encoded"
        );
        return;
    }

    if (audit) {
        audit->writes.push_back(output->root());
    }

    const bool loads = operation.load == rendering::LoadAction::load &&
        outputPreservesContents(pass, operation.output);
    VkAttachmentLoadOp loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    if (loads) {
        loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    } else if (operation.load == rendering::LoadAction::clear) {
        loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    }
    const VkAttachmentStoreOp storeOp = operation.store == rendering::StoreAction::store
        ? VK_ATTACHMENT_STORE_OP_STORE
        : VK_ATTACHMENT_STORE_OP_DONT_CARE;

    VkRenderPass vkPass = renderPass(output->format(), loadOp, storeOp, passMode);
    VkRenderPass compatPass = compatibleRenderPass(output->format(), passMode);
    if (vkPass == VK_NULL_HANDLE || compatPass == VK_NULL_HANDLE) {
        ++failedOperations_;
        return;
    }

    std::shared_ptr<Image> auxiliary;
    if (passMode == RenderPassMode::cornerMaskAttachment) {
        auxiliary = auxiliaryAttachment(output->width(), output->height(), output->format());
        if (!auxiliary) {
            ++failedOperations_;
            return;
        }
    }

    VkFramebuffer framebuffer = output->framebuffer(compatPass, 0, auxiliary);
    if (framebuffer == VK_NULL_HANDLE) {
        ++failedOperations_;
        return;
    }

    const uint32_t targetWidth = operation.outputWidth ? operation.outputWidth : output->width();
    const uint32_t targetHeight = operation.outputHeight ? operation.outputHeight : output->height();
    const VkClearValue clearValues[2] = {clearColorValue(operation.clearColor), {}};

    uint32_t renderAreaWidth = output->width();
    uint32_t renderAreaHeight = output->height();
    bool restrictArea = loadOp != VK_ATTACHMENT_LOAD_OP_CLEAR;
    uint32_t areaMargin = 1;
    uint32_t explicitClearWidth = 0;
    uint32_t explicitClearHeight = 0;
    bool allExplicitClearSize = pass.firstOperation < pass.endOperation;
    if (!restrictArea) {
        restrictArea = true;
        for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
            if (!bodies_[index].restrictsClearArea) {
                restrictArea = false;
                break;
            }
            areaMargin = std::max(areaMargin, bodies_[index].clearAreaMargin);
            if (bodies_[index].clearAreaWidth > 0 && bodies_[index].clearAreaHeight > 0) {
                explicitClearWidth = std::max(explicitClearWidth, bodies_[index].clearAreaWidth);
                explicitClearHeight = std::max(explicitClearHeight, bodies_[index].clearAreaHeight);
            } else {
                allExplicitClearSize = false;
            }
        }
    } else {
        for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
            areaMargin = std::max(areaMargin, bodies_[index].clearAreaMargin);
            if (bodies_[index].clearAreaWidth > 0 && bodies_[index].clearAreaHeight > 0) {
                explicitClearWidth = std::max(explicitClearWidth, bodies_[index].clearAreaWidth);
                explicitClearHeight = std::max(explicitClearHeight, bodies_[index].clearAreaHeight);
            } else {
                allExplicitClearSize = false;
            }
        }
    }
    if (restrictArea) {
        uint32_t validWidth = 0;
        uint32_t validHeight = 0;
        if (allExplicitClearSize) {
            validWidth = explicitClearWidth;
            validHeight = explicitClearHeight;
        } else {
            const auto &desc = operation.output->description();
            validWidth = desc.requestedWidth ? static_cast<uint32_t>(desc.requestedWidth) : output->width();
            validHeight = desc.requestedHeight ? static_cast<uint32_t>(desc.requestedHeight) : output->height();
            if (operation.outputWidth && operation.outputWidth < validWidth) {
                validWidth = operation.outputWidth;
            }
            if (operation.outputHeight && operation.outputHeight < validHeight) {
                validHeight = operation.outputHeight;
            }
            if (explicitClearWidth > validWidth) {
                validWidth = explicitClearWidth;
            }
            if (explicitClearHeight > validHeight) {
                validHeight = explicitClearHeight;
            }
        }
        if (validWidth > 0 && validHeight > 0) {
            // Align render areas to 16-pixel tile boundaries to avoid loading/clearing/storing
            // unused pooled padding tiles on tile-based GPUs without triggering partial-tile RMW.
            renderAreaWidth = std::min(output->width(), ((validWidth + areaMargin) + 15u) & ~15u);
            renderAreaHeight = std::min(output->height(), ((validHeight + areaMargin) + 15u) & ~15u);
        }
    }

    VkCommandBuffer cmd = commandBuffer();
    const bool programmable = passMode != RenderPassMode::standard;
    const VkImageLayout expectedLayout = programmable
        ? VK_IMAGE_LAYOUT_GENERAL
        : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (output->root()->mipState(0).layout != expectedLayout) {
        std::vector<VkImageMemoryBarrier> layoutBarriers;
        VkPipelineStageFlags srcStage = 0;
        VkPipelineStageFlags dstStage = 0;
        collectImageLevelBarriers(
            *output->root(),
            0,
            1,
            expectedLayout,
            programmable
                ? (VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT)
                : VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            programmable
                ? (VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                   VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)
                : (VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT),
            loads,
            layoutBarriers,
            srcStage,
            dstStage
        );
        if (!layoutBarriers.empty()) {
            vkCmdPipelineBarrier(
                cmd,
                srcStage,
                dstStage,
                0,
                0,
                nullptr,
                0,
                nullptr,
                static_cast<uint32_t>(layoutBarriers.size()),
                layoutBarriers.data()
            );
        }
    }

    if (auxiliary) {
        transitionImageLevels(
            cmd,
            *auxiliary,
            0,
            1,
            VK_IMAGE_LAYOUT_GENERAL,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            false
        );
    }

    VkRenderPassBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    beginInfo.renderPass = vkPass;
    beginInfo.framebuffer = framebuffer;
    beginInfo.renderArea.offset = {0, 0};
    beginInfo.renderArea.extent = {renderAreaWidth, renderAreaHeight};
    if (loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) {
        beginInfo.clearValueCount = passMode == RenderPassMode::cornerMaskAttachment ? 2u : 1u;
        beginInfo.pClearValues = clearValues;
    }

    vkCmdBeginRenderPass(cmd, &beginInfo, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{
        0.0f,
        0.0f,
        static_cast<float>(targetWidth),
        static_cast<float>(targetHeight),
        0.0f,
        1.0f
    };
    VkRect2D scissor{{0, 0}, {targetWidth, targetHeight}};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    const DrawTarget target{
        output,
        output->format(),
        vkPass,
        targetWidth,
        targetHeight,
        passMode,
        programmable ? view : VK_NULL_HANDLE,
        auxiliary ? auxiliary->mipView(0) : VK_NULL_HANDLE,
    };
    for (size_t index = pass.firstOperation; index < pass.endOperation; ++index) {
        for (const RenderDraw &draw : bodies_[index].draws) {
            draw(cmd, target, audit);
        }
    }

    vkCmdEndRenderPass(cmd);
    if (auxiliary) {
        auxiliary->setMipState(
            0,
            {
                VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
            }
        );
    }
    if (programmable) {
        output->root()->setMipState(
            0,
            {
                VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_INPUT_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
            }
        );
    } else {
        output->root()->setMipState(
            0,
            {
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
            }
        );
    }
}

void FrameEncoder::encodeBlit(size_t index, AuditRecord *audit) {
    VkCommandBuffer cmd = commandBuffer();
    for (const rendering::BlitStep &step : frame_.operation(index).blitSteps) {
        if (!rendering::isValidBlitStep(step)) {
            if (!auditsDeclarations_) {
                ++invalidBlitSteps_;
            }
            IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " has an invalid step; it was not encoded");
            continue;
        }
        Image *destination = image(step.destination);
        switch (step.kind) {
            case rendering::BlitStepKind::copy: {
                Image *source = image(step.source);
                if (!source || !destination || source->format() != destination->format()) {
                    ++invalidBlitSteps_;
                    IPR_REPORT_MISUSE(kCategory, "blit operation ", index, " copies between incompatible formats");
                    continue;
                }
                const bool overwritesWholeDestination =
                    step.destinationX == 0 && step.destinationY == 0 &&
                    step.width == destination->width() && step.height == destination->height();
                std::vector<VkImageMemoryBarrier> copyBarriers;
                copyBarriers.reserve(2);
                VkPipelineStageFlags copySrcStage = 0;
                VkPipelineStageFlags copyDstStage = 0;
                collectImageLevelBarriers(
                    *source->root(),
                    0,
                    1,
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_READ_BIT,
                    true,
                    copyBarriers,
                    copySrcStage,
                    copyDstStage
                );
                collectImageLevelBarriers(
                    *destination->root(),
                    0,
                    1,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_ACCESS_TRANSFER_WRITE_BIT,
                    !overwritesWholeDestination,
                    copyBarriers,
                    copySrcStage,
                    copyDstStage
                );
                if (!copyBarriers.empty()) {
                    vkCmdPipelineBarrier(
                        cmd,
                        copySrcStage,
                        copyDstStage,
                        0,
                        0,
                        nullptr,
                        0,
                        nullptr,
                        static_cast<uint32_t>(copyBarriers.size()),
                        copyBarriers.data()
                    );
                }
                if (audit) {
                    audit->reads.push_back(source->root());
                    audit->writes.push_back(destination->root());
                }
                VkImageCopy copyRegion{};
                copyRegion.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                copyRegion.srcSubresource.mipLevel = 0;
                copyRegion.srcSubresource.baseArrayLayer = 0;
                copyRegion.srcSubresource.layerCount = 1;
                copyRegion.srcOffset = {static_cast<int32_t>(step.sourceX), static_cast<int32_t>(step.sourceY), 0};
                copyRegion.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
                copyRegion.dstSubresource.mipLevel = 0;
                copyRegion.dstSubresource.baseArrayLayer = 0;
                copyRegion.dstSubresource.layerCount = 1;
                copyRegion.dstOffset = {static_cast<int32_t>(step.destinationX), static_cast<int32_t>(step.destinationY), 0};
                copyRegion.extent = {step.width, step.height, 1};
                vkCmdCopyImage(
                    cmd,
                    source->image(),
                    VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    destination->image(),
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    1,
                    &copyRegion
                );
                blitPixels_ += uint64_t(step.width) * uint64_t(step.height);
                break;
            }
            case rendering::BlitStepKind::generateMipmaps:
                if (!destination) {
                    ++failedOperations_;
                    break;
                }
                if (audit) {
                    audit->reads.push_back(destination->root());
                    audit->writes.push_back(destination->root());
                }
                if (!mipmaps_.encode(cmd, descriptors_, *destination)) {
                    ++failedOperations_;
                    IPR_REPORT_ERROR(
                        kCategory,
                        "could not generate mipmaps for ",
                        destination->width(),
                        " x ",
                        destination->height(),
                        " image of format ",
                        static_cast<int>(destination->format())
                    );
                }
                break;
        }
    }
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

void FrameEncoder::auditDeclarations(const ScheduledPass &pass, const AuditRecord &audit) {
    const size_t index = pass.firstOperation;
    const FrameOperation &operation = frame_.operation(index);
    auditedOperations_ += pass.endOperation - pass.firstOperation;

    const auto declaresIn = [](const rendering::SurfaceList &list, const void *object) {
        for (size_t entry = 0; entry < list.size(); ++entry) {
            if (list[entry] && list[entry]->resourceIdentity() == object) {
                return true;
            }
        }
        return false;
    };
    const auto declares = [&](bool reads, const void *object) {
        for (size_t member = pass.firstOperation; member < pass.endOperation; ++member) {
            const FrameOperation &declared = frame_.operation(member);
            if ((reads && declaresIn(declared.reads, object)) || declaresIn(declared.writes, object)) {
                return true;
            }
        }
        return false;
    };
    const void *output = operation.output ? operation.output->resourceIdentity() : nullptr;
    const auto report = [&](const void *object, const char *access) {
        ++undeclaredAccesses_;
        const auto *img = static_cast<const Image *>(object);
        IPR_REPORT_MISUSE(
            kCategory,
            "operation ",
            index,
            " (",
            description(operation.reason),
            ", layer ",
            operation.owner,
            ") ",
            access,
            " an image it did not declare: ",
            img ? img->width() : 0,
            " x ",
            img ? img->height() : 0
        );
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

void FrameEncoder::auditTransitions(const ScheduledPass &pass, const AuditRecord &audit) {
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
            IPR_REPORT_MISUSE(kCategory, "pass of operation ", pass.firstOperation, " read an image without a transition");
        }
    }
    for (const void *object : audit.writes) {
        ++auditedAccesses_;
        if (!covered(object, true)) {
            ++uncoveredAccesses_;
            IPR_REPORT_MISUSE(kCategory, "pass of operation ", pass.firstOperation, " wrote an image without a writing transition");
        }
    }
}

} // namespace ipr::vulkan
