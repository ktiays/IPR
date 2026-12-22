//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Metal/LayerRenderer.h"
#include "Rendering/SceneCommit.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace ipr::metal {

/// Renders on a thread of its own from the commits the owning thread posts. The owning thread keeps the model, lays it out and
/// builds commits; the render thread alone owns the renderer, its render tree, the scene
/// snapshot, the execution objects, the texture pool, the atlases, the caches and drawable
/// acquisition, and never reads the model. Every method runs on the owning thread; the tasks
/// given to `perform` run on the render thread.
class RenderThread {
public:
    /// Starts the thread, which creates a `ThreadingMode::RenderThread` renderer on `device` and
    /// runs `configure` with it before any frame: set the output and the metrics handler there.
    /// The thread owns the frame completion and redraw handlers. Returns once the renderer exists.
    RenderThread(id<MTLDevice> device, std::function<void(LayerRenderer &)> configure);
    /// Posts stop and waits for the render thread to finish the frame it is encoding, drain the
    /// frames in flight and destroy the renderer and everything it owns.
    ~RenderThread();
    RenderThread(const RenderThread &) = delete;
    RenderThread &operator=(const RenderThread &) = delete;

    /// The model root whose tree the commits carry. A new root commits the whole model.
    void setLayer(std::shared_ptr<Layer> layer);
    const std::shared_ptr<Layer> &layer() const { return layer_; }
    /// Whether the model reported a change since the last commit.
    bool needsCommit() const { return needsCommit_; }
    /// Invoked on the owning thread by the first model change after a commit, so the host
    /// schedules the update that commits it.
    void setCommitRequestHandler(std::function<void()> handler) { commitRequested_ = std::move(handler); }
    /// Builds the commit that brings the render tree up to the model and posts it, merged into
    /// any commit the render thread has not taken yet. Never waits for the render thread. Returns
    /// the version of the commit it built, or zero when the model had not changed; a merged commit
    /// carries the version of the newer one.
    uint64_t commitIfNeeded();
    /// Runs `task` with the renderer on the render thread, before its next frame and after the
    /// tasks posted earlier.
    void perform(std::function<void(LayerRenderer &)> task);
    /// Asks the render thread to try its pending frame again: a drawable became available.
    void wake();
    /// A closure that calls `wake` from any thread and does nothing once the render thread is
    /// gone, for outputs that acquire drawables asynchronously.
    std::function<void()> waker() const;
    /// While suspended the render thread applies commits, runs tasks and completes frames but
    /// encodes none: a hidden or backgrounded host. It draws a frame when suspension ends, since
    /// the output may have dropped what it was showing.
    void setSuspended(bool suspended);
    /// Invoked on the render thread after it posted something for `processNotifications`; the
    /// host hops to the owning thread and calls it.
    void setNotificationHandler(std::function<void()> handler);
    /// Delivers what the render thread posted: the preparation states it found, into the model.
    void processNotifications();

    /// Blocks until the render thread has taken every posted commit and task, drawn what it
    /// could and completed its frames in flight. Tests only.
    void waitUntilIdle();
    /// The version of the last commit the render thread applied. Any thread; on the render thread
    /// during a frame (an output's `render` or `schedulePresentation`) it is the version drawn.
    uint64_t appliedCommitVersion() const;
    /// Frames the render thread encoded and committed.
    uint64_t renderedFrames() const;
    /// Commits merged into one the render thread had not taken yet.
    uint64_t mergedCommits() const { return mergedCommits_; }

private:
    struct State {
        std::mutex mutex;
        std::condition_variable condition;
        std::shared_ptr<const rendering::SceneCommit> mailbox;
        std::vector<std::function<void(LayerRenderer &)>> tasks;
        std::vector<rendering::PreparationReport> reports;
        std::vector<std::function<void()>> lumaNotifications;
        std::function<void()> notificationHandler;
        std::shared_ptr<void> outputIdentity;
        bool started = false;
        bool stopping = false;
        bool finished = false;
        bool woken = false;
        bool waiting = false;
        bool suspended = false;
        // Suspension ended: the output may have discarded frames, so the next frame is drawn.
        bool resumed = false;
        size_t inFlight = 0;
        std::atomic<uint64_t> appliedVersion{0};
        std::atomic<uint64_t> renderedFrames{0};

        void wake();
    };

    static void run(std::shared_ptr<State> state, id<MTLDevice> device, std::function<void(LayerRenderer &)> configure);

    std::shared_ptr<State> state_ = std::make_shared<State>();
    std::thread thread_;
    std::shared_ptr<Layer> layer_;
    rendering::SceneCommitBuilder builder_;
    bool needsCommit_ = false;
    std::function<void()> commitRequested_;
    uint64_t mergedCommits_ = 0;
};

} // namespace ipr::metal
