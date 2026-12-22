//
//  Created by ktiays on 2026/11/8.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/FrameDescription.h"
#include "Diagnostics/Diagnostics.h"

namespace ipr::rendering {

void SurfaceList::append(SurfaceRef surface) {
    if (!surface) {
        return;
    }
    if (count_ < inline_.size()) {
        inline_[count_] = std::move(surface);
    } else {
        overflow_.push_back(std::move(surface));
    }
    ++count_;
}

bool SurfaceList::contains(const Surface *surface) const {
    for (size_t index = 0; index < count_; ++index) {
        if ((*this)[index].get() == surface) {
            return true;
        }
    }
    return false;
}

BlitStep BlitStep::copy(
    SurfaceRef source,
    uint32_t sourceX,
    uint32_t sourceY,
    uint32_t width,
    uint32_t height,
    SurfaceRef destination,
    uint32_t destinationX,
    uint32_t destinationY
) {
    BlitStep step;
    step.kind = BlitStepKind::copy;
    step.source = std::move(source);
    step.sourceX = sourceX;
    step.sourceY = sourceY;
    step.width = width;
    step.height = height;
    step.destination = std::move(destination);
    step.destinationX = destinationX;
    step.destinationY = destinationY;
    return step;
}

BlitStep BlitStep::generateMipmaps(SurfaceRef surface) {
    BlitStep step;
    step.kind = BlitStepKind::generateMipmaps;
    step.destination = std::move(surface);
    return step;
}

namespace {

bool regionFits(const SurfaceRef &surface, uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    const SurfaceDescription &description = surface->description();
    return uint64_t(x) + width <= description.allocatedWidth && uint64_t(y) + height <= description.allocatedHeight;
}

} // namespace

bool isValidBlitStep(const BlitStep &step) {
    if (!step.destination) {
        return false;
    }
    switch (step.kind) {
        case BlitStepKind::copy:
            return step.source && step.width > 0 && step.height > 0 &&
                regionFits(step.source, step.sourceX, step.sourceY, step.width, step.height) &&
                regionFits(step.destination, step.destinationX, step.destinationY, step.width, step.height);
        case BlitStepKind::generateMipmaps:
            return step.destination->description().mipmapLevelCount > 1;
    }
    return false;
}

size_t FrameRecorder::append(FrameOperationKind kind, const void *commandStream, RenderPassReason reason, uint64_t owner) {
    FrameOperation &operation = description_.operations.emplace_back();
    operation.kind = kind;
    operation.reason = reason;
    operation.owner = owner;
    operation.commandStream = commandStream;
    operation.exclusive = kind != FrameOperationKind::draw;
    operation.ended = kind != FrameOperationKind::draw;
    return description_.operations.size() - 1;
}

std::pair<size_t, bool> FrameRecorder::joinComputeOperation(const void *commandStream, RenderPassReason reason, uint64_t owner) {
    const auto &operations = description_.operations;
    if (encoded_ < operations.size()) {
        const FrameOperation &last = operations.back();
        if (last.kind == FrameOperationKind::compute && last.commandStream == commandStream) {
            const size_t index = operations.size() - 1;
            if (openGroup_ != kNoGroup) {
                OperationGroup &group = description_.groups[openGroup_];
                if (index < group.firstOperation) {
                    group.firstOperation = index;
                    group.sharesFirstOperation = true;
                }
            }
            return {index, false};
        }
    }
    return {append(FrameOperationKind::compute, commandStream, reason, owner), true};
}

size_t FrameRecorder::appendBlit(const void *commandStream, RenderPassReason reason, uint64_t owner, std::vector<BlitStep> steps) {
    const size_t index = append(FrameOperationKind::blit, commandStream, reason, owner);
    FrameOperation &operation = description_.operations[index];
    for (const BlitStep &step : steps) {
        switch (step.kind) {
            case BlitStepKind::copy:
                operation.reads.append(step.source);
                operation.writes.append(step.destination);
                break;
            case BlitStepKind::generateMipmaps:
                operation.reads.append(step.destination);
                operation.writes.append(step.destination);
                break;
        }
    }
    operation.blitSteps = std::move(steps);
    return index;
}

void FrameRecorder::appendNativeDrawStep(size_t operation) {
    FrameOperation &target = description_.operations[operation];
    const uint32_t native = target.drawStepCount - target.compositeRunCount;
    description_.drawSteps.push_back({DrawStepKind::native, native, static_cast<uint32_t>(operation)});
    ++target.drawStepCount;
}

void FrameRecorder::appendCompositeRun(size_t operation, CompositeRun run) {
    FrameOperation &target = description_.operations[operation];
    description_.drawSteps.push_back(
        {DrawStepKind::composite, static_cast<uint32_t>(description_.compositeRuns.size()), static_cast<uint32_t>(operation)}
    );
    description_.compositeRuns.push_back(run);
    ++target.drawStepCount;
    ++target.compositeRunCount;
}

size_t FrameRecorder::beginGroup(OperationGroupKind kind, const void *model) {
    if (openGroup_ != kNoGroup) {
        return kNoGroup;
    }
    OperationGroup &group = description_.groups.emplace_back();
    group.kind = kind;
    group.model = model;
    group.firstOperation = description_.operations.size();
    group.endOperation = group.firstOperation;
    openGroup_ = description_.groups.size() - 1;
    return openGroup_;
}

void FrameRecorder::endGroup(size_t index) {
    if (index == kNoGroup) {
        return;
    }
    if (index >= description_.groups.size() || index != openGroup_) {
        IPR_REPORT_MISUSE("Renderer", "ending an operation group that is not open: ", index);
        return;
    }
    description_.groups[index].endOperation = description_.operations.size();
    openGroup_ = kNoGroup;
}

size_t FrameRecorder::encodableEnd() const {
    size_t end = encoded_;
    while (end < description_.operations.size() && description_.operations[end].ended) {
        ++end;
    }
    return end;
}

void FrameRecorder::markEncoded(size_t end) {
    if (end > encoded_ && end <= description_.operations.size()) {
        encoded_ = end;
    }
}

bool FrameRecorder::requireAllEncoded(const char *occasion) {
    if (encoded_ == description_.operations.size()) {
        return true;
    }
    const FrameOperation &open = description_.operations[encoded_];
    IPR_REPORT_ERROR("Renderer", "a render task was left open (", occasion, "): task ", encoded_, " of ",
        description_.operations.size(), ", reason ", ::ipr::description(open.reason), ", layer ", open.owner, "; ",
        pendingOperations(), " tasks were not encoded");
    failed_ = true;
    return false;
}

void FrameRecorder::restoreAttribution(const Attribution &previous) {
    if (attributionDepth_ == 0) {
        IPR_REPORT_MISUSE("Renderer", "an attribution was ended that was not begun");
        return;
    }
    --attributionDepth_;
    attribution_ = previous;
}

std::pair<size_t, size_t> FrameRecorder::scheduleEncodable() {
    const size_t first = scheduler_.schedule().passes.size();
    scheduler_.extend(description_, encodableEnd());
    return {first, scheduler_.schedule().passes.size()};
}

void FrameRecorder::discard() {
    // `clear` keeps the storage's capacity, so the next frame records without growing it.
    scheduler_.reset();
    description_.operations.clear();
    description_.groups.clear();
    description_.drawSteps.clear();
    description_.compositeRuns.clear();
    description_.compositeBatches.clear();
    openGroup_ = kNoGroup;
    encoded_ = 0;
    failed_ = false;
    ++generation_;
}

} // namespace ipr::rendering
