//
//  Created by ktiays on 2026/9/29.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include <os/log.h>
#include <os/signpost.h>

#include <cstdint>

namespace ipr::metal {

/// The log the renderer emits its signposts to: `Encode Frame` on the thread that renders, `Apply
/// Commit` on a render thread, and `GPU Frame` from a command buffer's commit to its completion. It
/// is in the Points of Interest category, so a Time Profiler, System Trace or Metal System Trace
/// recording shows these intervals next to its samples and GPU tracks. While no tool records the
/// log, a signpost costs one enabled check.
inline os_log_t signpostLog() {
    static os_log_t log = os_log_create("me.ktiays.IPR", OS_LOG_CATEGORY_POINTS_OF_INTEREST);
    return log;
}

/// Spans one `renderFrame` call. Renderers on different threads can encode at the same time, so
/// each interval has its own identifier. The end carries the submission the frame committed, or
/// zero when it submitted nothing.
class EncodeFrameInterval {
public:
    EncodeFrameInterval() : identifier_(os_signpost_id_generate(signpostLog())) {
        os_signpost_interval_begin(signpostLog(), identifier_, "Encode Frame");
    }

    ~EncodeFrameInterval() {
        os_signpost_interval_end(
            signpostLog(), identifier_, "Encode Frame", "submission=%llu", (unsigned long long)submission_
        );
    }

    EncodeFrameInterval(const EncodeFrameInterval &) = delete;
    EncodeFrameInterval &operator=(const EncodeFrameInterval &) = delete;

    void setSubmission(uint64_t submission) {
        submission_ = submission;
    }

private:
    os_signpost_id_t identifier_;
    uint64_t submission_ = 0;
};

} // namespace ipr::metal
