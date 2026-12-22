//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameSubmissionStorage.h"
#import <Metal/Metal.h>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ipr::metal {

class FrameSubmissionQueue;

/// The record of a frame between its creation and the commit of its command buffer. Destroying
/// the handle without `commit` cancels the record, so an uncommitted buffer never occupies an
/// in-flight slot.
class PendingSubmission {
public:
    PendingSubmission(std::shared_ptr<FrameSubmissionQueue> queue, uint64_t submission, id<MTLCommandBuffer> commandBuffer);
    PendingSubmission(PendingSubmission &&other) noexcept;
    PendingSubmission &operator=(PendingSubmission &&other) noexcept;
    PendingSubmission(const PendingSubmission &) = delete;
    PendingSubmission &operator=(const PendingSubmission &) = delete;
    ~PendingSubmission();

    /// Commits the command buffer and hands the record to completion tracking.
    void commit();

    uint64_t submission() const { return submission_; }
    bool committed() const { return committed_; }

private:
    std::shared_ptr<FrameSubmissionQueue> queue_;
    uint64_t submission_ = 0;
    id<MTLCommandBuffer> commandBuffer_ = nil;
    bool committed_ = false;
};

/// Tracks committed command buffers until the renderer processes their completion. Metal
/// completion callbacks only record their outcome here and invoke the completion handler; the
/// renderer's state is touched only by the thread that renders.
class FrameSubmissionQueue : public std::enable_shared_from_this<FrameSubmissionQueue> {
public:
    FrameSubmissionQueue() = default;
    FrameSubmissionQueue(const FrameSubmissionQueue &) = delete;
    FrameSubmissionQueue &operator=(const FrameSubmissionQueue &) = delete;

    /// Creates the record and installs the completion callback; the caller commits through the
    /// returned handle.
    PendingSubmission beginSubmission(id<MTLCommandBuffer> commandBuffer);

    /// Removes and returns the records whose GPU execution has finished.
    std::vector<rendering::FrameSubmissionRecord> takeCompleted();

    /// Frames whose GPU completion has not been recorded: the occupied in-flight slots. A slot
    /// frees in the completion callback, before the renderer processes the record.
    size_t inFlightCount() const;

    /// Records not yet taken, including completed ones awaiting processing.
    size_t recordCount() const;

    /// Invoked from a completion callback, on an arbitrary thread, after the outcome is recorded.
    /// The handler is copied under the queue's lock and invoked outside it.
    void setCompletionHandler(std::function<void()> handler);

    /// Blocks until every committed command buffer has completed. Never called by the renderer's
    /// destructor; tests and synchronous hosts call it explicitly.
    void waitForOutstandingFrames();

    /// Records an outcome directly, for tests that simulate completion without a command buffer.
    void recordCompletion(uint64_t submission, bool succeeded, double completedAt, double gpuStart, double gpuEnd);

private:
    friend class PendingSubmission;

    struct Buffer {
        id<MTLCommandBuffer> commandBuffer;
        bool committed;
    };

    void commit(uint64_t submission, id<MTLCommandBuffer> commandBuffer);
    void cancel(uint64_t submission);
    void completed(uint64_t submission, id<MTLCommandBuffer> commandBuffer);

    rendering::FrameSubmissionStorage storage_;
    mutable std::mutex mutex_;
    std::unordered_map<uint64_t, Buffer> buffers_;
    std::function<void()> completionHandler_;
};

} // namespace ipr::metal
