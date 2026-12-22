//
//  Created by ktiays on 2026/9/11.
//  Copyright (c) 2026 ktiays. All rights reserved.
//

#include "Rendering/LayerRenderer.h"
#include "Diagnostics/Diagnostics.h"
#include <cstdlib>
#include <cstring>

namespace ipr {

namespace {

bool sceneCommitRequested() {
    const char *value = std::getenv("IPR_SCENE_COMMIT");
    return value && std::strcmp(value, "1") == 0;
}

} // namespace

LayerRenderer::LayerRenderer(ThreadingMode mode)
    : threadingMode_(mode), commitsScene_(mode == ThreadingMode::RenderThread || sceneCommitRequested()) {
}

LayerRenderer::~LayerRenderer() {
    if (layer_) {
        layer_->removeRenderingObserver(this);
    }
    if (renderRoot_) {
        renderRoot_->removeRenderingObserver(this);
    }
}

void LayerRenderer::setLayer(std::shared_ptr<Layer> layer) {
    if (threadingMode_ == ThreadingMode::RenderThread) {
        IPR_REPORT_ERROR("Renderer", "a render thread's renderer draws commits; setLayer is ignored");
        return;
    }
    if (layer_ == layer) {
        return;
    }
    if (layer_) {
        layer_->removeRenderingObserver(this);
    }
    layer_ = std::move(layer);
    if (layer_) {
        layer_->addRenderingObserver(this, [this](Layer &changed, LayerChange change) {
            // Under scene commits the render tree reports the change when the commit reaches it.
            if (!commitsScene_) {
                layerDidChange(changed, change);
            }
            requestRedraw();
        });
    }
    discardRenderTree();
    rootLayerDidChange();
    setNeedsRedraw();
}

void LayerRenderer::setCommitsScene(bool commits) {
    if (commitsScene_ == commits) {
        return;
    }
    if (threadingMode_ == ThreadingMode::RenderThread) {
        IPR_REPORT_ERROR("Renderer", "a render thread's renderer always draws commits");
        return;
    }
    commitsScene_ = commits;
    discardRenderTree();
    rootLayerDidChange();
    setNeedsRedraw();
}

std::shared_ptr<Layer> LayerRenderer::renderCopy(const std::shared_ptr<Layer> &layer) const {
    if (!commitsScene_ || !layer) {
        return layer;
    }
    return renderTree_.layer(layer->renderID());
}

std::shared_ptr<LayerOutput> LayerRenderer::renderCopy(const std::shared_ptr<LayerOutput> &output) const {
    if (!commitsScene_ || !output) {
        return output;
    }
    return renderTree_.output(output->renderID());
}

void LayerRenderer::discardRenderTree() {
    if (renderRoot_) {
        renderRoot_->removeRenderingObserver(this);
        renderRoot_ = nullptr;
    }
    commitBuilder_.reset();
    renderTree_.clear();
}

void LayerRenderer::commitScene() {
    const auto commit = commitBuilder_.build(layer_);
    // An output belongs to the first renderer that draws it. Render copies are per renderer, so
    // the model is bound here, and the render copy of one another renderer owns is refused.
    for (const auto &value : commitBuilder_.newOutputs()) {
        const auto output = value.lock();
        if (output && !output->bindRenderer(outputIdentity_)) {
            commit->refusedOutputs.push_back(output->renderID());
        }
    }
    applyToRenderTree(*commit);
}

void LayerRenderer::applyCommit(const rendering::SceneCommit &commit) {
    if (threadingMode_ != ThreadingMode::RenderThread) {
        IPR_REPORT_ERROR("Renderer", "only a render thread's renderer is given commits");
        return;
    }
    applyToRenderTree(commit);
}

std::vector<rendering::PreparationReport> LayerRenderer::takePreparationReports() {
    return renderTree_.takePreparationReports();
}

void LayerRenderer::applyToRenderTree(const rendering::SceneCommit &commit) {
    applyingCommit_ = true;
    try {
        renderTree_.apply(commit);
    } catch (...) {
        applyingCommit_ = false;
        throw;
    }
    applyingCommit_ = false;
    const auto root = renderTree_.root();
    if (root == renderRoot_) {
        return;
    }
    if (renderRoot_) {
        renderRoot_->removeRenderingObserver(this);
    }
    renderRoot_ = root;
    if (renderRoot_) {
        renderRoot_->addRenderingObserver(this, [this](Layer &changed, LayerChange change) {
            layerDidChange(changed, change);
            // A change the renderer makes while it draws needs another frame, as on the model;
            // one a synchronous commit makes is part of the frame it is applied for. A render
            // thread learns of the model's changes only here.
            if (!applyingCommit_ || threadingMode_ == ThreadingMode::RenderThread) {
                requestRedraw();
            }
        });
    }
    rootLayerDidChange();
    if (threadingMode_ == ThreadingMode::RenderThread) {
        setNeedsRedraw();
    }
}

void LayerRenderer::setRenderScale(double scale) {
    if (renderScale_ == scale) {
        return;
    }
    renderScale_ = scale;
    setNeedsRedraw();
}

void LayerRenderer::setNeedsRedraw() {
    redrawsWholeFrame_ = true;
    requestRedraw();
}

void LayerRenderer::requestRedraw() {
    ++requestedGeneration_;
    ++redrawRequests_;
    // Every mutation reaches this point; the host needs to hear about a pending redraw once.
    // The flag clears when a frame starts, so a request raised while encoding notifies again.
    if (redrawNotified_) {
        return;
    }
    if (const auto callback = redrawRequested_) {
        redrawNotified_ = true;
        ++redrawCallbacks_;
        callback();
    }
}

std::pair<uint64_t, uint64_t> LayerRenderer::takeRedrawCounters() {
    const std::pair<uint64_t, uint64_t> result{redrawRequests_, redrawCallbacks_};
    redrawRequests_ = redrawCallbacks_ = 0;
    return result;
}

bool LayerRenderer::renderIfNeeded() {
    if (!needsRedraw()) {
        return false;
    }
    if (threadingMode_ == ThreadingMode::RenderThread) {
        if (!renderRoot_) {
            return false;
        }
    } else {
        if (!layer_) {
            return false;
        }
        if (commitsScene_) {
            commitScene();
            if (!renderRoot_) {
                return false;
            }
        }
    }
    const uint64_t generation = requestedGeneration_;
    redrawNotified_ = false;
    const bool rendered = renderFrame();
    if (rendered) {
        // Mutations during frame execution request a subsequent frame.
        renderedGeneration_ = generation;
    }
    if (commitsScene_ && threadingMode_ == ThreadingMode::Synchronous) {
        commitBuilder_.applyPreparationReports(renderTree_.takePreparationReports());
    }
    return rendered;
}

} // namespace ipr
