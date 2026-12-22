//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/Submission/FrameSubmissionQueue.h"
#include "Diagnostics/Diagnostics.h"
#include "Metal/Signposts.h"
#import <QuartzCore/QuartzCore.h>

#include <atomic>

namespace ipr::metal {

namespace {

// Metal passes a completed handler to its completion thread through a path Thread Sanitizer does
// not observe; this release and acquire pair publishes the handler's captured state explicitly.
std::atomic<uint64_t> completedHandlerHandoff{0};

} // namespace

// MARK: - PendingSubmission

PendingSubmission::PendingSubmission(std::shared_ptr<FrameSubmissionQueue> queue, uint64_t submission, id<MTLCommandBuffer> commandBuffer)
    : queue_(std::move(queue)), submission_(submission), commandBuffer_(commandBuffer) {}

PendingSubmission::PendingSubmission(PendingSubmission &&other) noexcept
    : queue_(std::move(other.queue_)), submission_(other.submission_), commandBuffer_(other.commandBuffer_), committed_(other.committed_) {
    other.queue_ = nullptr;
    other.commandBuffer_ = nil;
    other.committed_ = true;
}

PendingSubmission &PendingSubmission::operator=(PendingSubmission &&other) noexcept {
    if (this != &other) {
        if (queue_ && !committed_) {
            queue_->cancel(submission_);
        }
        queue_ = std::move(other.queue_);
        submission_ = other.submission_;
        commandBuffer_ = other.commandBuffer_;
        committed_ = other.committed_;
        other.queue_ = nullptr;
        other.commandBuffer_ = nil;
        other.committed_ = true;
    }
    return *this;
}

PendingSubmission::~PendingSubmission() {
    if (queue_ && !committed_) {
        queue_->cancel(submission_);
    }
}

void PendingSubmission::commit() {
    if (committed_ || !queue_) {
        return;
    }
    queue_->commit(submission_, commandBuffer_);
    committed_ = true;
}

// MARK: - FrameSubmissionQueue

PendingSubmission FrameSubmissionQueue::beginSubmission(id<MTLCommandBuffer> commandBuffer) {
    const uint64_t submission = storage_.beginSubmission(CACurrentMediaTime());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        buffers_[submission] = {commandBuffer, false};
    }
    std::weak_ptr<FrameSubmissionQueue> weak = weak_from_this();
    [commandBuffer addCompletedHandler:^(id<MTLCommandBuffer> completedBuffer) {
        completedHandlerHandoff.load(std::memory_order_acquire);
        if (const auto queue = weak.lock()) {
            queue->completed(submission, completedBuffer);
        }
    }];
    completedHandlerHandoff.fetch_add(1, std::memory_order_release);
    return PendingSubmission(shared_from_this(), submission, commandBuffer);
}

void FrameSubmissionQueue::commit(uint64_t submission, id<MTLCommandBuffer> commandBuffer) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto found = buffers_.find(submission);
        if (found != buffers_.end()) {
            found->second.committed = true;
        }
    }
    // Ends in `completed`: the interval covers queueing, GPU execution and the completion handoff.
    os_signpost_interval_begin(
        signpostLog(),
        os_signpost_id_make_with_pointer(signpostLog(), (__bridge const void *)commandBuffer),
        "GPU Frame",
        "submission=%llu",
        (unsigned long long)submission
    );
    [commandBuffer commit];
}

void FrameSubmissionQueue::cancel(uint64_t submission) {
    storage_.cancelSubmission(submission);
    std::lock_guard<std::mutex> lock(mutex_);
    buffers_.erase(submission);
}

void FrameSubmissionQueue::completed(uint64_t submission, id<MTLCommandBuffer> commandBuffer) {
    const bool succeeded = commandBuffer.status == MTLCommandBufferStatusCompleted;
    os_signpost_interval_end(
        signpostLog(),
        os_signpost_id_make_with_pointer(signpostLog(), (__bridge const void *)commandBuffer),
        "GPU Frame",
        "submission=%llu gpuMs=%.3f succeeded=%d",
        (unsigned long long)submission,
        (commandBuffer.GPUEndTime - commandBuffer.GPUStartTime) * 1000,
        succeeded ? 1 : 0
    );
    storage_.recordCompletion(submission, succeeded, CACurrentMediaTime(), commandBuffer.GPUStartTime, commandBuffer.GPUEndTime);
    std::function<void()> handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        buffers_.erase(submission);
        handler = completionHandler_;
    }
    if (handler) {
        handler();
    }
}

void FrameSubmissionQueue::recordCompletion(uint64_t submission, bool succeeded, double completedAt, double gpuStart, double gpuEnd) {
    storage_.recordCompletion(submission, succeeded, completedAt, gpuStart, gpuEnd);
    std::function<void()> handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        buffers_.erase(submission);
        handler = completionHandler_;
    }
    if (handler) {
        handler();
    }
}

std::vector<rendering::FrameSubmissionRecord> FrameSubmissionQueue::takeCompleted() {
    return storage_.takeCompleted();
}

size_t FrameSubmissionQueue::inFlightCount() const {
    return storage_.inFlightCount();
}

size_t FrameSubmissionQueue::recordCount() const {
    return storage_.recordCount();
}

void FrameSubmissionQueue::setCompletionHandler(std::function<void()> handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    completionHandler_ = std::move(handler);
}

void FrameSubmissionQueue::waitForOutstandingFrames() {
    std::vector<id<MTLCommandBuffer>> committed;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto &[submission, buffer] : buffers_) {
            if (buffer.committed) {
                committed.push_back(buffer.commandBuffer);
            }
        }
    }
    for (id<MTLCommandBuffer> commandBuffer : committed) {
        [commandBuffer waitUntilCompleted];
    }
}

} // namespace ipr::metal
