//
//  Created by ktiays on 2026/9/21.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Rendering/FrameMetrics.h"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace ipr::rendering {

/// One committed frame whose GPU execution the renderer has not processed yet.
struct FrameSubmissionRecord {
    uint64_t submission = 0;
    FrameStatus status = FrameStatus::submitted;
    double committedAt = 0;
    double completedAt = 0;
    double gpuStart = 0;
    double gpuEnd = 0;
    /// Set once the backend has observed GPU completion.
    bool completed = false;
};

/// Records of submitted frames, independent of native command buffers. A frame occupies an
/// in-flight slot from `beginSubmission` until its GPU completion is recorded (or it is
/// cancelled): the slot frees on the completing thread, without waiting for the rendering thread.
/// Its record stays until `takeCompleted` hands it to the renderer, which processes metrics and
/// failures on the rendering thread. `recordCompletion` may run on any thread; every other method
/// runs on the rendering thread.
class FrameSubmissionStorage {
public:
    /// Creates a record for a frame about to be committed and returns its submission number.
    uint64_t beginSubmission(double committedAt) {
        std::lock_guard<std::mutex> lock(mutex_);
        records_.push_back({++submissions_, FrameStatus::submitted, committedAt});
        return submissions_;
    }

    /// Removes the record of a frame whose command buffer was never committed.
    bool cancelSubmission(uint64_t submission) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto it = records_.begin(); it != records_.end(); ++it) {
            if (it->submission == submission) {
                records_.erase(it);
                return true;
            }
        }
        return false;
    }

    /// Records the GPU outcome of a submission. Unknown submissions are ignored, and the first
    /// recorded outcome stands.
    void recordCompletion(uint64_t submission, bool succeeded, double completedAt, double gpuStart, double gpuEnd) {
        std::lock_guard<std::mutex> lock(mutex_);
        for (auto &record : records_) {
            if (record.submission == submission) {
                if (record.completed) {
                    return;
                }
                record.status = succeeded ? FrameStatus::completed : FrameStatus::error;
                record.completedAt = completedAt;
                record.gpuStart = gpuStart;
                record.gpuEnd = gpuEnd;
                record.completed = true;
                return;
            }
        }
    }

    /// Removes and returns the records whose completion has been recorded, in submission order.
    std::vector<FrameSubmissionRecord> takeCompleted() {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<FrameSubmissionRecord> completed;
        for (auto it = records_.begin(); it != records_.end();) {
            if (it->completed) {
                completed.push_back(*it);
                it = records_.erase(it);
            } else {
                ++it;
            }
        }
        return completed;
    }

    /// Frames whose GPU completion has not been recorded: the occupied in-flight slots.
    size_t inFlightCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return static_cast<size_t>(
            std::count_if(records_.begin(), records_.end(), [](const auto &record) { return !record.completed; })
        );
    }

    /// Records not yet taken, including completed ones awaiting processing.
    size_t recordCount() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return records_.size();
    }

    /// Submission numbers of the records not yet taken, in submission order.
    std::vector<uint64_t> inFlightSubmissions() const {
        std::lock_guard<std::mutex> lock(mutex_);
        std::vector<uint64_t> result;
        result.reserve(records_.size());
        for (const auto &record : records_) {
            result.push_back(record.submission);
        }
        return result;
    }

    uint64_t submissions() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return submissions_;
    }

private:
    mutable std::mutex mutex_;
    std::deque<FrameSubmissionRecord> records_;
    uint64_t submissions_ = 0;
};

} // namespace ipr::rendering
