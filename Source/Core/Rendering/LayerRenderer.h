//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#pragma once

#include "Scene/Layer.h"
#include "Rendering/SceneCommit.h"
#include <functional>
#include <memory>
#include <optional>
#include <utility>

namespace ipr {

/// Where a renderer runs, fixed for its lifetime.
enum class ThreadingMode {
    /// The owning thread renders, from the model or from the commits it builds and applies at once.
    Synchronous,
    /// A render thread renders from the commits the owning thread posts (`metal::RenderThread`);
    /// the renderer never sees the model.
    RenderThread,
};

// Shared scene binding and redraw lifecycle. The platform layer owns frame execution, the
// output and every resource.
class LayerRenderer {
public:
    virtual ~LayerRenderer();
    LayerRenderer(const LayerRenderer &) = delete;
    LayerRenderer &operator=(const LayerRenderer &) = delete;

    ThreadingMode threadingMode() const { return threadingMode_; }
    /// The model's root layer; null under `ThreadingMode::RenderThread`.
    std::shared_ptr<Layer> layer() const { return layer_; }
    /// The root layer frames draw: the root's render copy under scene commits, otherwise the root.
    std::shared_ptr<Layer> renderLayer() const { return commitsScene_ ? renderRoot_ : layer_; }
    /// Whether frames draw a render tree that a scene commit brings up to the model before each
    /// frame rather than the model itself. IPR_SCENE_COMMIT=1 turns
    /// it on for every synchronous renderer; a render thread's renderer always draws one.
    bool commitsScene() const { return commitsScene_; }
    /// Synchronous renderers only.
    void setCommitsScene(bool commits);
    /// The object frames draw for a model object: its render copy under scene commits (null
    /// before the commit that carries it), otherwise the object itself.
    std::shared_ptr<Layer> renderCopy(const std::shared_ptr<Layer> &layer) const;
    std::shared_ptr<LayerOutput> renderCopy(const std::shared_ptr<LayerOutput> &output) const;
    /// The render tree frames draw under scene commits; null when they draw the model.
    const rendering::RenderTree *renderTree() const { return commitsScene_ ? &renderTree_ : nullptr; }
    /// The identity a layer output drawn by this renderer is bound to (`LayerOutput::bindRenderer`).
    const std::shared_ptr<void> &outputIdentity() const { return outputIdentity_; }
    double renderScale() const { return renderScale_; }
    bool needsRedraw() const { return requestedGeneration_ != renderedGeneration_; }
    /// Whether a request since the last call asked to redraw the whole frame; clears it.
    bool takeWholeFrameRedraw() { return std::exchange(redrawsWholeFrame_, false); }
    /// Synchronous renderers only: a render thread's renderer draws the commits it is given.
    void setLayer(std::shared_ptr<Layer> layer);
    void setRenderScale(double scale);
    void setRedrawHandler(std::function<void()> handler) { redrawRequested_ = std::move(handler); }
    /// Requests a frame that redraws everything: content the scene does not track (an external
    /// filter or content that changed without reporting it) may have changed. A change a layer
    /// reports redraws only its damage (`rendering::SceneSnapshot::damage`).
    void setNeedsRedraw();
    /// Renders a frame when one is pending; returns whether it did (false leaves it pending).
    bool renderIfNeeded();
    /// Frame timestamp in seconds used by the SDF cache to measure how long a shape has rested.
    /// Applies to the next frame only; omitted frames use the platform monotonic clock.
    void setUpdateTime(double seconds) { pendingUpdateTime_ = seconds; }
    /// Redraw requests received and host callbacks issued since the previous call; resets both.
    std::pair<uint64_t, uint64_t> takeRedrawCounters();

    /// `ThreadingMode::RenderThread`: applies a commit built on the owning thread to the render
    /// tree, which requests a redraw through the render copies' changes.
    void applyCommit(const rendering::SceneCommit &commit);
    /// `ThreadingMode::RenderThread`: what the renderer found preparing contents since the last
    /// call, for `SceneCommitBuilder::applyPreparationReports` on the owning thread.
    std::vector<rendering::PreparationReport> takePreparationReports();

protected:
    explicit LayerRenderer(ThreadingMode mode = ThreadingMode::Synchronous);
    virtual void rootLayerDidChange() = 0;
    virtual void layerDidChange(Layer &layer, LayerChange change) = 0;
    /// Requests a frame for a change the scene tracks, which redraws only its damage.
    void requestRedraw();
    // False leaves the redraw pending, for example when no output is attached.
    virtual bool renderFrame() = 0;
    /// The update time of the frame starting now: the one `setUpdateTime` gave, which is consumed,
    /// or `clock`, the platform's monotonic clock in seconds.
    double takeUpdateTime(double clock) {
        const double time = pendingUpdateTime_.value_or(clock);
        pendingUpdateTime_.reset();
        return time;
    }

private:
    /// Applies the commit that brings the render tree up to the model.
    void commitScene();
    /// Applies `commit` to the render tree and observes a new render root.
    void applyToRenderTree(const rendering::SceneCommit &commit);
    /// Drops the render tree; the next commit carries the whole model.
    void discardRenderTree();

    ThreadingMode threadingMode_;
    std::shared_ptr<Layer> layer_;
    bool commitsScene_ = false;
    bool applyingCommit_ = false;
    rendering::SceneCommitBuilder commitBuilder_;
    rendering::RenderTree renderTree_;
    std::shared_ptr<Layer> renderRoot_;
    std::shared_ptr<void> outputIdentity_ = std::make_shared<int>(0);
    double renderScale_ = 1;
    uint64_t requestedGeneration_ = 0;
    uint64_t renderedGeneration_ = 0;
    uint64_t redrawRequests_ = 0;
    uint64_t redrawCallbacks_ = 0;
    /// True while the host has been told about the pending redraw and no frame has run since.
    bool redrawNotified_ = false;
    /// A pending request redraws the whole frame (`setNeedsRedraw`); cleared by
    /// `takeWholeFrameRedraw` when a frame starts.
    bool redrawsWholeFrame_ = false;
    std::function<void()> redrawRequested_;
    std::optional<double> pendingUpdateTime_;
};

} // namespace ipr
