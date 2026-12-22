//
//  Created by ktiays on 2026/9/27.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Metal/RenderThread.h"
#include "Diagnostics/Diagnostics.h"
#include "Metal/Contents/ContentRegistry.h"
#include "Metal/Filters/FilterRegistry.h"
#include "Metal/FrozenInput.h"
#include "Metal/Signposts.h"

#include <pthread.h>
#include <string>
#include <utility>

namespace ipr::metal {

namespace {

thread_local bool frozenInputRequired = false;
std::atomic<int> liveRenderThreads{0};

} // namespace

bool requiresFrozenInput() {
    return frozenInputRequired;
}

void setRequiresFrozenInput(bool required) {
    frozenInputRequired = required;
}

void checkFactoryRegistration(bool frozenInput, const char *registry) {
    if (frozenInput || liveRenderThreads.load() == 0) {
        return;
    }
    IPR_REPORT_MISUSE(
        "RenderThread",
        "a ",
        registry,
        " factory without frozen-input support was registered while a render thread exists; "
        "the objects it executes are not drawn there"
    );
    (void)registry;
}

bool registeredFactoriesAcceptFrozenInput() {
    return registeredFilterPassFactoriesAcceptFrozenInput() && registeredContentRasterizerFactoriesAcceptFrozenInput();
}

void RenderThread::State::wake() {
    {
        std::lock_guard lock(mutex);
        woken = true;
    }
    condition.notify_all();
}

RenderThread::RenderThread(id<MTLDevice> device, std::function<void(LayerRenderer &)> configure) {
    ++liveRenderThreads;
    // Commits for a render thread share no model object with it.
    builder_.setSharesModelObjects(false);
    thread_ = std::thread(run, state_, device, std::move(configure));
    std::unique_lock lock(state_->mutex);
    state_->condition.wait(lock, [this] { return state_->started; });
}

RenderThread::~RenderThread() {
    if (layer_) {
        layer_->removeRenderingObserver(this);
    }
    {
        std::lock_guard lock(state_->mutex);
        state_->stopping = true;
        state_->notificationHandler = nullptr;
    }
    state_->condition.notify_all();
    thread_.join();
    --liveRenderThreads;
}

void RenderThread::setLayer(std::shared_ptr<Layer> layer) {
    if (layer_ == layer) {
        return;
    }
    if (layer_) {
        layer_->removeRenderingObserver(this);
    }
    layer_ = std::move(layer);
    builder_.reset();
    if (layer_) {
        layer_->addRenderingObserver(this, [this](Layer &, LayerChange) {
            if (needsCommit_) {
                return;
            }
            needsCommit_ = true;
            if (const auto handler = commitRequested_) {
                handler();
            }
        });
    }
    needsCommit_ = true;
    if (const auto handler = commitRequested_) {
        handler();
    }
}

uint64_t RenderThread::commitIfNeeded() {
    if (!needsCommit_) {
        return 0;
    }
    needsCommit_ = false;
    auto commit = builder_.build(layer_);
    const uint64_t version = commit->version;
    // An output belongs to the first renderer that draws it; the model is bound here, on the
    // thread that owns it.
    std::shared_ptr<void> identity;
    {
        std::lock_guard lock(state_->mutex);
        identity = state_->outputIdentity;
    }
    for (const auto &value : builder_.newOutputs()) {
        const auto output = value.lock();
        if (output && !output->bindRenderer(identity)) {
            commit->refusedOutputs.push_back(output->renderID());
        }
    }
    std::shared_ptr<const rendering::SceneCommit> unconsumed;
    {
        std::lock_guard lock(state_->mutex);
        unconsumed = std::move(state_->mailbox);
    }
    std::shared_ptr<const rendering::SceneCommit> posted = std::move(commit);
    if (unconsumed) {
        // Merged outside the lock: while the mailbox is empty the render thread has nothing to take.
        posted = std::make_shared<const rendering::SceneCommit>(rendering::mergedCommit(*unconsumed, *posted));
        ++mergedCommits_;
    }
    {
        std::lock_guard lock(state_->mutex);
        state_->mailbox = std::move(posted);
    }
    state_->condition.notify_all();
    return version;
}

void RenderThread::perform(std::function<void(LayerRenderer &)> task) {
    {
        std::lock_guard lock(state_->mutex);
        state_->tasks.push_back(std::move(task));
    }
    state_->condition.notify_all();
}

void RenderThread::wake() {
    state_->wake();
}

std::function<void()> RenderThread::waker() const {
    std::weak_ptr<State> weak = state_;
    return [weak] {
        if (const auto state = weak.lock()) {
            state->wake();
        }
    };
}

void RenderThread::setSuspended(bool suspended) {
    {
        std::lock_guard lock(state_->mutex);
        if (state_->suspended == suspended) {
            return;
        }
        state_->suspended = suspended;
        state_->resumed = !suspended;
        state_->woken = true;
    }
    state_->condition.notify_all();
}

void RenderThread::setNotificationHandler(std::function<void()> handler) {
    std::lock_guard lock(state_->mutex);
    state_->notificationHandler = std::move(handler);
}

void RenderThread::processNotifications() {
    std::vector<rendering::PreparationReport> reports;
    std::vector<std::function<void()>> lumaNotifications;
    {
        std::lock_guard lock(state_->mutex);
        reports.swap(state_->reports);
        lumaNotifications.swap(state_->lumaNotifications);
    }
    if (!reports.empty()) {
        builder_.applyPreparationReports(reports);
    }
    for (auto &notification : lumaNotifications) {
        notification();
    }
}

void RenderThread::waitUntilIdle() {
    std::unique_lock lock(state_->mutex);
    state_->condition.wait(lock, [this] {
        return state_->finished || (state_->waiting && !state_->mailbox && state_->tasks.empty() && !state_->woken &&
                                       state_->inFlight == 0);
    });
}

uint64_t RenderThread::appliedCommitVersion() const {
    return state_->appliedVersion.load();
}

uint64_t RenderThread::renderedFrames() const {
    return state_->renderedFrames.load();
}

void RenderThread::run(std::shared_ptr<State> state, id<MTLDevice> device, std::function<void(LayerRenderer &)> configure) {
    pthread_setname_np("IPR Render");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    setRequiresFrozenInput(true);
    std::unique_ptr<LayerRenderer> renderer;
    @autoreleasepool {
        renderer = std::make_unique<LayerRenderer>(device, ThreadingMode::RenderThread);
        if (configure) {
            configure(*renderer);
        }
        std::weak_ptr<State> weak = state;
        // Metal completion callbacks run on an arbitrary thread and may outlive the renderer.
        renderer->setFrameCompletionHandler([weak] {
            if (const auto strong = weak.lock()) {
                strong->wake();
            }
        });
        renderer->setRedrawHandler({});
    }
    {
        std::lock_guard lock(state->mutex);
        state->outputIdentity = renderer->outputIdentity();
        state->started = true;
    }
    state->condition.notify_all();
    for (;;) {
        std::shared_ptr<const rendering::SceneCommit> commit;
        std::vector<std::function<void(LayerRenderer &)>> tasks;
        bool suspended = false;
        bool resumed = false;
        bool stopping = false;
        {
            std::unique_lock lock(state->mutex);
            // Idle means every frame's completion was processed, not only its slot freed.
            state->inFlight = renderer->frameSubmissions()->recordCount();
            state->waiting = true;
            state->condition.notify_all();
            state->condition.wait(lock, [&] {
                return state->stopping || state->woken || state->mailbox || !state->tasks.empty();
            });
            state->waiting = false;
            state->woken = false;
            commit = std::move(state->mailbox);
            tasks.swap(state->tasks);
            suspended = state->suspended;
            resumed = std::exchange(state->resumed, false);
            stopping = state->stopping;
        }
        std::function<void()> notify;
        @autoreleasepool {
            for (const auto &task : tasks) {
                task(*renderer);
            }
            renderer->processCompletedFrames();
            if (commit) {
                // Each render thread applies its own commits; the identifier keeps two threads apart.
                const os_signpost_id_t signpost = os_signpost_id_generate(signpostLog());
                os_signpost_interval_begin(signpostLog(), signpost, "Apply Commit", "version=%llu", (unsigned long long)commit->version);
                renderer->applyCommit(*commit);
                state->appliedVersion.store(commit->version);
                os_signpost_interval_end(signpostLog(), signpost, "Apply Commit");
            }
            if (resumed) {
                renderer->setNeedsRedraw();
            }
            if (!stopping && !suspended && renderer->needsRedraw() && renderer->canSubmitFrame()) {
                bool rendered = false;
                try {
                    rendered = renderer->renderIfNeeded();
                } catch (const std::exception &error) {
                    IPR_REPORT_ERROR("RenderThread", "frame failed: ", error.what());
                } catch (...) {
                    IPR_REPORT_ERROR("RenderThread", "frame failed");
                }
                if (rendered) {
                    ++state->renderedFrames;
                }
            }
            // A redraw requested while drawing waits for this frame's completion, which wakes the
            // thread, as a synchronous host draws it: drawn at once, it would take the drawable
            // prepared for the next commit.
            auto reports = renderer->takePreparationReports();
            auto lumaNotifications = renderer->takeCompletedLumaNotifications();
            std::lock_guard lock(state->mutex);
            if (!reports.empty()) {
                state->reports.insert(state->reports.end(), reports.begin(), reports.end());
                notify = state->notificationHandler;
            }
            if (!lumaNotifications.empty()) {
                for (auto &notification : lumaNotifications) {
                    state->lumaNotifications.push_back(std::move(notification));
                }
                notify = state->notificationHandler;
            }
        }
        if (notify) {
            notify();
        }
        if (stopping) {
            break;
        }
    }
    @autoreleasepool {
        renderer->waitForOutstandingFrames();
        renderer.reset();
    }
    {
        std::lock_guard lock(state->mutex);
        state->finished = true;
    }
    state->condition.notify_all();
}

} // namespace ipr::metal
